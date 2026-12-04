#pragma once

// Pins and hardware choices for the Tommy board (ESP32-S3).
//
// EVERY VALUE BELOW IS À CONFIRMER: placeholders until the hardware engineer
// confirms the schematic. Nothing in the portable core (lib/tommy_core) reads
// this file; only the board drivers of phase 3b do.

// ---- Board ----------------------------------------------------------------
#define TOMMY_BOARD_NAME "esp32-s3-devkitc-1"  // À CONFIRMER: exact module, flash and PSRAM size
#define TOMMY_HAS_PSRAM 1                      // À CONFIRMER

// ---- LED ring (WS2812B / SK6812) ------------------------------------------
#define TOMMY_LED_DATA_PIN 48     // À CONFIRMER
#define TOMMY_LED_COUNT 24        // À CONFIRMER: number of LEDs on the ring
#define TOMMY_LED_BRIGHTNESS 128  // À CONFIRMER: 0..255, limited by the power budget

// ---- Front screen (speaker side) -------------------------------------------
#define TOMMY_FRONT_DRIVER "ST7789"  // À CONFIRMER: controller
#define TOMMY_FRONT_WIDTH 240        // À CONFIRMER
#define TOMMY_FRONT_HEIGHT 320       // À CONFIRMER
#define TOMMY_FRONT_SPI_SCK 12       // À CONFIRMER
#define TOMMY_FRONT_SPI_MOSI 11      // À CONFIRMER
#define TOMMY_FRONT_CS 10            // À CONFIRMER
#define TOMMY_FRONT_DC 9             // À CONFIRMER
#define TOMMY_FRONT_RST 8            // À CONFIRMER
#define TOMMY_FRONT_BL 7             // À CONFIRMER: backlight (PWM)

// ---- Rear touchscreen (Timer side) -----------------------------------------
#define TOMMY_REAR_DRIVER "ILI9341"  // À CONFIRMER: controller
#define TOMMY_REAR_WIDTH 320         // À CONFIRMER
#define TOMMY_REAR_HEIGHT 240        // À CONFIRMER
#define TOMMY_REAR_CS 14             // À CONFIRMER (shares SCK/MOSI with the front screen?)
#define TOMMY_REAR_DC 13             // À CONFIRMER
#define TOMMY_REAR_RST 21            // À CONFIRMER
#define TOMMY_REAR_BL 47             // À CONFIRMER
#define TOMMY_TOUCH_DRIVER "FT6336U"  // À CONFIRMER: capacitive touch controller
#define TOMMY_TOUCH_SDA 4             // À CONFIRMER (I2C)
#define TOMMY_TOUCH_SCL 5             // À CONFIRMER (I2C)
#define TOMMY_TOUCH_INT 6             // À CONFIRMER
#define TOMMY_TOUCH_RST 15            // À CONFIRMER

// ---- Sound (I2S amplifier + speaker) -----------------------------------------
#define TOMMY_I2S_BCLK 16  // À CONFIRMER
#define TOMMY_I2S_LRCK 17  // À CONFIRMER
#define TOMMY_I2S_DOUT 18  // À CONFIRMER
#define TOMMY_AMP_SD 38    // À CONFIRMER: amplifier shutdown / enable

// ---- Buttons and power -------------------------------------------------------
#define TOMMY_BUTTON_MAIN 0    // À CONFIRMER: physical Start/Stop button, if any (GPIO0 is BOOT)
#define TOMMY_BATTERY_ADC 1    // À CONFIRMER: battery voltage divider
#define TOMMY_BATTERY_DIVIDER 2.0f  // À CONFIRMER: divider ratio
