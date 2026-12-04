#pragma once

// The device side of docs/DEVICE_PROTOCOL.md: pairing (code and QR link), the
// programme (never swapped during a speech, also by cable), timing each item
// from its action log in flash, the result queue kept until result_ack, agenda
// changes kept until agenda_ack, the results QR codes, the connection light,
// "Ready for tonight" and rehearsal mode. A C++ port of src/device/simulator.ts
// (FakeDevice); hardware only through ports.h.

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ports.h"
#include "protocol.h"
#include "timing.h"

namespace tommy {

/** A result sent but not yet acknowledged. `json` is exactly what was published. */
struct QueuedResult {
  std::string meetingId;
  std::string itemId;
  int64_t seq = 0;
  std::string json;
};

/** The device's buttons on the rear screen. Start resumes a paused speech. */
enum class Input { Start, Stop, Offset, Undo };

/** Rehearsal mode (no programme): free timing with a preset range. */
enum class RehearsalPreset { OneToTwo, TwoToThree, FiveToSeven };

struct ItemView {
  const ProgrammeItem* item;
  Status status;
  int64_t elapsedMs;
  Signal signal;
  bool skipped;
};

class DeviceCore {
 public:
  struct Deps {
    Network& network;
    Storage& storage;
    Clock& clock;
    std::function<uint32_t()> random;
    std::string id;
    std::string name = "Tommy";
    std::string firmware = "0.1.0";
    SignalOutput* output = nullptr;
    Display* display = nullptr;
    /** The site the QR codes open. */
    std::string site = "https://tommy-21n.pages.dev";
    StatusLights* lights = nullptr;
    Haptics* haptics = nullptr;  // only when board_config.h has a vibrator
    Battery* battery = nullptr;
  };

  static constexpr int64_t kOffsetMs = 10000;
  static constexpr int64_t kReceivedLightMs = 3000;
  static constexpr int64_t kLedTestStepMs = 1000;
  static constexpr uint16_t kPulseMs = 80;
  static constexpr const char* kRehearsalId = "rehearsal";
  // Flash keys (LittleFS paths on the board).
  static constexpr const char* kMeetingKey = "/meeting.json";
  static constexpr const char* kPendingKey = "/pending.json";
  static constexpr const char* kStateKey = "/state.json";

  explicit DeviceCore(Deps deps);

  /** Loads flash, sets the last will, and shows a pairing code if no browser is paired. */
  void begin();
  /** From the main loop, at least 10 times a second: signal output, cues, lights, screens. */
  void tick();

  /** One button. Returns false when the action is not valid now (nothing is recorded). */
  bool press(Input input);
  void select(const std::string& itemId);
  /** Shows a new 6-digit code and announces it, retained, on tommy/pair/<code>. */
  std::string newPairCode();
  /** The pairing QR code: opens the site, which pairs by itself. */
  std::optional<std::string> pairLink() const;

  /** A line received on the USB serial port (plan B by cable). Returns the lines to write back. */
  std::vector<std::string> onSerialLine(const std::string& line);

  // Changes made on Tommy during the meeting, sent to the site until agenda_ack.
  bool skip(const std::string& itemId);
  bool moveLater(const std::string& itemId);
  /** "+ Guest" for Table Topics: returns the new item's id. */
  std::optional<std::string> addGuest();

  /** The results QR codes (numbered parts) for every speech timed in this meeting. */
  std::vector<std::string> resultsLinks() const;

  /** "Ready for tonight": LED test green → amber → red and the state in words. Not during a speech. */
  bool startReadyCheck();
  std::vector<std::string> readyCheckLines() const;
  /** Rehearsal: only without a programme. Nothing is sent to the site. */
  bool startRehearsal(RehearsalPreset preset);

  ConnectionLight connectionLight() const;
  /** "Good evening · Pinelands · 3 speakers · Ready" once a programme is loaded. */
  std::string welcome() const;

  const std::vector<std::string>& tokens() const { return tokens_; }
  const std::optional<Programme>& programme() const { return programme_; }
  const std::optional<Programme>& pending() const { return pending_; }
  const std::vector<QueuedResult>& queue() const { return queue_; }
  const std::vector<AgendaOp>& outbox() const { return outbox_; }
  const std::optional<std::string>& code() const { return code_; }
  const std::string& selectedId() const { return selected_; }
  const std::vector<Action>& log(const std::string& itemId) const;
  std::vector<ItemView> items() const;
  /** The item being timed (running or paused), if any. */
  std::optional<ItemView> busyItem() const;
  const Topics& topics() const { return topics_; }

 private:
  using Reply = std::function<void(const std::string&)>;
  void online();
  void onMessage(const std::string& topic, const std::string& payload);
  void onProgramme(const std::string& payload, const Reply& reply);
  void onCommand(const std::string& payload);
  void apply(Programme programme);
  void applyOp(const AgendaOp& op);
  bool record(AgendaOp op);
  bool isSkipped(const std::string& itemId) const;
  const std::vector<ProgrammeItem>& programmeItems() const;
  void finish(const ProgrammeItem& item, const std::vector<Action>& log);
  void announce();
  void publish(const std::string& topic, const std::string& payload, bool retained = false);
  ItemView view(const ProgrammeItem& item, int64_t now) const;
  void load();
  bool saveState();
  bool saveProgrammes();

  Deps deps_;
  Topics topics_;
  std::vector<std::string> tokens_;
  std::optional<Programme> programme_;
  std::optional<Programme> pending_;
  std::map<std::string, std::vector<Action>> logs_;
  int64_t seq_ = 0;
  std::vector<QueuedResult> queue_;
  std::optional<std::string> code_;
  std::string selected_;
  std::vector<AgendaOp> ops_;     // changes to the current meeting, re-applied to a new rev
  std::vector<AgendaOp> outbox_;  // not yet acknowledged with agenda_ack
  std::map<std::string, DeviceResult> last_;  // last result of each item, for the results QR code
  std::optional<RehearsalPreset> rehearsal_;
  std::vector<ProgrammeItem> rehearsalItems_;
  std::optional<SignalPublisher> publisher_;
  // Cue tracking: the item and signal last reported, so a reboot or a new selection never buzzes.
  std::string cueItem_;
  Signal cueSignal_ = Signal::None;
  std::optional<int64_t> receivedAt_;
  std::optional<int64_t> checkStartedAt_;
  std::optional<ConnectionLight> shownLight_;
  bool testShown_ = false;  // whether shownTest_ has been sent at least once
  std::optional<Signal> shownTest_;
};

}  // namespace tommy
