#pragma once

// C++ port of src/engine/timing (docs/TIMING_SPEC.md). Pure: no clock reads,
// no I/O, no Arduino. Checked against test-vectors/timing.json by
// test/test_timing. All times are integer milliseconds.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace tommy {

enum class Status { Idle, Running, Paused, Stopped };
enum class Signal { None, Green, Amber, Red, Overtime, Disqualified };
enum class Result { Under, Within, Over, Disqualified };
enum class WithinRule { Strict, Grace };
enum class ActionType { Start, Pause, Resume, Stop, Reset, Offset, Edit, Undo };

/** Thresholds in whole seconds; the optional fields default to a classic card set (TIMING_SPEC §3). */
struct Profile {
  int32_t green = 0;
  int32_t amber = 0;
  int32_t red = 0;
  int32_t graceSeconds = 0;
  bool disqualifyEnabled = false;
  std::optional<int32_t> graceUnderSeconds;
  bool redOnly = false;
  bool redAtExceed = false;    // redAt: "exceed"
  bool overtimeNever = false;  // overtime: "never"
};

struct Action {
  ActionType type = ActionType::Start;
  int64_t at = 0;
  int64_t ms = 0;      // offset and edit
  std::string reason;  // edit
};

struct TimeEdit {
  int64_t at = 0;
  int64_t fromMs = 0;
  int64_t toMs = 0;
  std::string reason;
  bool operator==(const TimeEdit& o) const { return at == o.at && fromMs == o.fromMs && toMs == o.toMs && reason == o.reason; }
};

/** Derived by replaying the action log (TIMING_SPEC §2). */
struct State {
  Status status = Status::Idle;
  std::optional<int64_t> runningSince;
  int64_t intervalsMs = 0;
  std::vector<int64_t> offsetsMs;
  std::optional<int64_t> overrideMs;
  std::vector<TimeEdit> edits;
  std::optional<int64_t> startedAt;
  std::optional<int64_t> stoppedAt;
};

int64_t elapsedAt(const State& state, int64_t now);

/** Applies one non-undo action; nullopt when it is not accepted in this state (nothing is recorded). */
std::optional<State> step(const State& state, const Action& action);

struct Replay {
  State state;
  std::vector<State> history;
};

/** Applies one action, undo included. Returns false, and leaves `replay` unchanged, when it has no effect. */
bool applyAction(Replay& replay, const Action& action);
Replay replay(const std::vector<Action>& actions);

Signal signalAt(int64_t elapsedMs, const Profile& profile);
Result resultFor(int64_t elapsedMs, const Profile& profile, WithinRule rule);

struct Window {
  int64_t minMs;
  int64_t maxMs;
};
Window qualifyingWindow(const Profile& profile, WithinRule rule);

struct NextSignal {
  Signal signal;
  int64_t inMs;
};
/** The next signal a running speech will reach and in how long ("amber in 0:20", Timer's screen only). */
std::optional<NextSignal> nextSignal(int64_t elapsedMs, const Profile& profile);

/** none < green < amber < red < overtime < disqualified */
int signalRank(Signal signal);

/** Trims whitespace as JavaScript's String.prototype.trim does (ASCII and Unicode spaces, UTF-8). */
std::string trimJs(const std::string& text);

const char* toString(Status value);
const char* toString(Signal value);
const char* toString(Result value);
const char* toString(ActionType value);
std::optional<Status> parseStatus(const std::string& text);
std::optional<Signal> parseSignal(const std::string& text);
std::optional<Result> parseResult(const std::string& text);
std::optional<ActionType> parseActionType(const std::string& text);

/** Never goes backwards: returns the last value again while the source steps back (TIMING_SPEC §1). */
class MonotonicClock {
 public:
  explicit MonotonicClock(std::function<int64_t()> source) : source_(std::move(source)) {}
  int64_t operator()() {
    const int64_t now = source_();
    if (now > last_) last_ = now;
    return last_;
  }

 private:
  std::function<int64_t()> source_;
  int64_t last_ = INT64_MIN;
};

struct TimerEvent {
  enum class Type { Started, Paused, Resumed, Stopped, Reset, Undone, OffsetApplied, Edited, SignalChanged };
  Type type;
  int64_t at = 0;
  int64_t elapsedMs = 0;
  int64_t ms = 0;      // offsetApplied
  int64_t fromMs = 0;  // edited
  std::string reason;  // edited
  Signal from = Signal::None;
  Signal to = Signal::None;
};
const char* toString(TimerEvent::Type value);

/**
 * The portable timer of src/engine/timing/timer.ts: the action log plus the
 * rules to interpret it. The host calls tick() from its loop (at least 10 times
 * a second on the device) and dispatch() for user actions, then persists the
 * returned action.
 */
class Timer {
 public:
  using Clock = std::function<int64_t()>;
  using Listener = std::function<void(const TimerEvent&)>;

  Timer(Clock clock, Profile profile, WithinRule rule = WithinRule::Grace);

  /** Replaces the log silently (after a reboot). Emits nothing: a restart never replays a buzz. */
  void load(const std::vector<Action>& log);
  const std::vector<Action>& actions() const { return actions_; }
  const State& state() const { return current_.state; }
  int64_t elapsedMs() const { return elapsedAt(current_.state, clock_()); }
  Signal signal() const { return signalFor(clock_()); }
  Result result() const { return resultFor(elapsedMs(), profile_, rule_); }
  bool canUndo() const { return !current_.history.empty(); }
  const Profile& profile() const { return profile_; }

  /** Stamps the action with the clock. Returns it to persist, or nullopt when it had no effect. */
  std::optional<Action> dispatch(ActionType type, int64_t ms = 0, const std::string& reason = "");
  void tick() { emitSignal(clock_()); }
  void onEvent(Listener listener) { listeners_.push_back(std::move(listener)); }

 private:
  Signal signalFor(int64_t now) const;
  void emitSignal(int64_t now);
  void emit(const TimerEvent& event);

  Clock clock_;
  Profile profile_;
  WithinRule rule_;
  std::vector<Action> actions_;
  Replay current_;
  Signal lastSignal_ = Signal::None;
  std::vector<Listener> listeners_;
};

}  // namespace tommy
