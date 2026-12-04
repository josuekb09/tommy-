#pragma once

// Waveshare ESP32-S3-Touch-LCD-7C: the RGB panel, the I/O expander (backlight, resets, terminal outputs) and the
// GT911 touch. Every value comes from the friend's tested firmware (firmware-ami/Tommy_Device/Tommy_Device.ino,
// boardInit, LGFX class, touch reading) and tests/Screen_Test_7C, which take them from Waveshare's own example.

#ifdef ARDUINO
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <lgfx/v1/platforms/esp32s3/Bus_RGB.hpp>
#include <lgfx/v1/platforms/esp32s3/Panel_RGB.hpp>

#include "board_config.h"

namespace tommy {

class Lgfx7c : public lgfx::LGFX_Device {
 public:
  Lgfx7c();

 private:
  lgfx::Bus_RGB bus_;
  lgfx::Panel_RGB panel_;
};

class Board7c {
 public:
  /** I2C, expander outputs, LCD and touch resets (Waveshare's 7C sequence), panel on, backlight on. */
  bool begin();
  Lgfx7c& lcd() { return lcd_; }
  /** One expander output (EXIO0..15). Writes only on a change. */
  void exioWrite(uint8_t pin, bool level);
  /** 5..100 %. */
  void setBacklight(uint8_t pct);
  /** The finger, if one is on the glass: true and its position (800x480 pixels). Polled at most every 12 ms. */
  bool touch(int16_t& x, int16_t& y);
  uint8_t touchAddress() const { return gtAddr_; }
  bool touchOk() const { return touchOk_; }
  bool expanderOk() const { return expOk_; }

 private:
  bool expWrite16(uint8_t reg, uint16_t v);
  void sendBacklightPwm();
  bool gtRead(uint16_t reg, uint8_t* buf, uint8_t n);
  void gtClear();

  Lgfx7c lcd_;
  uint16_t expOut_ = 0xFFFF;
  uint8_t blPwm_ = 255;
  bool blSent_ = false;
  bool expOk_ = false;
  bool touchOk_ = false;
  uint8_t gtAddr_ = TOMMY_TOUCH_ADDR;
  uint32_t lastPoll_ = 0;
  bool down_ = false;
  int16_t lx_ = 0, ly_ = 0;
};

}  // namespace tommy
#endif
