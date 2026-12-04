#pragma once

#ifdef ARDUINO

#include <string>

#include "board_7c.h"
#include "device_core.h"
#include "ports.h"
#include "touch_ui.h"

namespace tommy {

/** Landscape 800×480 Timer UI and scan-ready QR pages for the single 7C screen. */
class Display7c : public Display {
 public:
  Display7c(Board7c& board, bool tfCardOk) : board_(board), tfCardOk_(tfCardOk) {}

  /** Bind after DeviceCore and TouchUi exist; DeviceCore itself keeps this display as a dependency. */
  void bind(DeviceCore& device, TouchUi& ui) { device_ = &device; ui_ = &ui; }
  void setTfCardOk(bool ok) { tfCardOk_ = ok; }
  void setNow(int64_t nowMs) { nowMs_ = nowMs; }

  void showRear(const RearView& view) override;
  void showFront(const FrontView& view) override;

 private:
  std::string frameKey() const;
  void draw();
  void drawTimer();
  void drawQueue();
  void drawReady();
  void drawResults();
  void drawSettings();
  void drawButtons();
  void text(const std::string& value, int16_t x, int16_t y, uint8_t size, uint16_t color);

  Board7c& board_;
  DeviceCore* device_ = nullptr;
  TouchUi* ui_ = nullptr;
  bool tfCardOk_;
  int64_t nowMs_ = 0;
  RearView rear_;
  FrontView front_;
  std::string lastFrame_;
};

}  // namespace tommy

#endif
