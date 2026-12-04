// IoLink: the screen board's side of the link to the I/O board (light panel, lamps, buzzer).
#include <unity.h>

#include <string>
#include <vector>

#include "io_link.h"
#include "tommy_link.h"

using namespace tommy;

namespace {

struct FakeTransport : IoLink::Transport {
  std::vector<std::string> now, mqtt;
  uint8_t wire = 0xFF;
  bool beat = false;
  int beats = 0;
  void sendNow(const std::string& packet) override { now.push_back(packet); }
  void sendMqtt(const std::string& line) override { mqtt.push_back(line); }
  void setWires(uint8_t code, bool b) override {
    if (b != beat) ++beats;
    wire = code;
    beat = b;
  }
};

const int64_t T0 = 1760000000000;

Profile speech() {
  Profile p;
  p.green = 300;
  p.amber = 360;
  p.red = 420;
  p.graceSeconds = 30;
  return p;
}

LinkDown lastDown(const FakeTransport& t) {
  char line[160];
  TEST_ASSERT_FALSE(t.now.empty());
  TEST_ASSERT_TRUE(linkNowUnwrap(reinterpret_cast<const uint8_t*>(t.now.back().data()), t.now.back().size(), "tommy-01", line, sizeof line));
  LinkDown d;
  TEST_ASSERT_TRUE(linkDecodeDown(line, d));
  return d;
}

std::string up(uint16_t ack, uint16_t keyId = 0, char key = 0) {
  LinkUp u;
  u.ackId = ack;
  u.tempX10 = 312;
  u.level = 1;
  u.fan = 1;
  u.flags = 5;
  u.keyId = keyId;
  u.key = key;
  char out[120];
  const size_t n = linkEncodeUp(u, out, sizeof out);
  out[n - 1] = 0;
  return out;
}

void running(IoLink& link, int64_t at, int64_t elapsed = 0) {
  SignalDetails d;
  d.activity = "Speech";
  d.profile = speech();
  d.person = "Ada";
  link.setSignal(Signal::None, d);
  link.setClock(ClockState{elapsed, at, true, true});
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_signal_follows_its_own_clock() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  running(link, T0);
  link.tick(T0);
  TEST_ASSERT_EQUAL(0, lastDown(t).sig);
  // No new setSignal: the link derives green, amber, red, overtime from the clock (never frozen).
  link.tick(T0 + 300000);
  TEST_ASSERT_EQUAL(1, lastDown(t).sig);
  link.tick(T0 + 360000);
  TEST_ASSERT_EQUAL(2, lastDown(t).sig);
  link.tick(T0 + 420000);
  TEST_ASSERT_EQUAL(3, lastDown(t).sig);
  link.tick(T0 + 451000);
  TEST_ASSERT_EQUAL(4, lastDown(t).sig);
  // Stopped: it stays on the signal it was given.
  link.setSignal(Signal::Amber, SignalDetails{});
  link.setClock(ClockState{365000, T0 + 500000, false, true});
  link.tick(T0 + 900000);
  TEST_ASSERT_EQUAL(2, lastDown(t).sig);
}

void test_no_name_crosses_the_link() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  running(link, T0);
  link.tick(T0);
  TEST_ASSERT_TRUE(t.now.back().find("Ada") == std::string::npos);
  TEST_ASSERT_EQUAL_STRING("-", lastDown(t).name);
}

void test_espnow_every_100ms_or_at_once_on_a_change() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  link.tick(T0);
  link.tick(T0 + 50);
  TEST_ASSERT_EQUAL(1, t.now.size());
  link.tick(T0 + 100);
  TEST_ASSERT_EQUAL(2, t.now.size());
  link.showTest(Signal::Red);
  link.tick(T0 + 120);
  TEST_ASSERT_EQUAL(3, t.now.size());
  TEST_ASSERT_EQUAL(3, lastDown(t).sig);
  TEST_ASSERT_EQUAL_STRING_LEN("TMY1|tommy-01|$S,", t.now.back().c_str(), 17);
}

