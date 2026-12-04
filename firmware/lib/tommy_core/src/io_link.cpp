#include "io_link.h"

#include "tommy_link.h"

namespace tommy {

namespace {
uint8_t codeOf(Signal s) {
  switch (s) {
    case Signal::None: return 0;
    case Signal::Green: return 1;
    case Signal::Amber: return 2;
    case Signal::Red: return 3;
    case Signal::Overtime: return 4;
    case Signal::Disqualified: return 5;
  }
  return 0;
}
}  // namespace

void IoLink::queue(char kind, int32_t a0, int32_t a1, int32_t a2, int32_t a3) {
  if (actions_.size() >= 4) actions_.pop_front();  // a stuck I/O board never grows the queue
  actions_.push_back(Action{kind, {a0, a1, a2, a3}});
}

void IoLink::pulse(uint16_t ms) {
  if (!soundOn_ || silent_) return;
  queue('B', 1, 2400, ms, 0);  // one short beep (Tommy_IO.ino beeps(count, hz, onMs, offMs))
}

uint8_t IoLink::signalCode(int64_t now) const {
  if (test_) return codeOf(*test_);
  const Displayed shown = displayAt(signal_, details_, clock_, now);
  if (shown.signal != Signal::None || clock_.running) return codeOf(shown.signal);
  switch (light_) {
    case ConnectionLight::Waiting: return LINK_SIG_WAITING;
    case ConnectionLight::Received: return LINK_SIG_RECEIVED;
    case ConnectionLight::Off: break;
  }
  return 0;
}

bool IoLink::nowFresh(int64_t now) const { return nowOkAt_ && now - *nowOkAt_ < int64_t{LINK_TIMEOUT_MS}; }

const char* IoLink::via(int64_t now) const {
  if (nowFresh(now)) return "ESP-NOW";
  if (up(now)) return "broker";
  return "wires only";
}

void IoLink::tick(int64_t now) {
  if (!pendingId_ && !actions_.empty()) {
    pendingId_ = nextId_++;
    if (nextId_ == 0) nextId_ = 1;
  }
  const uint8_t code = signalCode(now);
  LinkDown d;
  d.sig = code;
  d.bright = brightness_;
  if (pendingId_ && !actions_.empty()) {
    const Action& a = actions_.front();
    d.actId = pendingId_;
    d.kind = a.kind;
    for (int i = 0; i < 4; ++i) d.a[i] = a.a[i];
  }
  char out[160];
  const size_t n = linkEncodeDown(d, out, sizeof out);
  if (n) {
    out[n - 1] = 0;  // no newline inside a packet or a broker message
    const std::string line(out);
    // ESP-NOW: at once on a change, otherwise every 100 ms.
    if (line != lastLine_ || !lastNowAt_ || now - *lastNowAt_ >= int64_t{LINK_PERIOD_MS}) {
      char pkt[250];
      const size_t k = linkNowWrap(id_.c_str(), out, pkt, sizeof pkt);
      if (k) transport_.sendNow(std::string(pkt, k));
      lastNowAt_ = now;
    }
    lastLine_ = line;
    // The broker only while ESP-NOW is silent: on a change, else every 2 s (10 s while nobody answers).
    if (!nowFresh(now)) {
      const int64_t every = up(now) ? 2000 : 10000;
      if (line != lastMqtt_ || !lastMqttAt_ || now - *lastMqttAt_ > every) {
        transport_.sendMqtt(line);
        lastMqtt_ = line;
        lastMqttAt_ = now;
      }
    }
  }
  // The wires: colour (overtime blinks on the wires themselves) and a heartbeat every 250 ms.
  if (!beatAt_ || now - *beatAt_ >= int64_t{LINK_WIRE_BEAT_MS}) {
    beat_ = !beat_;
    beatAt_ = now;
  }
  transport_.setWires(linkWireCode(code, static_cast<uint32_t>(now)), beat_);
}

bool IoLink::onUp(const std::string& line, bool viaNow, int64_t now) {
  LinkUp u;
  if (!linkDecodeUp(line.c_str(), u)) return false;
  if (viaNow) nowOkAt_ = now;
  const bool wasUp = up(now);
  upAt_ = now;
  readings_.tempX10 = u.tempX10;
  readings_.level = u.level;
  readings_.fan = u.fan != 0;
  readings_.sdOk = (u.flags & 1) != 0;
  if (pendingId_ && u.ackId == pendingId_) {
    pendingId_ = 0;
    if (!actions_.empty()) actions_.pop_front();
  }
  // Remote keys: once per new keyId. The first id after a (re)connection is only remembered, so a reboot of
  // either board never replays an old press (as serviceRemoteKey in the friend's io_link.h).
  if (!wasUp || !keySeen_) keySeen_ = u.keyId;
  else if (u.keyId != *keySeen_) {
    keySeen_ = u.keyId;
    if (u.key) key_ = u.key;
  }
  return true;
}

std::optional<char> IoLink::takeKey() {
  std::optional<char> k = key_;
  key_.reset();
  return k;
}

}  // namespace tommy
