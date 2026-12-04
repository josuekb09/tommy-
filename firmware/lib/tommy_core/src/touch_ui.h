#pragma once

// The Timer's 7" touchscreen (800x480) as pure logic: which screen is open, where each button is, and what a
// tap or a remote-control key does. The board's Display only draws this model (src/board/lcd_7c.cpp), so every
// tap is tested on the host (test/test_ui).
//
// Screens, chosen on the bottom bar: Timer, Queue, Ready (for tonight, and rehearsal), Results (QR codes),
// Settings (sound, light, pairing).

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "device_core.h"
#include "io_link.h"

namespace tommy {

struct Rect {
  int16_t x = 0, y = 0, w = 0, h = 0;
  bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

enum class UiScreen { Timer, Queue, Ready, Results, Settings };

enum class UiAction {
  Tab,          // arg: screen index
  StartStop,
  Offset,
  Undo,
  Select,       // arg: item id
  ScrollUp,
  ScrollDown,
  Skip,
  MoveLater,
  AddGuest,
  ReadyCheck,
  Rehearsal,    // arg: "1-2", "2-3", "5-7"
  PrevPage,
  NextPage,
  Sound,
  Brighter,
  Dimmer,
  NewPairCode,
};

struct UiButton {
  Rect r;
  std::string label;
  UiAction action;
  std::string arg;
  bool enabled = true;
  bool selected = false;  // the open tab, the selected item
};

class TouchUi {
 public:
  static constexpr int16_t kWidth = 800, kHeight = 480;
  static constexpr int16_t kTopBar = 56, kTabBar = 64;
  static constexpr int kQueueRows = 6;

  TouchUi(DeviceCore& device, IoLink* io = nullptr) : device_(device), io_(io) {}

  UiScreen screen() const { return screen_; }
  void open(UiScreen screen);
  std::vector<UiButton> buttons() const;
  /** A tap at (x, y). Returns true when it did something (the screen then redraws). */
  bool tap(int x, int y);
  /** A key of the I/O board's remote: 'S' start/stop, 'N' next speaker, 'R' undo, 'X' stop. */
  bool key(char k);

  /** "Ready for tonight": the device's lines, plus the I/O board (link, case temperature). */
  std::vector<std::string> readyLines(int64_t now) const;
  /** The results QR code shown now (one part of resultsLinks), and "2 of 3". */
  std::optional<std::string> resultsLink() const;
  std::string resultsPageLabel() const;
  size_t firstRow() const { return firstRow_; }
  uint8_t brightness() const { return brightness_; }
  /** Grows on every change the screen must show; the display redraws when it moves. */
  uint32_t version() const { return version_; }

 private:
  bool run(const UiButton& b);
  std::optional<std::string> nextIdle() const;
  void changed() { ++version_; }

  DeviceCore& device_;
  IoLink* io_;
  UiScreen screen_ = UiScreen::Timer;
  size_t firstRow_ = 0;
  size_t page_ = 0;
  uint8_t brightness_ = IoLink::kDefaultBrightness;
  uint32_t version_ = 0;
};

}  // namespace tommy
