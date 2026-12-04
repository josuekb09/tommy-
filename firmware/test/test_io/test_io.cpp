// The friend's PC tests (firmware-ami/test/thermal_test.cpp), as PlatformIO native tests:
// overheating protection (tommy_thermal.h) and the board-to-board line format (tommy_link.h).
// The email limiter (tommy_alerts.h) is not ported: Tommy sends no e-mail.
#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "tommy_link.h"
#include "tommy_thermal.h"

using namespace tommy;
static int fails = 0, checks = 0;
#define CHECK(cond, ...)                                     \
  do {                                                       \
    ++checks;                                                \
    if (!(cond)) {                                           \
      char msg_[200];                                        \
      snprintf(msg_, sizeof msg_, __VA_ARGS__);              \
      ++fails;                                               \
      TEST_FAIL_MESSAGE(msg_);                               \
    }                                                        \
  } while (0)

// Feeds a constant temperature every 2.5 s for `ms`; returns the time reached.
static uint32_t hold(Thermal& t, float c, uint32_t from, uint32_t ms, bool valid = true) {
  uint32_t now = from;
  for (uint32_t k = 0; k < ms / 2500; k++, now += 2500) t.update(valid, c, now);   // counts steps: safe across the 2^32 wrap
  return now;
}

static void thermalTests() {
  { // cool room: nothing happens, fan off
    Thermal t; uint32_t now = hold(t, 25, 0, 60000);
    CHECK(t.level() == TH_OK && !t.fanOn() && t.brightnessPct() == 100, "cool room level %d", t.level());
    (void)now;
  }
  { // one noisy spike must not switch the fan on (EMA + confirm delay)
    Thermal t; uint32_t now = hold(t, 25, 0, 20000);
    t.update(true, 60, now); now += 2500;
    now = hold(t, 25, now, 5000);
    CHECK(t.level() == TH_OK, "spike changed level to %d", t.level());
  }
  { // warm: fan on only after the confirm delay; hysteresis keeps it on between 32 and 35
    Thermal t; uint32_t now = hold(t, 25, 0, 10000);
    now = hold(t, 37, now, 5000);
    CHECK(t.level() == TH_OK, "fan on before the 10 s confirm (level %d)", t.level());
    now = hold(t, 37, now, 30000);
    CHECK(t.level() == TH_WARM && t.fanOn(), "not warm at 37 C (level %d)", t.level());
    now = hold(t, 33.5f, now, 60000);
    CHECK(t.level() == TH_WARM, "fan stopped at 33.5 C, inside the hysteresis band");
    now = hold(t, 30, now, 60000);
    CHECK(t.level() == TH_OK && !t.fanOn(), "fan still on at 30 C");
  }
  { // hot: half brightness; critical: panel off; cooling back down steps through the levels
    Thermal t; uint32_t now = hold(t, 25, 0, 10000);
    now = hold(t, 47, now, 60000);
    CHECK(t.level() == TH_HOT && t.brightnessPct() == 50 && t.fanOn(), "not HOT at 47 C (level %d)", t.level());
    now = hold(t, 58, now, 60000);
    CHECK(t.level() == TH_CRIT && t.brightnessPct() == 0, "not CRITICAL at 58 C (level %d)", t.level());
    now = hold(t, 52, now, 60000);
    CHECK(t.level() == TH_CRIT, "left CRITICAL at 52 C (clears at 50)");
    now = hold(t, 44, now, 90000);
    CHECK(t.level() == TH_HOT, "should be HOT at 44 C after critical (level %d)", t.level());
    now = hold(t, 38, now, 90000);
    CHECK(t.level() == TH_WARM, "should be WARM at 38 C (level %d)", t.level());
  }
  { // critical is confirmed faster than other levels (half the confirm time)
    Thermal t; uint32_t now = hold(t, 47, 0, 60000);
    CHECK(t.level() == TH_HOT, "setup HOT");
    // jump straight to 70 C: EMA passes 55 within ~2 readings, then 5 s confirm
    uint32_t start = now; now = hold(t, 70, now, 15000);
    CHECK(t.level() == TH_CRIT, "CRITICAL not reached within 15 s of 70 C (took >%u ms)", now - start);
  }
  { // sensor never answers: fan on (fail-safe) after the 30 s timeout
    Thermal t; uint32_t now = hold(t, 0, 0, 20000, false);
    CHECK(t.level() == TH_OK && !t.haveReading(), "fail-safe too early");
    now = hold(t, 0, now, 15000, false);
    CHECK(t.level() == TH_SENSOR_FAIL && t.fanOn() && t.brightnessPct() == 50, "no fail-safe after 35 s without readings (level %d, %u %%)", t.level(), t.brightnessPct());
    now = hold(t, 26, now, 5000);
    CHECK(t.level() == TH_OK, "did not recover from sensor fail (level %d)", t.level());
  }
  { // sensor dies while hot: fail-safe, fan stays on
    Thermal t; uint32_t now = hold(t, 47, 0, 60000);
    now = hold(t, 0, now, 31000, false);
    CHECK(t.level() == TH_SENSOR_FAIL && t.fanOn(), "sensor loss while hot (level %d)", t.level());
  }
  { // out-of-range garbage is ignored like a failed read
    Thermal t; uint32_t now = hold(t, 25, 0, 10000);
    now = hold(t, 500, now, 20000);
    CHECK(t.level() == TH_OK && t.smoothedC() < 26, "accepted a 500 C reading");
  }
  { // millis() wrap-around near 49.7 days
    Thermal t; uint32_t now = hold(t, 25, 0xFFFF0000u, 30000);
    CHECK(t.level() == TH_OK, "wrap: level %d", t.level());
    now = hold(t, 47, now, 60000);
    CHECK(t.level() == TH_HOT, "wrap: not HOT (level %d)", t.level());
  }
}

