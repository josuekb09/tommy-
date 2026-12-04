// Tommy firmware entry point.
//
// Phase 3a: the portable core (lib/tommy_core) is complete and tested on the
// host (pio test -e native). Phase 3b replaces the placeholders below with the
// board drivers: screens (LVGL), LED ring, I2S tone, Wi-Fi + MQTT over TLS and
// LittleFS, each behind the interfaces of lib/tommy_core/src/ports.h.

#ifdef ARDUINO
#include <Arduino.h>

#include "board_config.h"
#include "timing.h"

void setup() {
  Serial.begin(115200);
  Serial.println("Tommy firmware: core ready, board drivers come in phase 3b.");
}

void loop() { delay(100); }

#else
int main() { return 0; }
#endif
