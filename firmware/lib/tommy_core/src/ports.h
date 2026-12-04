#pragma once

// The boundaries between the portable core and the board. Phase 3b implements
// them on the real hardware (LVGL screens, LED ring, I2S, Wi-Fi + MQTT TLS,
// LittleFS); fakes.h implements them in memory for the native tests.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "timing.h"

namespace tommy {

/** Time source. now() never goes backwards (wrap the hardware source in MonotonicClock). */
class Clock {
 public:
  virtual ~Clock() = default;
  virtual int64_t nowMs() = 0;
  /** True once SNTP has set the time: results then say clock "epoch", otherwise "device". */
  virtual bool epochSynced() const = 0;
};

/** Flash: one value per key (LittleFS files on the board: /meeting.json, /state.json, ...). */
class Storage {
 public:
  virtual ~Storage() = default;
  virtual std::optional<std::string> read(const std::string& key) = 0;
  virtual bool write(const std::string& key, const std::string& value) = 0;
  virtual bool remove(const std::string& key) = 0;
};

/** MQTT 3.1.1 over TLS (port 8883), QoS 0. An empty retained payload clears a retained message. */
class Network {
 public:
  using MessageHandler = std::function<void(const std::string& topic, const std::string& payload)>;
  using ConnectionHandler = std::function<void(bool connected)>;
  virtual ~Network() = default;
  /** Last will, set before connecting: "offline", retained, on tommy/<id>/status. */
  virtual void setWill(const std::string& topic, const std::string& payload, bool retained) = 0;
  virtual bool connected() const = 0;
  virtual bool publish(const std::string& topic, const std::string& payload, bool retained) = 0;
  virtual bool subscribe(const std::string& topic) = 0;
  virtual void onMessage(MessageHandler handler) = 0;
  virtual void onConnection(ConnectionHandler handler) = 0;
  /** Called from the main loop: reconnects with backoff and delivers messages. */
  virtual void loop() = 0;
};

/** Who and what is being timed (SIGNAL_OUTPUT.md). `person` is never set in contest mode. */
struct SignalDetails {
  std::optional<std::string> person;
  std::string activity;
  std::string range;
  bool contest = false;
  /** Lets an output keep computing the signal from its own clock if updates stop. */
  std::optional<Profile> profile;
  bool operator==(const SignalDetails& o) const {
    const bool sameProfile = profile.has_value() == o.profile.has_value() &&
                             (!profile || (profile->green == o.profile->green && profile->amber == o.profile->amber &&
                                           profile->red == o.profile->red && profile->graceSeconds == o.profile->graceSeconds &&
                                           profile->disqualifyEnabled == o.profile->disqualifyEnabled &&
                                           profile->graceUnderSeconds == o.profile->graceUnderSeconds &&
                                           profile->redOnly == o.profile->redOnly && profile->redAtExceed == o.profile->redAtExceed &&
                                           profile->overtimeNever == o.profile->overtimeNever));
    return person == o.person && activity == o.activity && range == o.range && contest == o.contest && sameProfile;
  }
  bool operator!=(const SignalDetails& o) const { return !(*this == o); }
};

/** Elapsed time at `at`, and whether it keeps counting from there. */
struct ClockState {
  int64_t elapsedMs = 0;
  int64_t at = 0;
  bool running = false;
  bool visible = true;
};

/**
 * Anything that shows the signal to the speaker: on the board, the LED ring
 * (colour) and the front screen (word and icon: never colour alone). Told only
 * about changes; derives the clock locally in between (displayAt).
 */
class SignalOutput {
 public:
  virtual ~SignalOutput() = default;
  virtual void setSignal(Signal signal, const SignalDetails& details) = 0;
  virtual void setClock(const ClockState& clock) = 0;
  virtual void setSilent(bool silent) = 0;
  /** A cue (tone, LED flash): only while running, and only when the signal moves up (TIMING_SPEC §5). */
  virtual void cue(Signal signal) = 0;
};

/** What a display shows at `now`, derived from the last state it received (port of displayAt). */
struct Displayed {
  Signal signal;
  int64_t elapsedMs;
};
inline Displayed displayAt(Signal signal, const SignalDetails& details, const ClockState& clock, int64_t now) {
  const int64_t elapsed = clock.running ? clock.elapsedMs + (now > clock.at ? now - clock.at : 0) : clock.elapsedMs;
  return Displayed{clock.running && details.profile ? signalAt(elapsed, *details.profile) : signal, elapsed};
}

/** The connection light on the LED ring, before the meeting only: never during a speech (PHASE 4, point 4). */
enum class ConnectionLight { Off, Waiting /* blue breathing */, Received /* one white turn */ };

/** The LED ring outside speeches: connection light, and the LED test of "Ready for tonight". */
class StatusLights {
 public:
  virtual ~StatusLights() = default;
  virtual void setConnectionLight(ConnectionLight light) = 0;
  /** Shows one signal colour for the LED test; nullopt ends the test. */
  virtual void showTest(std::optional<Signal> colour) = 0;
};

/** A gentle vibration for the Timer at each signal change (only if board_config.h has a vibrator). */
class Haptics {
 public:
  virtual ~Haptics() = default;
  virtual void pulse(uint16_t ms) = 0;
};

class Battery {
 public:
  virtual ~Battery() = default;
  /** 0..100, or nullopt on mains power / unknown. */
  virtual std::optional<int> percent() = 0;
};

/** The Wi-Fi chip: scan, join, and the "Tommy-Setup" access point of the setup portal. */
class WifiRadio {
 public:
  struct Seen {
    std::string ssid;
    int rssi;
  };
  virtual ~WifiRadio() = default;
  virtual std::vector<Seen> scan() = 0;
  virtual bool join(const std::string& ssid, const std::string& password) = 0;
  virtual bool connected() const = 0;
  virtual int rssi() const = 0;
  virtual void startAccessPoint(const std::string& name) = 0;
  virtual void stopAccessPoint() = 0;
};

/** The rear touchscreen: everything the Timer sees and touches. */
struct RearView {
  std::string title;      // programme title, or "No programme"
  std::string status;     // "Connected", "Offline", ...
  std::string pairCode;   // shown while pairing, else empty
  std::string person;     // the Timer sees names, even in contest mode
  std::string label;      // "Speech"
  std::string range;      // "5:00 to 7:00"
  std::string elapsed;    // "6:10"
  Signal signal = Signal::None;
  Status timerStatus = Status::Idle;
  size_t queued = 0;      // results waiting for result_ack
  bool pendingProgramme = false;
  std::string welcome;    // "Good evening · Pinelands · 3 speakers · Ready" (programme loaded, nothing timed yet)
  std::string hint;       // "Amber in 0:20": Timer's screen only, never the front
  std::string pairLink;   // shown as a QR code next to the 6-digit code
  std::vector<std::string> readyCheck;  // "Ready for tonight" lines while the check runs
  bool rehearsal = false;
};

/** The front screen: what the speaker sees. Never a name in contest mode. */
struct FrontView {
  Signal signal = Signal::None;
  std::string word;    // "GREEN", "AMBER", ... (never colour alone)
  std::string person;  // empty in contest mode
  std::string elapsed;
};

class Display {
 public:
  virtual ~Display() = default;
  virtual void showRear(const RearView& view) = 0;
  virtual void showFront(const FrontView& view) = 0;
};

/** Sends each kind of change to the output, and only when it changed (port of createSignalPublisher). */
class SignalPublisher {
 public:
  explicit SignalPublisher(SignalOutput& output) : output_(output) {}
  struct Snapshot {
    Signal signal = Signal::None;
    SignalDetails details;
    ClockState clock;
    std::string clockKey;  // changes whenever the action log or the selected item changes
    bool silent = false;
  };
  void update(const Snapshot& next) {
    const bool first = !last_.has_value();
    if (first || last_->signal != next.signal || last_->details != next.details) output_.setSignal(next.signal, next.details);
    if (first || last_->clockKey != next.clockKey || last_->clock.running != next.clock.running ||
        last_->clock.visible != next.clock.visible)
      output_.setClock(next.clock);
    if (first || last_->silent != next.silent) output_.setSilent(next.silent);
    last_ = next;
  }

