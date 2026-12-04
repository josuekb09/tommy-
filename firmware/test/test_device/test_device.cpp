// The device side of DEVICE_PROTOCOL.md on fakes: pairing, programme, "never
// swap during a speech", the result queue until result_ack, reboot recovery,
// cues and contest mode. Same scenarios as src/device/link.test.ts.

#include <unity.h>

#include <memory>
#include <string>

#include "../repo_file.h"
#include "device_core.h"
#include "fakes.h"

using namespace tommy;

namespace {

const std::string kToken = "fixture-token-0123456789abcdef";
const int64_t kT0 = 1760000000000;

std::string replaced(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  TEST_ASSERT_TRUE_MESSAGE(at != std::string::npos, from.c_str());
  return text.replace(at, from.size(), to);
}

std::string pinelands(int rev = 1) {
  const std::string text = readRepoFile("firmware/test/fixtures/programme-pinelands.json");
  TEST_ASSERT_FALSE_MESSAGE(text.empty(), "fixture file not found");
  return rev == 1 ? text : replaced(text, "\"rev\":1", "\"rev\":" + std::to_string(rev));
}

std::string command(const std::string& cmd, const std::string& val = "", const std::string& tok = kToken) {
  return "{\"v\":1,\"cmd\":\"" + cmd + "\"" + (val.empty() ? "" : ",\"val\":" + val) + ",\"tok\":\"" + tok + "\"}";
}

/** A broker, the site's connection, and a Tommy with its flash. */
struct World {
  FakeBroker broker;
  FakeNetwork site{broker};
  FakeNetwork net{broker};
  FakeStorage flash;
  FakeClock clock;
  FakeSignalOutput output;
  FakeDisplay display;
  std::unique_ptr<DeviceCore> device;
  Topics t = topicsFor("tommy-01");

  World() {
    clock.now = kT0;
    site.connect();
    boot();
  }
  /** (Re)starts the device on the same flash, like a reboot. */
  void boot() {
    if (device) net.drop();
    device.reset(new DeviceCore(DeviceCore::Deps{net, flash, clock, [] { return 482913u; }, "tommy-01", "Tommy", "test", &output, &display}));
    device->begin();
    net.connect();
  }
  void pair() { site.publish(t.cmd, command("pair", "{\"code\":\"482913\",\"token\":\"" + kToken + "\",\"name\":\"Chrome\"}"), false); }
  std::vector<std::string> events() const { return broker.on(t.event); }
  std::string lastEvent() const {
    const std::vector<std::string> all = events();
    return all.empty() ? "" : all.back();
  }
  void loaded() {
    pair();
    site.publish(t.meeting, pinelands(), true);
  }
};

void test_pairing_with_the_code_on_screen() {
  World w;
  TEST_ASSERT_EQUAL_STRING("482913", w.device->code().value_or("").c_str());
  TEST_ASSERT_EQUAL_STRING("{\"id\":\"tommy-01\",\"name\":\"Tommy\",\"fw\":\"test\"}", w.broker.retained["tommy/pair/482913"].c_str());
  TEST_ASSERT_EQUAL_STRING("online", w.broker.retained[w.t.status].c_str());

  // A wrong code is refused, and the code stays on screen.
  w.site.publish(w.t.cmd, command("pair", "{\"code\":\"111111\",\"token\":\"" + kToken + "\"}"), false);
  TEST_ASSERT_EQUAL_STRING(("{\"ev\":\"pairFailed\",\"token\":\"" + kToken + "\"}").c_str(), w.lastEvent().c_str());
  TEST_ASSERT_TRUE(w.device->tokens().empty());

  w.pair();
  TEST_ASSERT_EQUAL_STRING(("{\"ev\":\"paired\",\"token\":\"" + kToken + "\"}").c_str(), w.lastEvent().c_str());
  TEST_ASSERT_EQUAL(1, w.device->tokens().size());
  TEST_ASSERT_FALSE(w.device->code().has_value());
  TEST_ASSERT_EQUAL(0, w.broker.retained.count("tommy/pair/482913"));  // announcement cleared
  // The token survives a reboot.
  w.boot();
  TEST_ASSERT_EQUAL(1, w.device->tokens().size());
}

void test_commands_need_a_paired_token() {
  World w;
  w.pair();
  const size_t before = w.events().size();
  w.site.publish(w.t.cmd, command("ping", "", "stranger-token-000000"), false);
  TEST_ASSERT_EQUAL(before, w.events().size());
  w.site.publish(w.t.cmd, command("ping"), false);
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"pong\"}", w.lastEvent().c_str());
  // Unpairing the last browser shows a new code.
  w.site.publish(w.t.cmd, command("unpair"), false);
  TEST_ASSERT_TRUE(w.device->tokens().empty());
  TEST_ASSERT_TRUE(w.device->code().has_value());
}