static void codexFindingTests() {
  { // Codex #1: a hot FIRST reading must start the fan at once (no confirm delay for the fan)
    Thermal t; t.update(true, 60, 1000);
    CHECK(t.fanOn(), "fan off after a 60 C first reading");
  }
  { // fan starts as soon as the smoothed value crosses 35 C, before the level is confirmed
    Thermal t; uint32_t now = hold(t, 30, 0, 20000);
    int k = 0;
    while (!t.fanOn() && k < 20) { t.update(true, 40, now); now += 2500; k++; }
    CHECK(t.fanOn() && t.level() == TH_OK, "fan should run before WARM is confirmed (k=%d level %d)", k, t.level());
  }
  { // Codex #2: sensor dies after CRITICAL: the panel stays off
    Thermal t; uint32_t now = hold(t, 60, 0, 60000);
    CHECK(t.level() == TH_CRIT, "setup crit");
    now = hold(t, 0, now, 31000, false);
    CHECK(t.level() == TH_SENSOR_FAIL && t.brightnessPct() == 0 && t.fanOn(), "sensor loss after crit: %u %%", t.brightnessPct());
  }
  { // sensor dies after HOT: half brightness kept
    Thermal t; uint32_t now = hold(t, 47, 0, 60000);
    now = hold(t, 0, now, 31000, false);
    CHECK(t.brightnessPct() == 50, "sensor loss after hot: %u %%", t.brightnessPct());
  }
  { // review 2 #1: back from a sensor failure that began in CRITICAL, 54 C must stay CRITICAL
    Thermal t; uint32_t now = hold(t, 60, 0, 60000);
    now = hold(t, 0, now, 31000, false);
    t.update(true, 40, now);    // EMA 60 -> 54
    CHECK(t.level() == TH_CRIT && t.brightnessPct() == 0, "recovered to level %d at %.1f C", t.level(), t.smoothedC());
  }
}


