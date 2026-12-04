#pragma once

// The device side of docs/DEVICE_PROTOCOL.md: pairing, the programme (with
// "never swap during a speech"), timing each item from its action log in
// flash, and the result queue kept until result_ack. A C++ port of
// src/device/simulator.ts (FakeDevice); hardware only through ports.h.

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

struct ItemView {
  const ProgrammeItem* item;
  Status status;
  int64_t elapsedMs;
  Signal signal;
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
  };

  static constexpr int64_t kOffsetMs = 10000;
  // Flash keys (LittleFS paths on the board).
  static constexpr const char* kMeetingKey = "/meeting.json";
  static constexpr const char* kPendingKey = "/pending.json";
  static constexpr const char* kStateKey = "/state.json";

  explicit DeviceCore(Deps deps);

  /** Loads flash, sets the last will, and shows a pairing code if no browser is paired. */
  void begin();
  /** From the main loop, at least 10 times a second: signal output, cues, screens. */
  void tick();

  /** One button. Returns false when the action is not valid now (nothing is recorded). */
  bool press(Input input);
  void select(const std::string& itemId);
  /** Shows a new 6-digit code and announces it, retained, on tommy/pair/<code>. */
  std::string newPairCode();

  const std::vector<std::string>& tokens() const { return tokens_; }
  const std::optional<Programme>& programme() const { return programme_; }
  const std::optional<Programme>& pending() const { return pending_; }
  const std::vector<QueuedResult>& queue() const { return queue_; }
  const std::optional<std::string>& code() const { return code_; }
  const std::string& selectedId() const { return selected_; }
  const std::vector<Action>& log(const std::string& itemId) const;
  std::vector<ItemView> items() const;
  /** The item being timed (running or paused), if any. */
  std::optional<ItemView> busyItem() const;
  const Topics& topics() const { return topics_; }

 private:
  void online();
  void onMessage(const std::string& topic, const std::string& payload);
  void onMeeting(const std::string& payload);
  void onCommand(const std::string& payload);
  void apply(Programme programme);
  void finish(const ProgrammeItem& item, const std::vector<Action>& log);
  void announce();
  void publish(const std::string& topic, const std::string& payload, bool retained = false);
  ItemView view(const ProgrammeItem& item, int64_t now) const;
  void load();
  void saveState();
  void saveProgrammes();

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
  std::optional<SignalPublisher> publisher_;
  // Cue tracking: the item and signal last reported, so a reboot or a new selection never buzzes.
  std::string cueItem_;
  Signal cueSignal_ = Signal::None;
};

}  // namespace tommy