void test_loads_the_programme_and_keeps_it_when_the_site_clears_the_retained_copy() {
  World w;
  w.loaded();
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"meeting_loaded\",\"meetingId\":\"pinelands\",\"rev\":1}", w.lastEvent().c_str());
  TEST_ASSERT_TRUE(w.device->programme().has_value());
  TEST_ASSERT_EQUAL(1, w.flash.files.count(DeviceCore::kMeetingKey));
  TEST_ASSERT_EQUAL_STRING("pinelands-7", w.device->selectedId().c_str());  // first item not yet timed

  // The site clears the retained programme once it has meeting_loaded: the device keeps its copy.
  w.site.publish(w.t.meeting, "", true);
  TEST_ASSERT_EQUAL(0, w.broker.retained.count(w.t.meeting));
  TEST_ASSERT_TRUE(w.device->programme().has_value());

  // No network at boot: the programme comes from /meeting.json.
  w.boot();
  TEST_ASSERT_TRUE(w.device->programme().has_value());
  TEST_ASSERT_EQUAL(6, w.device->programme()->items.size());
}

void test_same_rev_again_is_confirmed_and_older_rev_is_refused() {
  World w;
  w.loaded();
  w.site.publish(w.t.meeting, pinelands(3), true);
  TEST_ASSERT_EQUAL_INT64(3, w.device->programme()->rev);
  const size_t before = w.events().size();
  // A reconnecting device gets the retained copy again: confirmed, nothing reloaded.
  w.boot();
  TEST_ASSERT_GREATER_THAN(before, w.events().size());
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"meeting_loaded\",\"meetingId\":\"pinelands\",\"rev\":3}", w.lastEvent().c_str());
  w.site.publish(w.t.meeting, pinelands(2), true);
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"stale_rev\",\"meetingId\":\"pinelands\",\"rev\":2}", w.lastEvent().c_str());
  TEST_ASSERT_EQUAL_INT64(3, w.device->programme()->rev);
}

void test_refused_programmes_say_why() {
  World w;
  w.site.publish(w.t.meeting, pinelands(), true);  // not paired yet
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"bad_token\",\"meetingId\":\"pinelands\",\"rev\":1}", w.lastEvent().c_str());
  TEST_ASSERT_FALSE(w.device->programme().has_value());
  w.pair();
  w.site.publish(w.t.meeting, replaced(pinelands(), "\"v\":1", "\"v\":2"), true);
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"bad_version\",\"meetingId\":\"pinelands\",\"rev\":1}", w.lastEvent().c_str());
  w.site.publish(w.t.meeting, "{oops", true);
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"invalid\",\"message\":\"Not JSON\"}", w.lastEvent().c_str());
}

