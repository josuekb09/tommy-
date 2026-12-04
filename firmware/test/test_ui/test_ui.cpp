// TouchUi: the 7" screen's buttons and what a tap or a remote key does, on a real DeviceCore with fakes.
#include <unity.h>

#include <algorithm>

#include "../world.h"
#include "touch_ui.h"

using namespace tommy;

namespace {

struct NullTransport : IoLink::Transport {
  void sendNow(const std::string&) override {}
  void sendMqtt(const std::string&) override {}
  void setWires(uint8_t, bool) override {}
};

const UiButton* find(const std::vector<UiButton>& all, const std::string& label) {
  auto it = std::find_if(all.begin(), all.end(), [&](const UiButton& b) { return b.label == label; });
  return it == all.end() ? nullptr : &*it;
}

bool tapLabel(TouchUi& ui, const std::string& label) {
  const std::vector<UiButton> all = ui.buttons();
  const UiButton* b = find(all, label);
  TEST_ASSERT_NOT_NULL_MESSAGE(b, label.c_str());
  return ui.tap(b->r.x + b->r.w / 2, b->r.y + b->r.h / 2);
}

struct Setup {
  World w;
  NullTransport transport;
  IoLink io{"tommy-01", transport};
  TouchUi ui{*w.device, &io};
  Setup(bool loaded = true) {
    w.pair();
    if (loaded) w.load("pinelands");
  }
};

}  // namespace

void setUp() {}
void tearDown() {}

void test_tabs_and_layout_fit_the_screen() {
  Setup s;
  for (const UiButton& b : s.ui.buttons()) {
    TEST_ASSERT_TRUE(b.r.x >= 0 && b.r.y >= 0 && b.r.x + b.r.w <= TouchUi::kWidth && b.r.y + b.r.h <= TouchUi::kHeight);
  }
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Queue"));
  TEST_ASSERT_EQUAL(static_cast<int>(UiScreen::Queue), static_cast<int>(s.ui.screen()));
  TEST_ASSERT_FALSE(s.ui.tap(799, 60));  // nothing there
}

void test_start_and_stop_from_the_timer_screen() {
  Setup s;
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Start"));
  TEST_ASSERT_TRUE(s.w.device->busyItem().has_value());
  s.w.clock.now += 65000;
  TEST_ASSERT_TRUE(tapLabel(s.ui, "+10 s"));
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Stop"));
  TEST_ASSERT_FALSE(s.w.device->busyItem().has_value());
  TEST_ASSERT_EQUAL(1, s.w.device->queue().size());
  // A stopped speech cannot start again: the button is disabled.
  const UiButton* start = find(s.ui.buttons(), "Start");
  TEST_ASSERT_TRUE(start == nullptr || !start->enabled);
}

void test_queue_select_skip_move_and_guest() {
  Setup s;
  tapLabel(s.ui, "Queue");
  std::vector<UiButton> all = s.ui.buttons();
  const auto row = std::find_if(all.begin(), all.end(), [](const UiButton& b) { return b.action == UiAction::Select && !b.selected; });
  TEST_ASSERT_TRUE(row != all.end());
  const std::string id = row->arg;
  TEST_ASSERT_TRUE(s.ui.tap(row->r.x + 5, row->r.y + 5));
  TEST_ASSERT_EQUAL_STRING(id.c_str(), s.w.device->selectedId().c_str());
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Skip"));
  TEST_ASSERT_EQUAL(1, s.w.device->outbox().size());
  TEST_ASSERT_FALSE(find(s.ui.buttons(), "Skip")->enabled);  // already skipped
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Move later"));
  if (s.w.device->programme()->tableTopics) {
    const size_t before = s.w.device->items().size();
    TEST_ASSERT_TRUE(tapLabel(s.ui, "+ Guest"));
    TEST_ASSERT_EQUAL(before + 1, s.w.device->items().size());
  }
}

void test_remote_keys() {
  Setup s;
  tapLabel(s.ui, "Settings");
  const std::string first = s.w.device->selectedId();
  TEST_ASSERT_TRUE(s.ui.key('N'));  // next speaker, back on the timer
  TEST_ASSERT_EQUAL(static_cast<int>(UiScreen::Timer), static_cast<int>(s.ui.screen()));
  TEST_ASSERT_TRUE(first != s.w.device->selectedId());
  TEST_ASSERT_TRUE(s.ui.key('S'));
  TEST_ASSERT_TRUE(s.w.device->busyItem().has_value());
  TEST_ASSERT_FALSE(s.ui.key('N'));  // never leaves a speech being timed
  s.w.clock.now += 1000;
  TEST_ASSERT_TRUE(s.ui.key('X'));
  TEST_ASSERT_FALSE(s.w.device->busyItem().has_value());
  TEST_ASSERT_FALSE(s.ui.key('?'));
}

void test_ready_check_and_rehearsal() {
  Setup s(false);
  tapLabel(s.ui, "Ready");
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Ready for tonight"));
  const std::vector<std::string> lines = s.ui.readyLines(s.w.clock.now);
  TEST_ASSERT_TRUE(std::any_of(lines.begin(), lines.end(), [](const std::string& l) { return l.rfind("Light panel: ", 0) == 0; }));
  TEST_ASSERT_TRUE(tapLabel(s.ui, "2-3 min"));
  TEST_ASSERT_EQUAL(static_cast<int>(UiScreen::Timer), static_cast<int>(s.ui.screen()));
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Start"));
  // With a programme, rehearsal buttons are gone.
  Setup loaded;
  tapLabel(loaded.ui, "Ready");
  TEST_ASSERT_NULL(find(loaded.ui.buttons(), "2-3 min"));
}

void test_results_pages_and_settings() {
  Setup s;
  tapLabel(s.ui, "Start");
  s.w.clock.now += 300000;
  tapLabel(s.ui, "Stop");
  tapLabel(s.ui, "Results");
  TEST_ASSERT_TRUE(s.ui.resultsLink().has_value());
  TEST_ASSERT_TRUE(s.ui.resultsLink()->rfind("https://tommy.test/#/import?d=", 0) == 0);
  tapLabel(s.ui, "Settings");
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Sound: on"));
  TEST_ASSERT_FALSE(s.io.soundOn());
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Light +"));
  TEST_ASSERT_EQUAL(50, s.ui.brightness());
  TEST_ASSERT_TRUE(tapLabel(s.ui, "Pair another browser"));
  TEST_ASSERT_TRUE(s.w.device->code().has_value());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_tabs_and_layout_fit_the_screen);
  RUN_TEST(test_start_and_stop_from_the_timer_screen);
  RUN_TEST(test_queue_select_skip_move_and_guest);
  RUN_TEST(test_remote_keys);
  RUN_TEST(test_ready_check_and_rehearsal);
  RUN_TEST(test_results_pages_and_settings);
  return UNITY_END();
}
