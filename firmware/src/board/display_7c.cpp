#ifdef ARDUINO

#include "display_7c.h"

#include <algorithm>

namespace tommy {

namespace {
constexpr uint16_t kBackground = 0x0B16;
constexpr uint16_t kPanel = 0x111F;
constexpr uint16_t kPanelAlt = 0x1727;
constexpr uint16_t kWhite = 0xFFFF;
constexpr uint16_t kMuted = 0xA534;
constexpr uint16_t kBlue = 0x2E6E;
constexpr uint16_t kGreen = 0x27E6;
constexpr uint16_t kAmber = 0xFD20;
constexpr uint16_t kRed = 0xF800;
constexpr uint16_t kGray = 0x528A;

uint16_t signalColor(Signal signal) {
  switch (signal) {
    case Signal::Green: return kGreen;
    case Signal::Amber: return kAmber;
    case Signal::Red: case Signal::Overtime: case Signal::Disqualified: return kRed;
    case Signal::None: break;
  }
  return kBlue;
}

const char* screenName(UiScreen screen) {
  switch (screen) {
    case UiScreen::Timer: return "Timer";
    case UiScreen::Queue: return "Queue";
    case UiScreen::Ready: return "Ready for tonight";
    case UiScreen::Results: return "Results QR";
    case UiScreen::Settings: return "Settings";
  }
  return "Timer";
}

const char* statusName(Status status) {
  switch (status) {
    case Status::Idle: return "Ready";
    case Status::Running: return "Running";
    case Status::Paused: return "Paused";
    case Status::Stopped: return "Stopped";
  }
  return "Ready";
}
}  // namespace

void Display7c::showRear(const RearView& view) {
  rear_ = view;
}

void Display7c::showFront(const FrontView& view) {
  front_ = view;
  if (!ui_) return;
  const std::string key = frameKey();
  if (key == lastFrame_) return;
  lastFrame_ = key;
  draw();
}

std::string Display7c::frameKey() const {
  const UiScreen screen = ui_->screen();
  std::string key = std::to_string(static_cast<int>(screen)) + ":" + std::to_string(ui_->version()) + ":";
  key += rear_.title + ":" + rear_.status;
  if (screen == UiScreen::Timer) {
    key += ":" + rear_.person + ":" + rear_.label + ":" + rear_.range + ":" + rear_.elapsed + ":" + rear_.hint;
    key += ":" + rear_.pairCode + ":" + rear_.pairLink + ":";
    key += std::to_string(static_cast<int>(rear_.signal)) + ":" + std::to_string(static_cast<int>(rear_.timerStatus));
    key += ":" + std::to_string(rear_.queued) + ":" + (rear_.pendingProgramme ? "pending" : "current");
    key += ":" + rear_.welcome;
    key += ":" + std::to_string(static_cast<int>(front_.signal)) + ":" + front_.word + ":" + front_.elapsed;
  } else if (screen == UiScreen::Queue) {
    key += ":" + device_->selectedId();
    for (const ItemView& item : device_->items())
      key += ":" + item.item->id + "/" + item.item->label + "/" + item.item->person.value_or("") + "/" +
             std::to_string(static_cast<int>(item.status)) + (item.skipped ? "s" : "");
  } else if (screen == UiScreen::Ready) {
    key += ":" + rear_.welcome;
    for (const std::string& line : rear_.readyCheck) key += ":" + line;
    for (const std::string& line : ui_->readyLines(nowMs_)) key += ":" + line;
  } else if (screen == UiScreen::Results) {
    if (const std::optional<std::string> link = ui_->resultsLink()) key += ":" + *link;
    key += ":" + ui_->resultsPageLabel();
  } else if (screen == UiScreen::Settings) {
    key += ":" + rear_.pairCode + ":" + rear_.pairLink;
  }
  return key;
}

void Display7c::text(const std::string& value, int16_t x, int16_t y, uint8_t size, uint16_t color) {
  auto& lcd = board_.lcd();
  lcd.setFont(&fonts::FreeSans12pt7b);
  lcd.setTextSize(size);
  lcd.setTextColor(color, kBackground);
  lcd.setTextDatum(top_left);
  lcd.drawString(value.c_str(), x, y);
}

void Display7c::draw() {
  auto& lcd = board_.lcd();
  lcd.fillScreen(kBackground);
  lcd.fillRect(0, 0, 800, 52, kPanel);
  lcd.setFont(&fonts::FreeSansBold18pt7b);
  lcd.setTextSize(1);
  lcd.setTextDatum(middle_left);
  lcd.setTextColor(kWhite, kPanel);
  lcd.drawString("TOMMY", 18, 26);
  lcd.setFont(&fonts::FreeSans12pt7b);
  lcd.setTextColor(kMuted, kPanel);
  lcd.setTextDatum(middle_right);
  lcd.drawString(rear_.status.c_str(), 780, 26);
  text(screenName(ui_->screen()), 24, 62, 1, kMuted);

  switch (ui_->screen()) {
    case UiScreen::Timer: drawTimer(); break;
    case UiScreen::Queue: drawQueue(); break;
    case UiScreen::Ready: drawReady(); break;
    case UiScreen::Results: drawResults(); break;
    case UiScreen::Settings: drawSettings(); break;
  }
  drawButtons();
}

void Display7c::drawTimer() {
  auto& lcd = board_.lcd();
  const uint16_t color = signalColor(front_.signal);
  lcd.fillRoundRect(24, 94, 344, 112, 12, kPanelAlt);
  lcd.fillRoundRect(40, 110, 80, 80, 10, color);
  // The signal word and Timer clock provide non-colour cues; the speaker-facing output never shows names.
  text(front_.word.empty() ? "READY" : front_.word, 140, 120, 2, kWhite);
  text(statusName(rear_.timerStatus), 142, 164, 1, kMuted);

  text(rear_.person.empty() ? "No speaker selected" : rear_.person, 400, 100, 2, kWhite);
  text(rear_.label, 400, 142, 1, kMuted);
  text(rear_.range, 400, 174, 1, kMuted);
  text(front_.elapsed.empty() ? "0:00" : front_.elapsed, 400, 218, 3, kWhite);
  if (!rear_.hint.empty()) text(rear_.hint, 400, 278, 1, kBlue);
  if (!rear_.welcome.empty()) text(rear_.welcome, 24, 224, 1, kMuted);
  text("Waiting results: " + std::to_string(rear_.queued), 24, 278, 1, kMuted);
}

void Display7c::drawQueue() {
  auto& lcd = board_.lcd();
  const std::vector<ItemView> items = device_ ? device_->items() : std::vector<ItemView>{};
  constexpr int16_t rowHeight = 52;
  const size_t first = ui_->firstRow();
  for (size_t row = 0; row < TouchUi::kQueueRows && first + row < items.size(); ++row) {
    const ItemView& item = items[first + row];
    const int16_t y = TouchUi::kTopBar + 40 + static_cast<int16_t>(row) * rowHeight;
    const bool selected = device_ && item.item->id == device_->selectedId();
    lcd.fillRoundRect(20, y, 540, rowHeight - 4, 7, selected ? kBlue : kPanel);
    std::string name = item.item->person.value_or(item.item->label);
    text(name + " · " + item.item->label, 34, y + 4, 1, kWhite);
    const std::string state = item.skipped ? "Skipped" : statusName(item.status);
    text(state, 440, y + 4, 1, item.skipped ? kMuted : kWhite);
  }
  text("Broker: " + rear_.status, 584, 356, 1, kMuted);
}

void Display7c::drawReady() {
  auto& lcd = board_.lcd();
  if (!rear_.welcome.empty()) text(rear_.welcome, 28, 96, 2, kWhite);
  text(std::string("Broker: ") + rear_.status, 28, 152, 1, kMuted);
  text(std::string("TF card: ") + (tfCardOk_ ? "ready" : "not found") + " · internal storage: LittleFS", 28, 184, 1, kMuted);
  int16_t y = 226;
  const std::vector<std::string> lines = ui_->readyLines(nowMs_);
  for (const std::string& line : lines) {
    if (y > 306) break;
    text(line, 28, y, 1, kWhite);
    y += 30;
  }
  for (size_t i = 0; i < rear_.readyCheck.size() && y <= 306; ++i) {
    text(rear_.readyCheck[i], 28, y, 1, kWhite);
    y += 30;
  }
}

void Display7c::drawResults() {
  auto& lcd = board_.lcd();
  const std::optional<std::string> link = ui_->resultsLink();
  if (!link) {
    text("No results yet", 42, 136, 2, kMuted);
    return;
  }
  text("Scan to import the results", 34, 104, 1, kWhite);
  lcd.fillRect(42, 142, 310, 310, kWhite);
  lcd.qrcode(link->c_str(), 48, 148, 298, 20, true);
  text(ui_->resultsPageLabel(), 390, 184, 2, kWhite);
  text("The site opens the meeting report.", 390, 232, 1, kMuted);
  text("Results stay on Tommy until acknowledged.", 390, 272, 1, kMuted);
}

void Display7c::drawSettings() {
  auto& lcd = board_.lcd();
  text("Pairing", 420, 94, 1, kWhite);
  if (!rear_.pairCode.empty()) {
    text("Code " + rear_.pairCode, 420, 136, 2, kWhite);
    if (!rear_.pairLink.empty()) {
      lcd.fillRect(420, 188, 230, 230, kWhite);
      lcd.qrcode(rear_.pairLink.c_str(), 425, 193, 220, 20, true);
    }
  } else {
    text("No pairing code active", 420, 136, 1, kMuted);
  }
  text("Firmware storage: LittleFS", 420, 432, 1, kMuted);
}

void Display7c::drawButtons() {
  auto& lcd = board_.lcd();
  for (const UiButton& button : ui_->buttons()) {
    const Rect& r = button.r;
    const uint16_t fill = !button.enabled ? kGray : button.selected ? kBlue : kPanel;
    lcd.fillRoundRect(r.x, r.y, r.w, r.h, 8, fill);
    lcd.drawRoundRect(r.x, r.y, r.w, r.h, 8, button.selected ? kWhite : kMuted);
    lcd.setFont(&fonts::FreeSans12pt7b);
    lcd.setTextSize(1);
    lcd.setTextColor(button.enabled ? kWhite : kMuted, fill);
    lcd.setTextDatum(middle_center);
    lcd.drawString(button.label.c_str(), r.x + r.w / 2, r.y + r.h / 2);
  }
}

}  // namespace tommy

#endif