void test_never_swaps_the_programme_during_a_speech() {
  World w;
  w.loaded();
  TEST_ASSERT_TRUE(w.device->press(Input::Start));
  w.clock.now += 60000;
  const std::string rev2 = replaced(pinelands(2), "\"title\":\"Meeting\"", "\"title\":\"Pinelands\"");
  w.site.publish(w.t.meeting, rev2, true);
  // Stored and acknowledged, but the speech goes on with the programme it started with.
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"meeting_loaded\",\"meetingId\":\"pinelands\",\"rev\":2}", w.lastEvent().c_str());
  TEST_ASSERT_EQUAL_INT64(1, w.device->programme()->rev);
  TEST_ASSERT_EQUAL_INT64(2, w.device->pending()->rev);
  TEST_ASSERT_EQUAL(1, w.flash.files.count(DeviceCore::kPendingKey));
  // Sending the same rev again during the speech is confirmed, not reloaded.
  w.site.publish(w.t.meeting, rev2, true);
  TEST_ASSERT_EQUAL_INT64(1, w.device->programme()->rev);

  w.clock.now += 300000;
  TEST_ASSERT_TRUE(w.device->press(Input::Stop));
  TEST_ASSERT_EQUAL_INT64(2, w.device->programme()->rev);
  TEST_ASSERT_EQUAL_STRING("Pinelands", w.device->programme()->title.c_str());
  TEST_ASSERT_FALSE(w.device->pending().has_value());
  TEST_ASSERT_EQUAL(0, w.flash.files.count(DeviceCore::kPendingKey));
  // Same meeting: the timed log is kept.
  TEST_ASSERT_EQUAL(2, w.device->log("pinelands-7").size());
}

void test_results_wait_in_flash_until_result_ack() {
  World w;
  w.loaded();
  TEST_ASSERT_FALSE(w.device->press(Input::Stop));  // Stop before Start: not recorded
  TEST_ASSERT_TRUE(w.device->press(Input::Start));
  TEST_ASSERT_FALSE(w.device->press(Input::Start));  // double tap: not recorded
  w.clock.now += 370000;
  TEST_ASSERT_TRUE(w.device->press(Input::Stop));
  TEST_ASSERT_EQUAL(2, w.device->log("pinelands-7").size());

  const std::vector<std::string> sent = w.broker.on(w.t.result);
  TEST_ASSERT_EQUAL(1, sent.size());
  TEST_ASSERT_EQUAL_STRING(
      "{\"v\":1,\"type\":\"result\",\"meetingId\":\"pinelands\",\"itemId\":\"pinelands-7\",\"actions\":[{\"type\":\"start\","
      "\"at\":1760000000000},{\"type\":\"stop\",\"at\":1760000370000}],\"elapsedMs\":370000,\"signalReached\":\"amber\","
      "\"seq\":1,\"clock\":\"epoch\"}",
      sent[0].c_str());
  TEST_ASSERT_EQUAL(1, w.device->queue().size());

  // Network lost, Tommy restarts: the result is still in flash and is sent again on connection.
  w.boot();
  TEST_ASSERT_EQUAL(1, w.device->queue().size());
  TEST_ASSERT_EQUAL(2, w.broker.on(w.t.result).size());
  TEST_ASSERT_EQUAL_STRING(sent[0].c_str(), w.broker.on(w.t.result).back().c_str());

  // A wrong ack removes nothing; the right one removes it, also from flash.
  w.site.publish(w.t.cmd, command("result_ack", "{\"meetingId\":\"pinelands\",\"itemId\":\"pinelands-7\",\"seq\":2}"), false);
  TEST_ASSERT_EQUAL(1, w.device->queue().size());
  w.site.publish(w.t.cmd, command("result_ack", "{\"meetingId\":\"pinelands\",\"itemId\":\"pinelands-7\",\"seq\":1}"), false);
  TEST_ASSERT_EQUAL(0, w.device->queue().size());
  w.boot();
  TEST_ASSERT_EQUAL(0, w.device->queue().size());
  TEST_ASSERT_EQUAL(2, w.broker.on(w.t.result).size());  // acknowledged: not sent again
}

