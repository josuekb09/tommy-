// Phase 4, "a simple connection without stress": QR pairing link, Wi-Fi,
// welcome screen, connection lights, "Ready for tonight", plan B by cable,
// results by QR code, agenda changes on Tommy, the Timer's hint and vibration,
// rehearsal mode. All on fakes (ports.h); the real hardware comes in phase 3b.

#include <unity.h>

#include <cstdio>

#include "../world.h"
#include "qr.h"
#include "wifi.h"

using namespace tommy;

namespace {

std::vector<uint8_t> fromBase64Url(const std::string& text) {
  const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::vector<uint8_t> out;
  uint32_t acc = 0;
  int bits = 0;
  for (char c : text) {
    acc = (acc << 6) | static_cast<uint32_t>(alphabet.find(c));
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
    }
  }
  return out;
}

std::string param(const std::string& link, const std::string& name) {
  const size_t at = link.find(name + "=");
  if (at == std::string::npos) return "";
  const size_t start = at + name.size() + 1;
  return link.substr(start, link.find('&', start) - start);
}

/** Times one speech of `ms` on the selected item. */
void timeSpeech(World& w, int64_t ms) {
  TEST_ASSERT_TRUE(w.device->press(Input::Start));
  w.clock.now += ms;
  TEST_ASSERT_TRUE(w.device->press(Input::Stop));
}

// 1. Pairing by QR code ------------------------------------------------------------

void test_the_pairing_qr_opens_the_site_with_the_code_and_the_id() {
  World w;
  TEST_ASSERT_EQUAL_STRING("https://tommy.test/#/pair?code=482913&id=tommy-01", w.device->pairLink().value_or("").c_str());
  w.tick();
  TEST_ASSERT_EQUAL_STRING("482913", w.display.rear.pairCode.c_str());  // the typed code stays available
  TEST_ASSERT_EQUAL_STRING("https://tommy.test/#/pair?code=482913&id=tommy-01", w.display.rear.pairLink.c_str());
  w.pair();
  TEST_ASSERT_FALSE(w.device->pairLink().has_value());
}

// 2. Wi-Fi ---------------------------------------------------------------------------

void test_wifi_portal_at_first_start_then_the_first_saved_network_in_range() {
  FakeWifiRadio radio;
  FakeStorage flash;
  radio.inRange = {{"Club", "club-pass", -60}, {"Phone", "phone-pass", -40}};
  WifiManager wifi(radio, flash);
  wifi.begin();
  TEST_ASSERT_TRUE(wifi.portalOpen());
  TEST_ASSERT_EQUAL_STRING("Tommy-Setup", radio.accessPoint.value_or("").c_str());

  // A wrong password keeps the portal open.
  TEST_ASSERT_FALSE(wifi.submitPortal("Club", "nope"));
  TEST_ASSERT_TRUE(wifi.portalOpen());
  TEST_ASSERT_TRUE(wifi.submitPortal("Club", "club-pass"));
  TEST_ASSERT_FALSE(wifi.portalOpen());
  TEST_ASSERT_FALSE(radio.accessPoint.has_value());
  TEST_ASSERT_EQUAL_STRING("Club", radio.joined.c_str());
  // The newest network is preferred; the club stays saved.
  TEST_ASSERT_TRUE(wifi.submitPortal("Phone", "phone-pass"));
  TEST_ASSERT_EQUAL(2, wifi.networks().size());
  TEST_ASSERT_EQUAL_STRING("Phone", wifi.networks()[0].ssid.c_str());

  // Next start, at the club (no phone hotspot): joins the first saved network that is in range.
  FakeWifiRadio atClub;
  atClub.inRange = {{"Neighbour", "x", -30}, {"Club", "club-pass", -70}};
  WifiManager again(atClub, flash);
  again.begin();
  TEST_ASSERT_FALSE(again.portalOpen());
  TEST_ASSERT_EQUAL_STRING("Club", atClub.joined.c_str());
  std::vector<std::string> tried = {"Club"};
  TEST_ASSERT_TRUE(atClub.joins == tried);  // Phone was not in range: not even tried
}

