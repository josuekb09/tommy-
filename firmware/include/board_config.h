#pragma once

// The real hardware (phase 3b). Two boards, both built by the friend; every value is taken from his tested code,
// cited next to it (firmware-ami/ = the friend's firmware folder). Items still to check on the bench are in
// firmware/BENCH.md. Nothing in the portable core (lib/tommy_core) reads this file.
//
// Screen board: Waveshare ESP32-S3-Touch-LCD-7C. Module ESP32-S3-WROOM-2-N32R16V: 32 MB octal flash, 16 MB octal
//   PSRAM (Tommy_Device.ino header and tests/Screen_Test_7C: "the board actually bought"; the phase 3b note said
//   N16R8). 7" 800x480 RGB IPS panel, GT911 touch, Waveshare I/O expander (CH32V006 firmware at 0x24, not a
//   CH422G: Screen_Test_7C.ino line 5), TF slot. Powered by USB-C: no battery, no ADC.
// I/O board: ESP32 DevKit V1, Tommy_IO.ino v0.3 (firmware/io-board): 8x8 WS2812 panel, room lamps on relays,
//   buzzer, MAX98357A speaker, DHT22 + fan. Its pins live in firmware/io-board/src/main.cpp.

#define TOMMY_BOARD_NAME "Waveshare ESP32-S3-Touch-LCD-7C"
#define TOMMY_HAS_PSRAM 1

// ---- RGB panel 800x480 (Tommy_Device.ino, class LGFX) ----------------------------------------
#define TOMMY_LCD_WIDTH 800
#define TOMMY_LCD_HEIGHT 480
#define TOMMY_LCD_B3 14
#define TOMMY_LCD_B4 38
#define TOMMY_LCD_B5 18
#define TOMMY_LCD_B6 17
#define TOMMY_LCD_B7 10
#define TOMMY_LCD_G2 39
#define TOMMY_LCD_G3 0
#define TOMMY_LCD_G4 45
#define TOMMY_LCD_G5 9
#define TOMMY_LCD_G6 8
#define TOMMY_LCD_G7 21
#define TOMMY_LCD_R3 1
#define TOMMY_LCD_R4 2
#define TOMMY_LCD_R5 42
#define TOMMY_LCD_R6 41
#define TOMMY_LCD_R7 40
#define TOMMY_LCD_DE 5
#define TOMMY_LCD_VSYNC 3
#define TOMMY_LCD_HSYNC 46
#define TOMMY_LCD_PCLK 7
#define TOMMY_LCD_PCLK_HZ 16000000
#define TOMMY_LCD_PCLK_IDLE_HIGH 1  // BENCH: 0 if the picture is shifted or flickers (friend's README)

// ---- I2C bus: touch and expander (Tommy_Device.ino, I2C_SDA / I2C_SCL / TP_INT) --------------
#define TOMMY_I2C_SDA 47
#define TOMMY_I2C_SCL 48
#define TOMMY_TOUCH_INT 4
#define TOMMY_TOUCH_ADDR 0x5D      // GT911 after reset with INT low; detected at boot
#define TOMMY_TOUCH_ADDR_ALT 0x14

// ---- I/O expander (Tommy_Device.ino, EXP_* and EXIO_*; io_link.h for the terminal) -----------
#define TOMMY_EXP_ADDR 0x24
#define TOMMY_EXP_REG_MODE 0x02     // 16-bit little endian, 1 = output
#define TOMMY_EXP_REG_OUT 0x03
#define TOMMY_EXP_REG_IN 0x04
#define TOMMY_EXP_REG_PWM 0x05      // backlight 0..255
#define TOMMY_EXP_MODE_BITS 0x87FF  // EXIO11-14 are the terminal's isolated inputs
#define TOMMY_EXIO_LCD_RST 0
#define TOMMY_EXIO_TP_RST 1
#define TOMMY_EXIO_BL 2
#define TOMMY_EXIO_PA 3             // the board's own amplifier: kept off (sound is on the I/O board)
#define TOMMY_EXIO_SD_CS 4
// Wired backup to the I/O board (tommy_link.h, linkWireCode). On the I/O board (Tommy_IO.ino v0.3, the
// reference): EXIO8 -> GPIO34, EXIO9 -> GPIO36, EXIO10 -> GPIO12. The friend's io_link.h comment said
// GPIO26/14/4: wrong for v0.3. BENCH: check with "status" on the I/O board's serial port.
#define TOMMY_EXIO_WIRE_B0 8
#define TOMMY_EXIO_WIRE_B1 9
#define TOMMY_EXIO_HEART 10
#define TOMMY_EXIO_WIRED 1          // 0 if the three wires are not fitted

// ---- TF card (Tommy_Device.ino SD_*): not used by Tommy yet; LittleFS holds the meeting ----------
#define TOMMY_SD_MOSI 11
#define TOMMY_SD_SCK 12
#define TOMMY_SD_MISO 13
#define TOMMY_SD_DUMMY_CS 6  // Waveshare's v0.3 wake sequence; real card select is expander EXIO4.

// ---- No vibrator, no battery --------------------------------------------------------------------
// The Timer's reminder at a signal change is one short beep on the I/O board's buzzer, only when sound is on
// (IoLink::pulse). The board runs on USB-C: "Ready for tonight" says "mains power".
#define TOMMY_HAS_VIBRATOR 0
#define TOMMY_HAS_BATTERY 0