void test_failed_flash_write_does_not_ack_a_programme_or_publish_a_result() {
  World w;
  w.loaded();
  const size_t eventsBefore = w.broker.on(w.t.event).size();
  w.flash.failWrites = true;
  w.site.publish(w.t.meeting, pinelands(2), true);
  TEST_ASSERT_EQUAL_INT64(1, w.device->programme()->rev);
  TEST_ASSERT_EQUAL(eventsBefore, w.broker.on(w.t.event).size());

  w.flash.failWrites = false;
  w.site.publish(w.t.meeting, pinelands(2), true);  // retained delivery/retry persists before acknowledging it
  TEST_ASSERT_EQUAL_INT64(2, w.device->programme()->rev);
  TEST_ASSERT_TRUE(w.lastEvent().find("\"rev\":2") != std::string::npos);

  w.device->select("pinelands-7");
  TEST_ASSERT_TRUE(w.device->press(Input::Start));
  w.clock.now += 1000;
  w.flash.failWrites = true;
  TEST_ASSERT_FALSE(w.device->press(Input::Stop));
  TEST_ASSERT_EQUAL(1, w.device->log("pinelands-7").size());
  TEST_ASSERT_EQUAL(0, w.device->queue().size());
  TEST_ASSERT_EQUAL(0, w.broker.on(w.t.result).size());

  w.flash.failWrites = false;
  TEST_ASSERT_TRUE(w.device->press(Input::Stop));
  TEST_ASSERT_EQUAL(1, w.device->queue().size());
  TEST_ASSERT_EQUAL(1, w.broker.on(w.t.result).size());
  TEST_ASSERT_TRUE(w.flash.files[DeviceCore::kStateKey].find("pinelands-7") != std::string::npos);
}

void test_plus_10s_after_stop_sends_a_new_result_with_the_next_seq() {
  World w;
  w.loaded();
  w.device->press(Input::Start);
  w.clock.now += 290000;
  w.device->press(Input::Stop);
  w.clock.now += 5000;
  TEST_ASSERT_TRUE(w.device->press(Input::Offset));
  TEST_ASSERT_EQUAL(2, w.device->queue().size());
  TEST_ASSERT_EQUAL_INT64(2, w.device->queue().back().seq);
  TEST_ASSERT_TRUE(w.device->queue().back().json.find("\"elapsedMs\":300000") != std::string::npos);
  TEST_ASSERT_TRUE(w.device->queue().back().json.find("\"signalReached\":\"green\"") != std::string::npos);
}

void test_without_sntp_results_use_the_device_clock() {
  World w;
  w.clock.synced = false;
  w.loaded();
  w.device->press(Input::Start);
  w.clock.now += 1000;
  w.device->press(Input::Stop);
  TEST_ASSERT_TRUE(w.device->queue().back().json.find("\"clock\":\"device\"") != std::string::npos);
}

void test_one_speech_at_a_time() {
  World w;
  w.loaded();
  w.device->press(Input::Start);
  w.device->select("pinelands-8");
  TEST_ASSERT_FALSE(w.device->press(Input::Start));
  TEST_ASSERT_TRUE(w.device->log("pinelands-8").empty());
}

void test_reboot_mid_speech_recovers_the_exact_time_without_a_buzz() {
  World w;
  w.loaded();
  w.device->tick();
  w.device->press(Input::Start);
  w.clock.now += 310000;
  w.device->tick();
  TEST_ASSERT_EQUAL(1, w.output.cues().size());  // green
  w.boot();
  w.clock.now += 10000;  // 5:20 since Start, the reboot included
  const std::optional<ItemView> busy = w.device->busyItem();
  TEST_ASSERT_TRUE(busy.has_value());
  TEST_ASSERT_EQUAL_INT64(320000, busy->elapsedMs);
  TEST_ASSERT_EQUAL_STRING("green", toString(busy->signal));
  w.device->tick();
  TEST_ASSERT_EQUAL(1, w.output.cues().size());  // green is not replayed after the reboot
}