static void linkTests() {
  LinkDown d; d.sig = 3; d.bright = 40; d.actId = 517; d.kind = 'R';
  d.a[0] = 1; d.a[1] = -2; d.a[2] = 300; d.a[3] = 4;
  strcpy(d.name, "/rec/0007_Kim,A*$x.wav");
  char line[160];
  size_t n = linkEncodeDown(d, line, sizeof line);
  CHECK(n > 0 && line[n - 1] == '\n', "encode down");
  line[n - 1] = 0;
  LinkDown e;
  CHECK(linkDecodeDown(line, e), "decode down: %s", line);
  CHECK(e.sig == 3 && e.bright == 40 && e.actId == 517 && e.kind == 'R' && e.a[1] == -2 && e.a[2] == 300,
        "down fields");
  CHECK(!strcmp(e.name, "/rec/0007_Kim_A__x.wav"), "name sanitised: %s", e.name);

  line[5] ^= 1;   // one flipped bit must fail the checksum
  CHECK(!linkDecodeDown(line, e), "corrupted line accepted");

  LinkUp u; u.ackId = 517; u.tempX10 = -999; u.humX10 = 455; u.fan = 1; u.level = 4; u.flags = 5; u.recSec = 312;
  n = linkEncodeUp(u, line, sizeof line); line[n - 1] = 0;
  LinkUp v;
  CHECK(linkDecodeUp(line, v) && v.ackId == 517 && v.tempX10 == -999 && v.level == 4 && v.flags == 5 && v.recSec == 312,
        "up round trip: %s", line);
  CHECK(!linkDecodeDown(line, e), "an R line was accepted as an S line");
  CHECK(v.keyId == 0 && v.key == 0, "no key expected: %u %c", v.keyId, v.key);
  u.keyId = 42; u.key = 'N';
  n = linkEncodeUp(u, line, sizeof line); line[n - 1] = 0;
  CHECK(linkDecodeUp(line, v) && v.keyId == 42 && v.key == 'N' && v.recSec == 312, "key round trip: %s", line);
  {
    char old[96];   // a v0.2 I/O board (8 fields) is still understood, without a key
    linkWrap(old, sizeof old, "R,9,250,500,1,0,5,7");
    char* nl = strchr(old, '\n'); if (nl) *nl = 0;
    CHECK(linkDecodeUp(old, v) && v.ackId == 9 && v.recSec == 7 && v.keyId == 0 && v.key == 0, "v0.2 line: %s", old);
  }

  // the line reader resyncs on '$' and rejects overlong junk
  LineReader r; const char* s = "garbage$R,1,250,500,0,0,1,0*";
  char ok[96]; LinkUp w; w.ackId = 1; w.tempX10 = 250; w.humX10 = 500; w.fan = 0; w.level = 0; w.flags = 1; w.recSec = 0;
  size_t m = linkEncodeUp(w, ok, sizeof ok);
  bool got = false;
  for (const char* p = "noise noise "; *p; p++) got |= r.feed(*p);
  for (size_t i = 0; i < m; i++) if (r.feed(ok[i])) got = true;
  CHECK(got && linkDecodeUp(r.buf, v) && v.tempX10 == 250, "reader after noise");
  for (int i = 0; i < 400; i++) r.feed('x');
  CHECK(!r.feed('\n'), "overlong line accepted");
  // ESP-NOW packets and the wired backup
  {
    char pkt[260], line[160];
    size_t n = linkNowWrap("tommy-01", "$S,1,40,0,-,0,0,0,0,-*4A\n", pkt, sizeof pkt);
    CHECK(n && !strcmp(pkt, "TMY1|tommy-01|$S,1,40,0,-,0,0,0,0,-*4A"), "now wrap: %s", pkt);
    CHECK(linkNowUnwrap((const uint8_t*)pkt, n, "tommy-01", line, sizeof line) && !strcmp(line, "$S,1,40,0,-,0,0,0,0,-*4A"), "now unwrap");
    CHECK(!linkNowUnwrap((const uint8_t*)pkt, n, "tommy-02", line, sizeof line), "packet for another Tommy accepted");
    CHECK(!linkNowUnwrap((const uint8_t*)pkt, n, "tommy-0", line, sizeof line), "id prefix accepted");
    CHECK(!linkNowUnwrap((const uint8_t*)"TMY1|tommy-01|", 14, "tommy-01", line, sizeof line), "empty packet accepted");
    char big[300]; memset(big, 'a', 299); big[299] = 0;
    CHECK(linkNowWrap("tommy-01", big, pkt, sizeof pkt) == 0, "over-long packet wrapped");
    char sl[260], said[200]; uint16_t sid = 0;
    size_t sn = linkEncodeSay(7, "Ada: 5:42, within time. $*", sl, sizeof sl);
    char* nl = strchr(sl, '\n'); if (nl) *nl = 0;
    CHECK(sn && linkDecodeSay(sl, sid, said, sizeof said) && sid == 7 && !strcmp(said, "Ada: 5:42, within time.   "), "say: %s", said);
    CHECK(linkNowWrap("tommy-01", sl, pkt, sizeof pkt) > 0, "say line does not fit an ESP-NOW packet");
    char longTxt[400]; memset(longTxt, 'a', 399); longTxt[399] = 0;
    linkEncodeSay(8, longTxt, sl, sizeof sl); nl = strchr(sl, '\n'); if (nl) *nl = 0;
    CHECK(linkDecodeSay(sl, sid, said, sizeof said) && strlen(said) == LINK_SAY_MAX, "say not cut at %u: %u", (unsigned)LINK_SAY_MAX, (unsigned)strlen(said));
    CHECK(linkNowWrap("tommy-01", sl, pkt, sizeof pkt) > 0, "longest say does not fit an ESP-NOW packet");
    CHECK(!linkDecodeSay("$S,1,40,0,-,0,0,0,0,-*4A", sid, said, sizeof said), "S line read as a say");
    CHECK(linkWireCode(0, 0) == 0 && linkWireCode(1, 0) == 1 && linkWireCode(2, 0) == 2 && linkWireCode(3, 0) == 3, "wire colours");
    CHECK(linkWireCode(4, 0) == 3 && linkWireCode(4, 400) == 0 && linkWireCode(5, 800) == 3, "overtime does not blink on the wires");
  }
  (void)s;
}


// Tommy: the connection light (sig 6 and 7) crosses the link, but never reaches the lamps or the wires.
static void connectionLightTests() {
  for (uint8_t s : {LINK_SIG_WAITING, LINK_SIG_RECEIVED}) {
    LinkDown d; d.sig = s; d.bright = 40;
    char line[160];
    size_t n = linkEncodeDown(d, line, sizeof line);
    line[n - 1] = 0;
    LinkDown e;
    CHECK(linkDecodeDown(line, e) && e.sig == s, "sig %u refused", s);
    CHECK(linkWireCode(s, 0) == 0 && linkWireCode(s, 400) == 0, "sig %u reached the wires", s);
  }
  LinkDown d; d.sig = 8;
  char line[160];
  size_t n = linkEncodeDown(d, line, sizeof line);
  line[n - 1] = 0;
  LinkDown e;
  CHECK(!linkDecodeDown(line, e), "sig 8 accepted");
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(thermalTests);
  RUN_TEST(codexFindingTests);
  RUN_TEST(linkTests);
  RUN_TEST(connectionLightTests);
  printf("%d thermal/link checks, %d failures\n", checks, fails);
  return UNITY_END();
}