// 3 and 4. Welcome screen and connection lights -----------------------------------

void test_connection_lights_and_welcome_screen() {
  World w;
  w.pair();
  w.tick();
  TEST_ASSERT_TRUE(w.lights.current() == ConnectionLight::Waiting);  // blue breathing: waiting for the programme
  w.load();
  w.tick();
  TEST_ASSERT_TRUE(w.lights.current() == ConnectionLight::Received);  // one white turn
  TEST_ASSERT_EQUAL_STRING("Good evening · Meeting · 3 speakers · Ready", w.display.rear.welcome.c_str());
  w.clock.now += DeviceCore::kReceivedLightMs;
  w.tick();
  TEST_ASSERT_TRUE(w.lights.current() == ConnectionLight::Off);

  // Nothing else during a speech, even a new programme.
  w.device->press(Input::Start);
  w.load("pinelands", 2);
  w.tick();
  TEST_ASSERT_TRUE(w.lights.current() == ConnectionLight::Off);
  TEST_ASSERT_EQUAL_STRING("", w.display.rear.welcome.c_str());
}

// 5. Ready for tonight ------------------------------------------------------------------

void test_ready_check_tests_the_leds_and_says_what_is_ready() {
  World w;
  w.pair();
  w.load();
  TEST_ASSERT_TRUE(w.device->startReadyCheck());
  for (int i = 0; i < 4; ++i) {
    w.tick();
    w.clock.now += DeviceCore::kLedTestStepMs;
  }
  TEST_ASSERT_EQUAL(4, w.lights.tests.size());
  TEST_ASSERT_EQUAL_STRING("green", toString(w.lights.tests[0].value_or(Signal::None)));
  TEST_ASSERT_EQUAL_STRING("amber", toString(w.lights.tests[1].value_or(Signal::None)));
  TEST_ASSERT_EQUAL_STRING("red", toString(w.lights.tests[2].value_or(Signal::None)));
  TEST_ASSERT_FALSE(w.lights.tests[3].has_value());
  const std::vector<std::string> lines = w.device->readyCheckLines();
  TEST_ASSERT_EQUAL_STRING("Battery: 87 %", lines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("Wi-Fi and broker: connected", lines[1].c_str());
  TEST_ASSERT_EQUAL_STRING("Programme: Meeting, rev 1, 6 items", lines[2].c_str());
  // Not during a speech.
  w.device->press(Input::Start);
  TEST_ASSERT_FALSE(w.device->startReadyCheck());
}

// 6. Plan B by cable --------------------------------------------------------------------

void test_the_programme_by_cable_is_checked_like_over_the_broker() {
  World w;
  w.pair();
  std::vector<std::string> replies = w.device->onSerialLine(fixtureProgramme("pinelands"));
  TEST_ASSERT_EQUAL(1, replies.size());
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"meeting_loaded\",\"meetingId\":\"pinelands\",\"rev\":1}", replies[0].c_str());
  TEST_ASSERT_TRUE(w.device->programme().has_value());
  TEST_ASSERT_EQUAL(0, w.broker.on(w.t.event).size() - 1);  // only "paired" went over the broker
  // Same rev again: confirmed. Older rev, wrong token, wrong version: refused with the same codes.
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"meeting_loaded\",\"meetingId\":\"pinelands\",\"rev\":1}",
                           w.device->onSerialLine(fixtureProgramme("pinelands"))[0].c_str());
  w.device->onSerialLine(fixtureProgramme("pinelands", 3));
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"stale_rev\",\"meetingId\":\"pinelands\",\"rev\":2}",
                           w.device->onSerialLine(fixtureProgramme("pinelands", 2))[0].c_str());
  TEST_ASSERT_EQUAL_STRING("{\"ev\":\"error\",\"code\":\"bad_token\",\"meetingId\":\"pinelands\",\"rev\":4}",
                           w.device->onSerialLine(replaced(fixtureProgramme("pinelands", 4), kToken, "someone-else-token"))[0].c_str());
  TEST_ASSERT_TRUE(w.device->onSerialLine("").empty());
}