void test_broker_only_while_espnow_is_silent() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  link.tick(T0);
  TEST_ASSERT_EQUAL(1, t.mqtt.size());  // nobody answered yet: the broker too
  TEST_ASSERT_TRUE(link.onUp(up(0), true, T0 + 10));
  TEST_ASSERT_EQUAL_STRING("ESP-NOW", link.via(T0 + 10));
  link.showTest(Signal::Green);
  link.tick(T0 + 20);
  TEST_ASSERT_EQUAL(1, t.mqtt.size());  // ESP-NOW answers: the broker stays quiet
  // ESP-NOW silent for 3 s, answers by the broker: the line goes there, on change or every 2 s.
  TEST_ASSERT_TRUE(link.onUp(up(0), false, T0 + 3100));
  link.tick(T0 + 3100);
  TEST_ASSERT_EQUAL(2, t.mqtt.size());
  link.tick(T0 + 4000);
  TEST_ASSERT_EQUAL(2, t.mqtt.size());
  link.tick(T0 + 5200);
  TEST_ASSERT_EQUAL(3, t.mqtt.size());
  TEST_ASSERT_EQUAL_STRING("broker", link.via(T0 + 5200));
  TEST_ASSERT_EQUAL_STRING("wires only", link.via(T0 + 20000));
}

void test_the_reminder_beep_waits_for_its_ack_and_respects_sound_off() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  link.pulse(80);
  link.tick(T0);
  LinkDown d = lastDown(t);
  TEST_ASSERT_EQUAL('B', d.kind);
  TEST_ASSERT_EQUAL(80, d.a[2]);
  const uint16_t id = d.actId;
  TEST_ASSERT_NOT_EQUAL(0, id);
  link.tick(T0 + 100);
  TEST_ASSERT_EQUAL(id, lastDown(t).actId);  // resent until acked
  link.onUp(up(id), true, T0 + 110);
  link.tick(T0 + 200);
  TEST_ASSERT_EQUAL(0, lastDown(t).actId);
  // Sound off, or silent: no beep at all.
  link.setSoundOn(false);
  link.pulse(80);
  link.setSoundOn(true);
  link.setSilent(true);
  link.pulse(80);
  link.tick(T0 + 300);
  TEST_ASSERT_EQUAL(0, lastDown(t).actId);
  // cue() makes no sound: the panel's three flashes are the cue.
  link.setSilent(false);
  link.cue(Signal::Green);
  link.tick(T0 + 400);
  TEST_ASSERT_EQUAL(0, lastDown(t).actId);
}

void test_connection_light_only_outside_speeches() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  link.setConnectionLight(ConnectionLight::Waiting);
  link.tick(T0);
  TEST_ASSERT_EQUAL(LINK_SIG_WAITING, lastDown(t).sig);
  TEST_ASSERT_EQUAL(0, t.wire);  // never on the lamps' wires
  link.setConnectionLight(ConnectionLight::Received);
  link.tick(T0 + 10);
  TEST_ASSERT_EQUAL(LINK_SIG_RECEIVED, lastDown(t).sig);
  running(link, T0 + 20);
  link.tick(T0 + 20);
  TEST_ASSERT_EQUAL(0, lastDown(t).sig);
}

void test_wires_carry_the_colour_and_a_heartbeat() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  running(link, T0, 400000);  // red
  for (int64_t ms = 0; ms <= 1000; ms += 50) link.tick(T0 + ms);
  TEST_ASSERT_EQUAL(3, t.wire);
  TEST_ASSERT_GREATER_OR_EQUAL(4, t.beats);
}

void test_remote_keys_once_and_never_replayed_after_a_reconnect() {
  FakeTransport t;
  IoLink link("tommy-01", t);
  link.onUp(up(0, 7, 'S'), true, T0);  // first id after connecting: only remembered
  TEST_ASSERT_FALSE(link.takeKey().has_value());
  link.onUp(up(0, 8, 'N'), true, T0 + 100);
  TEST_ASSERT_EQUAL('N', *link.takeKey());
  link.onUp(up(0, 8, 'N'), true, T0 + 200);
  TEST_ASSERT_FALSE(link.takeKey().has_value());
  link.onUp(up(0, 9, 'S'), true, T0 + 20000);  // link was down: remembered, not replayed
  TEST_ASSERT_FALSE(link.takeKey().has_value());
  TEST_ASSERT_EQUAL(312, link.readings().tempX10);
  TEST_ASSERT_FALSE(link.onUp("$R,garbage*00", true, T0));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_signal_follows_its_own_clock);
  RUN_TEST(test_no_name_crosses_the_link);
  RUN_TEST(test_espnow_every_100ms_or_at_once_on_a_change);
  RUN_TEST(test_broker_only_while_espnow_is_silent);
  RUN_TEST(test_the_reminder_beep_waits_for_its_ack_and_respects_sound_off);
  RUN_TEST(test_connection_light_only_outside_speeches);
  RUN_TEST(test_wires_carry_the_colour_and_a_heartbeat);
  RUN_TEST(test_remote_keys_once_and_never_replayed_after_a_reconnect);
  return UNITY_END();
}
