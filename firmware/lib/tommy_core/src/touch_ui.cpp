#include "touch_ui.h"

#include <algorithm>

namespace tommy {

namespace {
const char* const kTabs[] = {"Timer", "Queue", "Ready", "Results", "Settings"};
constexpr int kTabCount = 5;

Rect tabRect(int i) {
  const int16_t w = TouchUi::kWidth / kTabCount;
  return Rect{static_cast<int16_t>(i * w), static_cast<int16_t>(TouchUi::kHeight - TouchUi::kTabBar), w, TouchUi::kTabBar};
}
}  // namespace

void TouchUi::open(UiScreen screen) {
  screen_ = screen;
  page_ = 0;
  changed();
}

std::vector<UiButton> TouchUi::buttons() const {
  std::vector<UiButton> out;
  for (int i = 0; i < kTabCount; ++i) {
    UiButton b{tabRect(i), kTabs[i], UiAction::Tab, std::to_string(i)};
    b.selected = static_cast<int>(screen_) == i;
    out.push_back(b);
  }
  const std::vector<ItemView> items = device_.items();
  const std::optional<ItemView> busy = device_.busyItem();
  const auto selected = std::find_if(items.begin(), items.end(), [&](const ItemView& v) { return v.item->id == device_.selectedId(); });
  const bool haveSelected = selected != items.end();
  const bool blocked = busy && (!haveSelected || busy->item->id != selected->item->id);

  switch (screen_) {
    case UiScreen::Timer: {
      if (!haveSelected) break;
      const Status st = selected->status;
      const bool running = st == Status::Running;
      const bool canStart = !blocked && !selected->skipped && st != Status::Stopped;
      out.push_back({{40, 320, 200, 80}, "+10 s", UiAction::Offset, "", st != Status::Idle && !blocked});
      out.push_back({{280, 320, 240, 80}, running ? "Stop" : st == Status::Paused ? "Resume" : "Start", UiAction::StartStop, "",
                     canStart || running});
      out.push_back({{560, 320, 200, 80}, "Undo", UiAction::Undo, "", st != Status::Idle && !blocked});
      break;
    }
    case UiScreen::Queue: {
      const int16_t rowH = 52;
      for (size_t i = firstRow_; i < items.size() && i < firstRow_ + kQueueRows; ++i) {
        const ItemView& v = items[i];
        const int16_t y = static_cast<int16_t>(kTopBar + 40 + static_cast<int16_t>(i - firstRow_) * rowH);
        UiButton b{{8, y, 560, static_cast<int16_t>(rowH - 4)}, v.item->person.value_or(v.item->label), UiAction::Select, v.item->id};
        b.selected = v.item->id == device_.selectedId();
        out.push_back(b);
      }
      const bool idleSelected = haveSelected && selected->status == Status::Idle && !selected->skipped;
      const bool lastSelected = haveSelected && selected + 1 == items.end();
      const bool programme = device_.programme().has_value();
      out.push_back({{584, 64, 100, 56}, "Up", UiAction::ScrollUp, "", firstRow_ > 0});
      out.push_back({{692, 64, 100, 56}, "Down", UiAction::ScrollDown, "", firstRow_ + kQueueRows < items.size()});
      out.push_back({{584, 132, 208, 56}, "Skip", UiAction::Skip, "", programme && idleSelected});
      out.push_back({{584, 200, 208, 56}, "Move later", UiAction::MoveLater, "", programme && haveSelected && !lastSelected});
      if (programme && device_.programme()->tableTopics)
        out.push_back({{584, 268, 208, 56}, "+ Guest", UiAction::AddGuest, "", !busy});
      break;
    }
    case UiScreen::Ready: {
      out.push_back({{40, 320, 300, 72}, "Ready for tonight", UiAction::ReadyCheck, "", !busy});
      if (!device_.programme()) {
        out.push_back({{380, 320, 120, 72}, "1-2 min", UiAction::Rehearsal, "1-2", !busy});
        out.push_back({{510, 320, 120, 72}, "2-3 min", UiAction::Rehearsal, "2-3", !busy});
        out.push_back({{640, 320, 120, 72}, "5-7 min", UiAction::Rehearsal, "5-7", !busy});
      }
      break;
    }
    case UiScreen::Results: {
      const size_t pages = device_.resultsLinks().size();
      if (pages > 1) {
        out.push_back({{560, 140, 200, 72}, "Previous", UiAction::PrevPage, "", page_ > 0});
        out.push_back({{560, 230, 200, 72}, "Next", UiAction::NextPage, "", page_ + 1 < pages});
      }
      break;
    }
    case UiScreen::Settings: {
      if (io_) {
        out.push_back({{40, 80, 320, 72}, io_->soundOn() ? "Sound: on" : "Sound: off", UiAction::Sound, ""});
        out.push_back({{40, 168, 150, 72}, "Light -", UiAction::Dimmer, "", brightness_ > 10});
        out.push_back({{210, 168, 150, 72}, "Light +", UiAction::Brighter, "", brightness_ < 80});
      }
      out.push_back({{40, 256, 320, 72}, "Pair another browser", UiAction::NewPairCode, "", !device_.code().has_value()});
      break;
    }
  }
  return out;
}

bool TouchUi::tap(int x, int y) {
  for (const UiButton& b : buttons())
    if (b.r.contains(x, y)) return b.enabled && run(b);
  return false;
}

bool TouchUi::run(const UiButton& b) {
  bool done = true;
  switch (b.action) {
    case UiAction::Tab: open(static_cast<UiScreen>(std::stoi(b.arg))); return true;
    case UiAction::StartStop: {
      const std::optional<ItemView> busy = device_.busyItem();
      done = device_.press(busy && busy->status == Status::Running ? Input::Stop : Input::Start);
      break;
    }
    case UiAction::Offset: done = device_.press(Input::Offset); break;
    case UiAction::Undo: done = device_.press(Input::Undo); break;
    case UiAction::Select: device_.select(b.arg); break;
    case UiAction::ScrollUp: firstRow_ = firstRow_ >= kQueueRows ? firstRow_ - kQueueRows : 0; break;
    case UiAction::ScrollDown: firstRow_ += kQueueRows; break;
    case UiAction::Skip: done = device_.skip(device_.selectedId()); break;
    case UiAction::MoveLater: done = device_.moveLater(device_.selectedId()); break;
    case UiAction::AddGuest: done = device_.addGuest().has_value(); break;
    case UiAction::ReadyCheck:
      done = device_.startReadyCheck();
      if (done && io_) io_->selfTest();  // the I/O board beeps, chimes and walks its lamps too
      break;
    case UiAction::Rehearsal:
      done = device_.startRehearsal(b.arg == "1-2" ? RehearsalPreset::OneToTwo
                                    : b.arg == "2-3" ? RehearsalPreset::TwoToThree
                                                     : RehearsalPreset::FiveToSeven);
      if (done) screen_ = UiScreen::Timer;
      break;
    case UiAction::PrevPage: if (page_) --page_; break;
    case UiAction::NextPage: ++page_; break;
    case UiAction::Sound: if (io_) io_->setSoundOn(!io_->soundOn()); break;
    case UiAction::Brighter:
    case UiAction::Dimmer:
      brightness_ = static_cast<uint8_t>(std::clamp(brightness_ + (b.action == UiAction::Brighter ? 10 : -10), 10, 80));
      if (io_) io_->setBrightness(brightness_);
      break;
    case UiAction::NewPairCode: device_.newPairCode(); break;
  }
  if (done) changed();
  return done;
}

std::optional<std::string> TouchUi::nextIdle() const {
  const std::vector<ItemView> items = device_.items();
  auto from = std::find_if(items.begin(), items.end(), [&](const ItemView& v) { return v.item->id == device_.selectedId(); });
  for (auto it = from == items.end() ? items.begin() : from + 1; it != items.end(); ++it)
    if (it->status == Status::Idle && !it->skipped) return it->item->id;
  return std::nullopt;
}

bool TouchUi::key(char k) {
  bool done = false;
  const std::optional<ItemView> busy = device_.busyItem();
  switch (k) {
    case 'S': done = device_.press(busy && busy->status == Status::Running ? Input::Stop : Input::Start); break;
    case 'X': done = busy && device_.press(Input::Stop); break;
    case 'R': done = device_.press(Input::Undo); break;
    case 'N':
      if (busy) break;  // never leaves a speech that is being timed
      if (const std::optional<std::string> next = nextIdle()) {
        device_.select(*next);
        done = true;
      }
      break;
    default: break;
  }
  if (done) {
    screen_ = UiScreen::Timer;
    changed();
  }
  return done;
}

std::vector<std::string> TouchUi::readyLines(int64_t now) const {
  std::vector<std::string> lines = device_.readyCheckLines();
  if (io_) {
    lines.push_back(std::string("Light panel: ") + (io_->up(now) || io_->nowFresh(now) ? "connected by " : "") + io_->via(now));
    const IoLink::Readings& r = io_->readings();
    if (r.tempX10 > -999) {
      static const char* const kLevels[] = {"ok", "warm, fan on", "hot, light dimmed", "too hot, light off", "sensor lost"};
      lines.push_back("Case: " + std::to_string(r.tempX10 / 10) + "." + std::to_string((r.tempX10 < 0 ? -r.tempX10 : r.tempX10) % 10) +
                      " C, " + kLevels[r.level > 4 ? 4 : r.level]);
    }
  }
  return lines;
}

std::optional<std::string> TouchUi::resultsLink() const {
  const std::vector<std::string> links = device_.resultsLinks();
  if (links.empty()) return std::nullopt;
  return links[std::min(page_, links.size() - 1)];
}

std::string TouchUi::resultsPageLabel() const {
  const size_t n = device_.resultsLinks().size();
  return n > 1 ? std::to_string(std::min(page_, n - 1) + 1) + " of " + std::to_string(n) : "";
}

}  // namespace tommy