// 7. Results by QR code -------------------------------------------------------------------

void test_deflate_is_standard_raw_deflate() {
  // zlib.deflateRawSync("abc", { strategy: Z_FIXED }) in Node gives 4b 4c 4a 06 00.
  const std::vector<uint8_t> abc = deflateRaw("abc");
  const std::vector<uint8_t> expected = {0x4b, 0x4c, 0x4a, 0x06, 0x00};
  TEST_ASSERT_TRUE(abc == expected);
  const std::string text = "{\"r\":[[\"pinelands-7\",1,1,\"a\",[[\"s\",1760000000000],[\"t\",370000]]],[\"pinelands-8\",2,1,\"g\",[[\"s\",1760000400000],[\"t\",305000]]]]}";
  bool ok = false;
  TEST_ASSERT_EQUAL_STRING(text.c_str(), inflateFixed(deflateRaw(text), &ok).c_str());
  TEST_ASSERT_TRUE(ok);
  TEST_ASSERT_LESS_THAN(text.size(), deflateRaw(text).size());
  std::string long_(2000, 'x');
  TEST_ASSERT_EQUAL_STRING(long_.c_str(), inflateFixed(deflateRaw(long_)).c_str());
  TEST_ASSERT_EQUAL_STRING("-_8AQQ", base64Url({0xfb, 0xff, 0x00, 0x41}).c_str());
  TEST_ASSERT_EQUAL_STRING("5y80k1", payloadKey("tommy").c_str());  // same as payloadKey in qr-links.ts
}

void test_results_qr_codes_carry_every_timed_speech() {
  World w;
  w.pair();
  w.load();
  timeSpeech(w, 370000);
  w.device->select("pinelands-8");
  timeSpeech(w, 305000);
  const std::vector<std::string> links = w.device->resultsLinks();
  TEST_ASSERT_EQUAL(1, links.size());
  TEST_ASSERT_EQUAL(0, links[0].find("https://tommy.test/#/import?d="));
  TEST_ASSERT_EQUAL_STRING("1-1", param(links[0], "p").c_str());
  const std::string data = param(links[0], "d");
  TEST_ASSERT_EQUAL_STRING(payloadKey(data).c_str(), param(links[0], "k").c_str());
  bool ok = false;
  const std::string json = inflateFixed(fromBase64Url(data), &ok);
  TEST_ASSERT_TRUE(ok);
  TEST_ASSERT_EQUAL_STRING(
      "{\"v\":1,\"i\":\"tommy-01\",\"m\":\"pinelands\",\"r\":[[\"pinelands-7\",1,1,\"a\",[[\"s\",1760000000000],[\"t\",370000]]],"
      "[\"pinelands-8\",2,1,\"g\",[[\"s\",1760000370000],[\"t\",305000]]]]}",
      json.c_str());
  // For the site's test (scripts/qr-links golden): the exact link Tommy shows.
  std::printf("QR_SAMPLE %s\n", links[0].c_str());
}

