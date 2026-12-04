#ifdef ARDUINO
#include "board_7c.h"

#include <Wire.h>

namespace tommy {

Lgfx7c::Lgfx7c() {
  {
    auto c = panel_.config();
    c.memory_width = TOMMY_LCD_WIDTH;
    c.memory_height = TOMMY_LCD_HEIGHT;
    c.panel_width = TOMMY_LCD_WIDTH;
    c.panel_height = TOMMY_LCD_HEIGHT;
    c.offset_x = 0;
    c.offset_y = 0;
    panel_.config(c);
  }
  {
    auto c = panel_.config_detail();
    c.use_psram = 1;
    panel_.config_detail(c);
  }
  {
    auto c = bus_.config();
    c.panel = &panel_;
    // D0-D4 blue B3-B7, D5-D10 green G2-G7, D11-D15 red R3-R7 (7C: G5 = GPIO9, G6 = GPIO8)
    c.pin_d0 = TOMMY_LCD_B3; c.pin_d1 = TOMMY_LCD_B4; c.pin_d2 = TOMMY_LCD_B5; c.pin_d3 = TOMMY_LCD_B6; c.pin_d4 = TOMMY_LCD_B7;
    c.pin_d5 = TOMMY_LCD_G2; c.pin_d6 = TOMMY_LCD_G3; c.pin_d7 = TOMMY_LCD_G4; c.pin_d8 = TOMMY_LCD_G5; c.pin_d9 = TOMMY_LCD_G6;
    c.pin_d10 = TOMMY_LCD_G7;
    c.pin_d11 = TOMMY_LCD_R3; c.pin_d12 = TOMMY_LCD_R4; c.pin_d13 = TOMMY_LCD_R5; c.pin_d14 = TOMMY_LCD_R6; c.pin_d15 = TOMMY_LCD_R7;
    c.pin_henable = TOMMY_LCD_DE;
    c.pin_vsync = TOMMY_LCD_VSYNC;
    c.pin_hsync = TOMMY_LCD_HSYNC;
    c.pin_pclk = TOMMY_LCD_PCLK;
    c.freq_write = TOMMY_LCD_PCLK_HZ;
    c.hsync_pulse_width = 4; c.hsync_back_porch = 8; c.hsync_front_porch = 8;
    c.vsync_pulse_width = 4; c.vsync_back_porch = 8; c.vsync_front_porch = 8;
    c.hsync_polarity = 1; c.vsync_polarity = 1;
    c.pclk_active_neg = 1;
    c.pclk_idle_high = TOMMY_LCD_PCLK_IDLE_HIGH;  // BENCH: try 0 if the picture is shifted or flickers
    c.de_idle_high = 0;
    bus_.config(c);
  }
  panel_.setBus(&bus_);
  setPanel(&panel_);
}

bool Board7c::expWrite16(uint8_t reg, uint16_t v) {
  Wire.beginTransmission(TOMMY_EXP_ADDR);
  Wire.write(reg);
  Wire.write(v & 0xFF);
  Wire.write(v >> 8);
  return Wire.endTransmission() == 0;
}

void Board7c::sendBacklightPwm() {
  Wire.beginTransmission(TOMMY_EXP_ADDR);
  Wire.write(TOMMY_EXP_REG_PWM);
  Wire.write(blPwm_);
  Wire.endTransmission();
}

// Writing the output register also re-drives the backlight pin fully on for a moment, so the PWM value is re-sent
// straight after every output write (the friend's fix for a flashing screen).
void Board7c::exioWrite(uint8_t pin, bool level) {
  const uint16_t before = expOut_;
  if (level) expOut_ |= (1u << pin);
  else expOut_ &= ~(1u << pin);
  if (expOut_ == before) return;
  expWrite16(TOMMY_EXP_REG_OUT, expOut_);
  if (blPwm_ < 255 && (expOut_ & (1u << TOMMY_EXIO_BL))) sendBacklightPwm();
}

void Board7c::setBacklight(uint8_t pct) {
  pct = constrain(pct, 5, 100);
  const uint8_t v = uint8_t(pct * 255 / 100);
  if (v == blPwm_ && blSent_) return;  // the expander keeps its PWM across an ESP32 reset: always send once
  blPwm_ = v;
  blSent_ = true;
  sendBacklightPwm();
}

bool Board7c::gtRead(uint16_t reg, uint8_t* buf, uint8_t n) {
  Wire.beginTransmission(gtAddr_);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(gtAddr_, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

void Board7c::gtClear() {
  Wire.beginTransmission(gtAddr_);
  Wire.write(0x81);
  Wire.write(0x4E);
  Wire.write(0);
  Wire.endTransmission();
}

bool Board7c::begin() {
  Wire.begin(TOMMY_I2C_SDA, TOMMY_I2C_SCL, 400000);
  expOk_ = expWrite16(TOMMY_EXP_REG_MODE, TOMMY_EXP_MODE_BITS);  // outputs, except the isolated inputs EXIO11-14
  expOut_ = 0xFFFF;
  expWrite16(TOMMY_EXP_REG_OUT, expOut_);
  exioWrite(TOMMY_EXIO_PA, false);  // the board's own speaker amplifier stays off: sound is on the I/O board
  exioWrite(TOMMY_EXIO_LCD_RST, false);
  delay(10);
  exioWrite(TOMMY_EXIO_LCD_RST, true);
  delay(50);
  // GT911 reset with INT low selects address 0x5D (Waveshare's 7C sequence); 0x14 is tried too.
  pinMode(TOMMY_TOUCH_INT, OUTPUT);
  exioWrite(TOMMY_EXIO_TP_RST, false);
  delay(100);
  digitalWrite(TOMMY_TOUCH_INT, LOW);
  delay(100);
  exioWrite(TOMMY_EXIO_TP_RST, true);
  delay(200);
  pinMode(TOMMY_TOUCH_INT, INPUT);
  uint8_t id[4];
  touchOk_ = gtRead(0x8140, id, 4);
  if (!touchOk_) {
    gtAddr_ = TOMMY_TOUCH_ADDR_ALT;
    touchOk_ = gtRead(0x8140, id, 4);
    if (!touchOk_) gtAddr_ = TOMMY_TOUCH_ADDR;
  }
  const bool lcdOk = lcd_.init();
  exioWrite(TOMMY_EXIO_BL, true);
  setBacklight(80);
  return lcdOk && expOk_;
}

bool Board7c::touch(int16_t& x, int16_t& y) {
  if (!touchOk_) { x = lx_; y = ly_; return false; }
  if (millis() - lastPoll_ < 12) {
    x = lx_;
    y = ly_;
    return down_;
  }
  lastPoll_ = millis();
  uint8_t st;
  if (gtRead(0x814E, &st, 1) && (st & 0x80)) {
    const uint8_t n = st & 0x0F;
    if (n == 0) down_ = false;
    else if (n <= 5) {
      uint8_t p[8];  // first point: id, x lo, x hi, y lo, y hi, ...
      if (gtRead(0x814F, p, 8)) {
        lx_ = p[1] | (p[2] << 8);
        ly_ = p[3] | (p[4] << 8);
        down_ = true;
      }
    }
    gtClear();
  }
  x = lx_;
  y = ly_;
  return down_;
}

}  // namespace tommy
#endif
