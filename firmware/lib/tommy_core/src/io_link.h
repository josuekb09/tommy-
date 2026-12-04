#pragma once

// The speaker side of the screen board: the I/O board's 8x8 light panel and room lamps (relays), reached with
// the friend's line format (tommy_link.h): ESP-NOW first, the MQTT broker (tommy/<id>/io/down) while ESP-NOW
// is silent, and the colour on three wires as the last resort. Pure logic: the radios and the expander pins are
// behind Transport, so this is tested on the host (test/test_link).
//
// - SignalOutput: derives the signal from its own clock (displayAt), so the light never freezes on a wrong colour.
//   No name ever crosses the link (contest rule): the line carries a colour, a brightness and a sound, nothing else.
// - StatusLights: the connection light (sig 6 blue breathing, 7 white) and the LED test of "Ready for tonight".
// - Haptics: there is no vibrator, so the Timer's reminder is one short buzzer beep, and only when sound is on.
// - cue(): nothing. The panel flashes three times on every change by itself (Tommy_IO.ino servicePanel).

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "ports.h"

namespace tommy {

class IoLink : public SignalOutput, public StatusLights, public Haptics {
 public:
  /** What the board does with a line: the radios and the expander outputs EXIO8-10. */
  class Transport {
   public:
    virtual ~Transport() = default;
    /** One ESP-NOW packet ("TMY1|<id>|<line>"): to the learnt I/O board, or broadcast. */
    virtual void sendNow(const std::string& packet) = 0;
    /** The same line on tommy/<id>/io/down. */
    virtual void sendMqtt(const std::string& line) = 0;
    /** EXIO8/9 = colour bits, EXIO10 = heartbeat. Called every tick: write the pins only when they change. */
    virtual void setWires(uint8_t code, bool beat) = 0;
  };

  struct Readings {
    int16_t tempX10 = -999;  // case temperature x10, -999 unknown
    uint8_t level = 0;       // ThermLevel: 0 ok, 1 warm, 2 hot, 3 critical, 4 sensor fail
    bool fan = false;
    bool sdOk = false;
  };

  static constexpr uint8_t kDefaultBrightness = 40;  // 0..80, the I/O board applies its thermal cap on top
  static constexpr int64_t kUpFreshMs = 6000;

  IoLink(std::string deviceId, Transport& transport) : id_(std::move(deviceId)), transport_(transport) {}

  // SignalOutput
  void setSignal(Signal signal, const SignalDetails& details) override {
    signal_ = signal;
    details_ = details;
    details_.person.reset();  // never kept: nothing personal crosses the link
  }
  void setClock(const ClockState& clock) override { clock_ = clock; }
  void setSilent(bool silent) override { silent_ = silent; }
  void cue(Signal) override {}

  // StatusLights
  void setConnectionLight(ConnectionLight light) override { light_ = light; }
  void showTest(std::optional<Signal> colour) override { test_ = colour; }

  // Haptics
  void pulse(uint16_t ms) override;

  /** The Timer's sound setting (Settings on the screen). Off: the I/O board makes no sound for us. */
  void setSoundOn(bool on) { soundOn_ = on; }
  bool soundOn() const { return soundOn_; }
  void setBrightness(uint8_t bright) { brightness_ = bright > 80 ? 80 : bright; }
  /** Plays the I/O board's self test (beep, chime, panel and lamps), e.g. from "Ready for tonight". */
  void selfTest() { queue('T', 0, 0, 0, 0); }

  /** From the main loop, at least every 50 ms. */
  void tick(int64_t now);
  /** A line from the I/O board ("$R,..."), by ESP-NOW (viaNow) or MQTT. Returns false if it is not valid. */
  bool onUp(const std::string& line, bool viaNow, int64_t now);
  /** A remote-control key pressed on the I/O board ('S' start/pause, 'N' next, 'R' reset, 'X' stop), once. */
  std::optional<char> takeKey();

  /** The link code (0..7) the I/O board is told to show now. */
  uint8_t signalCode(int64_t now) const;
  bool up(int64_t now) const { return upAt_ && now - *upAt_ < kUpFreshMs; }
  bool nowFresh(int64_t now) const;
  /** "ESP-NOW", "broker", "wires only" (we drive them; the I/O board cannot answer on them). */
  const char* via(int64_t now) const;
  const Readings& readings() const { return readings_; }
  /** The line last built, for tests and the serial "io" command. */
  const std::string& lastLine() const { return lastLine_; }

 private:
  struct Action {
    char kind;
    int32_t a[4];
  };
  void queue(char kind, int32_t a0, int32_t a1, int32_t a2, int32_t a3);

  std::string id_;
  Transport& transport_;
  Signal signal_ = Signal::None;
  SignalDetails details_;
  ClockState clock_;
  bool silent_ = false;
  bool soundOn_ = true;
  uint8_t brightness_ = kDefaultBrightness;
  ConnectionLight light_ = ConnectionLight::Off;
  std::optional<Signal> test_;

  std::deque<Action> actions_;     // sounds, sent one at a time
  uint16_t pendingId_ = 0;         // the action in every line until the I/O board acks it
  uint16_t nextId_ = 1;

  std::string lastLine_, lastMqtt_;
  std::optional<int64_t> lastNowAt_, lastMqttAt_, nowOkAt_, upAt_, beatAt_;
  bool beat_ = false;
  Readings readings_;
  std::optional<uint16_t> keySeen_;
  std::optional<char> key_;
};

}  // namespace tommy