void test_many_results_are_split_into_numbered_qr_codes() {
  DeviceResult r;
  r.meetingId = "m";
  for (int i = 0; i < 40; ++i) r.actions.push_back(Action{ActionType::Offset, 1000LL * i * i * 37 + i, 7 + i * 13});
  r.actions.front().type = ActionType::Start;
  r.actions.push_back(Action{ActionType::Stop, 9999999});
  std::vector<DeviceResult> results;
  for (int i = 0; i < 6; ++i) {
    r.itemId = "item-" + std::to_string(i);
    r.seq = i + 1;
    results.push_back(r);
  }
  const std::vector<std::string> links = resultsLinks("https://tommy.test", "tommy-01", "m", results);
  TEST_ASSERT_GREATER_THAN(1, links.size());
  std::string joined;
  for (size_t i = 0; i < links.size(); ++i) {
    const std::string d = param(links[i], "d");
    TEST_ASSERT_LESS_OR_EQUAL(kQrChunkChars, d.size());
    TEST_ASSERT_EQUAL_STRING((std::to_string(i + 1) + "-" + std::to_string(links.size())).c_str(), param(links[i], "p").c_str());
    TEST_ASSERT_EQUAL_STRING(param(links[0], "k").c_str(), param(links[i], "k").c_str());
    joined += d;
  }
  TEST_ASSERT_EQUAL_STRING(compactResults("tommy-01", "m", results).c_str(), inflateFixed(fromBase64Url(joined)).c_str());
}

// 8. Agenda changes on Tommy ---------------------------------------------------------------

void test_skip_move_and_guest_are_sent_until_agenda_ack() {
  World w;
  w.pair();
  w.load("capetown");
  const std::string first = w.device->programme()->items[4].id;  // the first speaker
  TEST_ASSERT_TRUE(w.device->skip(first));
  TEST_ASSERT_FALSE(w.device->skip(first));
  w.device->select(first);
  TEST_ASSERT_FALSE(w.device->press(Input::Start));  // a skipped speaker is not timed
  TEST_ASSERT_EQUAL_STRING(("{\"ev\":\"agenda\",\"meetingId\":\"capetown\",\"seq\":1,\"op\":\"skip\",\"itemId\":\"" + first + "\"}").c_str(),
                           w.lastOn(w.t.event).c_str());

  const std::string second = w.device->programme()->items[5].id;
  const std::string third = w.device->programme()->items[6].id;
  TEST_ASSERT_TRUE(w.device->moveLater(second));
  TEST_ASSERT_EQUAL_STRING(third.c_str(), w.device->programme()->items[5].id.c_str());
  TEST_ASSERT_EQUAL_STRING(second.c_str(), w.device->programme()->items[6].id.c_str());
  TEST_ASSERT_TRUE(w.lastOn(w.t.event).find("\"op\":\"move\",\"itemId\":\"" + second + "\",\"after\":\"" + third + "\"") != std::string::npos);

  const std::optional<std::string> guest = w.device->addGuest();
  TEST_ASSERT_EQUAL_STRING("tt-guest-3", guest.value_or("").c_str());
  const ProgrammeItem& added = w.device->programme()->items.back();
  TEST_ASSERT_EQUAL_STRING("Guest 1", added.person.value_or("").c_str());
  TEST_ASSERT_EQUAL_STRING("1:00 to 2:00", added.range.c_str());
  TEST_ASSERT_EQUAL(0, added.p.graceSeconds);  // the meeting's Table Topics timing
  TEST_ASSERT_EQUAL_STRING(guest->c_str(), w.device->selectedId().c_str());
  TEST_ASSERT_EQUAL(3, w.device->outbox().size());

  // Reboot: the changes are still applied, and resent on connection until acknowledged.
  const size_t sent = w.broker.on(w.t.event).size();
  w.boot();
  TEST_ASSERT_EQUAL(3, w.device->outbox().size());
  TEST_ASSERT_EQUAL_STRING("Guest 1", w.device->programme()->items.back().person.value_or("").c_str());
  TEST_ASSERT_GREATER_OR_EQUAL(sent + 3, w.broker.on(w.t.event).size());
  w.site.publish(w.t.cmd, command("agenda_ack", "{\"meetingId\":\"capetown\",\"seq\":1}"), false);
  w.site.publish(w.t.cmd, command("agenda_ack", "{\"meetingId\":\"capetown\",\"seq\":9}"), false);
  TEST_ASSERT_EQUAL(2, w.device->outbox().size());

  // A new rev of the same meeting already has the guest: it is not added twice.
  std::string withGuest = fixtureProgramme("capetown", 2);
  w.load("capetown", 2);
  size_t guests = 0;
  for (const ProgrammeItem& item : w.device->programme()->items) guests += item.id == *guest;
  TEST_ASSERT_EQUAL(1, guests);
  (void)withGuest;
}