void test_cues_only_when_the_signal_moves_up_while_running() {
  World w;
  w.loaded();
  w.device->tick();
  w.device->press(Input::Start);
  for (int64_t s = 0; s <= 460; s += 10) {
    w.clock.now = kT0 + s * 1000;
    w.device->tick();
  }
  const std::vector<Signal> cues = w.output.cues();
  TEST_ASSERT_EQUAL(4, cues.size());
  TEST_ASSERT_EQUAL_STRING("green", toString(cues[0]));
  TEST_ASSERT_EQUAL_STRING("amber", toString(cues[1]));
  TEST_ASSERT_EQUAL_STRING("red", toString(cues[2]));
  TEST_ASSERT_EQUAL_STRING("overtime", toString(cues[3]));
  // Stop does not cue.
  w.device->press(Input::Stop);
  w.device->tick();
  TEST_ASSERT_EQUAL(4, w.output.cues().size());
}

void test_signal_output_gets_changes_only_and_the_screens_never_rely_on_colour() {
  World w;
  w.loaded();
  w.device->press(Input::Start);
  w.clock.now = kT0 + 300000;
  w.device->tick();
  const size_t calls = w.output.calls.size();
  w.clock.now += 100;
  w.device->tick();  // nothing changed: nothing sent
  TEST_ASSERT_EQUAL(calls, w.output.calls.size());
  TEST_ASSERT_EQUAL_STRING("GREEN", w.display.front.word.c_str());
  TEST_ASSERT_EQUAL_STRING("May Khine Kyaw", w.display.front.person.c_str());
  TEST_ASSERT_EQUAL_STRING("5:00", w.display.rear.elapsed.c_str());
  TEST_ASSERT_EQUAL_STRING("Connected", w.display.rear.status.c_str());
  // The output can keep the clock going on its own (displayAt).
  const FakeSignalOutput::Call* clock = nullptr;
  const FakeSignalOutput::Call* signal = nullptr;
  for (const auto& c : w.output.calls) {
    if (c.method == "setClock") clock = &c;
    if (c.method == "setSignal") signal = &c;
  }
  TEST_ASSERT_NOT_NULL(clock);
  TEST_ASSERT_NOT_NULL(signal);
  TEST_ASSERT_TRUE(clock->clock.running);
  const Displayed later = displayAt(signal->signal, signal->details, clock->clock, kT0 + 360000);
  TEST_ASSERT_EQUAL_STRING("amber", toString(later.signal));
  TEST_ASSERT_EQUAL_INT64(360000, later.elapsedMs);
}

void test_contest_mode_never_shows_a_name_to_the_speaker() {
  World w;
  w.pair();
  w.site.publish(w.t.meeting, replaced(pinelands(), "\"contest\":false", "\"contest\":true"), true);
  TEST_ASSERT_TRUE(w.device->programme()->contest);
  w.device->press(Input::Start);
  w.device->tick();
  TEST_ASSERT_EQUAL_STRING("", w.display.front.person.c_str());
  TEST_ASSERT_EQUAL_STRING("May Khine Kyaw", w.display.rear.person.c_str());  // the Timer still sees it
  for (const auto& c : w.output.calls)
    if (c.method == "setSignal") TEST_ASSERT_FALSE(c.details.person.has_value());
}

void test_a_new_meeting_clears_old_logs_but_keeps_unacknowledged_results() {
  World w;
  w.loaded();
  w.device->press(Input::Start);
  w.clock.now += 1000;
  w.device->press(Input::Stop);
  w.site.publish(w.t.meeting, replaced(pinelands(), "\"meetingId\":\"pinelands\"", "\"meetingId\":\"next-week\""), true);
  TEST_ASSERT_EQUAL_STRING("next-week", w.device->programme()->meetingId.c_str());
  TEST_ASSERT_TRUE(w.device->log("pinelands-7").empty());
  TEST_ASSERT_EQUAL(1, w.device->queue().size());
}

// ---- The fakes themselves ---------------------------------------------------------