 private:
  SignalOutput& output_;
  std::optional<Snapshot> last_;
};

/** Word shown with each signal, so it never relies on colour alone (same words as src/ui/signals.tsx). */
inline const char* signalWord(Signal signal) {
  switch (signal) {
    case Signal::None: return "READY";
    case Signal::Green: return "GREEN";
    case Signal::Amber: return "AMBER";
    case Signal::Red: return "RED";
    case Signal::Overtime: return "OVERTIME";
    case Signal::Disqualified: return "DISQUALIFIED";
  }
  return "READY";
}

/** m:ss, floored to the second, minutes not capped ("6:10", "61:05"), as formatClock on the site. */
inline std::string formatElapsed(int64_t ms) {
  if (ms < 0) ms = 0;
  const int64_t total = ms / 1000;
  const int64_t s = total % 60;
  return std::to_string(total / 60) + ":" + (s < 10 ? "0" : "") + std::to_string(s);
}

/** "5:00 to 7:00", or "up to 2:00" for a red-only profile, as rangeLabel on the site. */
inline std::string rangeLabel(const Profile& p) {
  return p.redOnly ? "up to " + formatElapsed(int64_t{p.red} * 1000)
                   : formatElapsed(int64_t{p.green} * 1000) + " to " + formatElapsed(int64_t{p.red} * 1000);
}

}  // namespace tommy