void test_no_guest_without_table_topics() {
  World w;
  w.pair();
  w.load("pinelands");
  TEST_ASSERT_FALSE(w.device->addGuest().has_value());
}

// 9. The Timer's hint and vibration ---------------------------------------------------------

void test_hint_and_vibration_for_the_timer_only() {
  World w;
  w.pair();
  w.load();
  w.tick();
  w.device->press(Input::Start);
  w.clock.now += 340000;  // 5:40: amber at 6:00
  w.tick();
  TEST_ASSERT_EQUAL_STRING("Amber in 0:20", w.display.rear.hint.c_str());
  TEST_ASSERT_EQUAL_STRING("GREEN", w.display.front.word.c_str());  // the front never shows what comes next
  TEST_ASSERT_EQUAL(1, w.haptics.pulses.size());                     // green was reached at 5:00
  w.clock.now += 20000;
  w.tick();
  TEST_ASSERT_EQUAL(2, w.haptics.pulses.size());
  TEST_ASSERT_EQUAL_STRING("Red in 1:00", w.display.rear.hint.c_str());
  w.device->press(Input::Stop);
  w.tick();
  TEST_ASSERT_EQUAL_STRING("", w.display.rear.hint.c_str());

  const std::optional<NextSignal> next = nextSignal(420000, w.device->programme()->items[0].p);
  TEST_ASSERT_EQUAL_STRING("overtime", toString(next->signal));
  TEST_ASSERT_EQUAL_INT64(30001, next->inMs);
  TEST_ASSERT_FALSE(nextSignal(450001, w.device->programme()->items[0].p).has_value());
}

// 10. Rehearsal mode -------------------------------------------------------------------------

void test_rehearsal_without_a_programme_sends_nothing() {
  World w;
  w.pair();
  TEST_ASSERT_TRUE(w.device->startRehearsal(RehearsalPreset::TwoToThree));
  TEST_ASSERT_EQUAL_STRING("rehearsal", w.device->selectedId().c_str());
  TEST_ASSERT_EQUAL_STRING("2:00 to 3:00", w.device->items()[0].item->range.c_str());
  timeSpeech(w, 150000);
  TEST_ASSERT_EQUAL_STRING("amber", toString(w.device->items()[0].signal));
  TEST_ASSERT_EQUAL(0, w.broker.on(w.t.result).size());
  TEST_ASSERT_TRUE(w.device->queue().empty());
  w.tick();
  TEST_ASSERT_TRUE(w.display.rear.rehearsal);
  // A programme ends the rehearsal; with one, rehearsal is not offered.
  w.load();
  TEST_ASSERT_FALSE(w.device->startRehearsal(RehearsalPreset::OneToTwo));
  TEST_ASSERT_EQUAL(6, w.device->items().size());
}

}  // namespace

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_the_pairing_qr_opens_the_site_with_the_code_and_the_id);
  RUN_TEST(test_wifi_portal_at_first_start_then_the_first_saved_network_in_range);
  RUN_TEST(test_connection_lights_and_welcome_screen);
  RUN_TEST(test_ready_check_tests_the_leds_and_says_what_is_ready);
  RUN_TEST(test_the_programme_by_cable_is_checked_like_over_the_broker);
  RUN_TEST(test_deflate_is_standard_raw_deflate);
  RUN_TEST(test_results_qr_codes_carry_every_timed_speech);
  RUN_TEST(test_many_results_are_split_into_numbered_qr_codes);
  RUN_TEST(test_skip_move_and_guest_are_sent_until_agenda_ack);
  RUN_TEST(test_no_guest_without_table_topics);
  RUN_TEST(test_hint_and_vibration_for_the_timer_only);
  RUN_TEST(test_rehearsal_without_a_programme_sends_nothing);
  return UNITY_END();
}