void test_fake_broker_keeps_and_clears_retained_messages_and_publishes_the_will() {
  FakeBroker broker;
  FakeNetwork a(broker), b(broker);
  std::vector<std::string> got;
  b.onMessage([&got](const std::string& topic, const std::string& payload) { got.push_back(topic + "=" + payload); });
  a.connect();
  TEST_ASSERT_TRUE(a.publish("x", "1", true));
  b.connect();
  b.subscribe("x");  // gets the retained copy
  a.publish("x", "2", false);
  a.publish("x", "", true);  // clears it
  TEST_ASSERT_EQUAL(0, broker.retained.count("x"));
  TEST_ASSERT_EQUAL(3, got.size());
  TEST_ASSERT_EQUAL_STRING("x=1", got[0].c_str());
  a.setWill("s", "offline", true);
  a.drop();
  TEST_ASSERT_EQUAL_STRING("offline", broker.retained["s"].c_str());
  TEST_ASSERT_FALSE(a.publish("x", "3", false));  // offline: nothing sent
}

void test_fake_storage_and_publisher() {
  FakeStorage storage;
  TEST_ASSERT_FALSE(storage.read("/a").has_value());
  storage.write("/a", "1");
  TEST_ASSERT_EQUAL_STRING("1", storage.read("/a")->c_str());
  TEST_ASSERT_TRUE(storage.remove("/a"));
  storage.failWrites = true;
  TEST_ASSERT_FALSE(storage.write("/a", "2"));

  FakeSignalOutput output;
  SignalPublisher publisher(output);
  SignalPublisher::Snapshot s;
  publisher.update(s);
  TEST_ASSERT_EQUAL(3, output.calls.size());  // first update: signal, clock, silent
  publisher.update(s);
  TEST_ASSERT_EQUAL(3, output.calls.size());
  s.signal = Signal::Green;
  publisher.update(s);
  TEST_ASSERT_EQUAL_STRING("setSignal", output.calls.back().method.c_str());
  s.silent = true;
  publisher.update(s);
  TEST_ASSERT_EQUAL_STRING("setSilent", output.calls.back().method.c_str());
  TEST_ASSERT_EQUAL_STRING("6:10", formatElapsed(370999).c_str());
  TEST_ASSERT_EQUAL_STRING("60:05", formatElapsed(3605000).c_str());
  TEST_ASSERT_EQUAL_STRING("up to 3:00", rangeLabel(Profile{180, 180, 180, 30, false, std::nullopt, true}).c_str());
}

}  // namespace

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_pairing_with_the_code_on_screen);
  RUN_TEST(test_commands_need_a_paired_token);
  RUN_TEST(test_loads_the_programme_and_keeps_it_when_the_site_clears_the_retained_copy);
  RUN_TEST(test_same_rev_again_is_confirmed_and_older_rev_is_refused);
  RUN_TEST(test_refused_programmes_say_why);
  RUN_TEST(test_never_swaps_the_programme_during_a_speech);
  RUN_TEST(test_results_wait_in_flash_until_result_ack);
  RUN_TEST(test_failed_flash_write_does_not_ack_a_programme_or_publish_a_result);
  RUN_TEST(test_plus_10s_after_stop_sends_a_new_result_with_the_next_seq);
  RUN_TEST(test_without_sntp_results_use_the_device_clock);
  RUN_TEST(test_one_speech_at_a_time);
  RUN_TEST(test_reboot_mid_speech_recovers_the_exact_time_without_a_buzz);
  RUN_TEST(test_cues_only_when_the_signal_moves_up_while_running);
  RUN_TEST(test_signal_output_gets_changes_only_and_the_screens_never_rely_on_colour);
  RUN_TEST(test_contest_mode_never_shows_a_name_to_the_speaker);
  RUN_TEST(test_a_new_meeting_clears_old_logs_but_keeps_unacknowledged_results);
  RUN_TEST(test_fake_broker_keeps_and_clears_retained_messages_and_publishes_the_will);
  RUN_TEST(test_fake_storage_and_publisher);
  return UNITY_END();
}
