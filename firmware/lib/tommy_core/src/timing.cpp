#include "timing.h"

#include <algorithm>
#include <numeric>

namespace tommy {

namespace {

int64_t sum(const std::vector<int64_t>& values) { return std::accumulate(values.begin(), values.end(), int64_t{0}); }

State closeInterval(const State& state, int64_t at) {
  if (state.status != Status::Running || !state.runningSince) return state;
  State next = state;
  next.intervalsMs += std::max<int64_t>(0, at - *state.runningSince);
  next.runningSince.reset();
  return next;
}

}  // namespace

int64_t elapsedAt(const State& state, int64_t now) {
  if (state.overrideMs) return *state.overrideMs;
  const int64_t running =
      state.status == Status::Running && state.runningSince ? std::max<int64_t>(0, now - *state.runningSince) : 0;
  return std::max<int64_t>(0, state.intervalsMs + running + sum(state.offsetsMs));
}

std::optional<State> step(const State& state, const Action& action) {
  switch (action.type) {
    case ActionType::Start: {
      if (state.status != Status::Idle) return std::nullopt;
      State next = state;
      next.status = Status::Running;
      next.runningSince = action.at;
      next.startedAt = action.at;
      return next;
    }
    case ActionType::Resume: {
      State next = state;
      if (state.status == Status::Paused) {
        next.status = Status::Running;
        next.runningSince = action.at;
        return next;
      }
      if (state.status != Status::Stopped) return std::nullopt;
      // Resume after Stop: carry on from the time shown at Stop (any edit
      // included), as if Pause had been pressed. The stopped gap is not speaking time.
      next.status = Status::Running;
      next.runningSince = action.at;
      next.stoppedAt.reset();
      if (state.overrideMs) next.intervalsMs = *state.overrideMs - sum(state.offsetsMs);
      next.overrideMs.reset();
      return next;
    }
    case ActionType::Pause: {
      if (state.status != Status::Running) return std::nullopt;
      State next = closeInterval(state, action.at);
      next.status = Status::Paused;
      return next;
    }
    case ActionType::Stop: {
      if (state.status != Status::Running && state.status != Status::Paused) return std::nullopt;
      State next = closeInterval(state, action.at);
      next.status = Status::Stopped;
      next.stoppedAt = action.at;
      return next;
    }
    case ActionType::Reset:
      if (state.status == Status::Idle && state.offsetsMs.empty()) return std::nullopt;
      return State{};
    case ActionType::Offset: {
      if (state.status == Status::Idle) return std::nullopt;
      // A negative offset can only take the time down to zero; the applied amount is recorded.
      const int64_t ms = std::max(action.ms, -elapsedAt(state, action.at));
      if (ms == 0) return std::nullopt;
      State next = state;
      next.offsetsMs.push_back(ms);
      if (state.overrideMs) next.overrideMs = *state.overrideMs + ms;
      return next;
    }
    case ActionType::Edit: {
      const std::string reason = trimJs(action.reason);
      if (state.status != Status::Stopped || reason.empty() || action.ms < 0) return std::nullopt;
      State next = state;
      next.edits.push_back(TimeEdit{action.at, elapsedAt(state, action.at), action.ms, reason});
      next.overrideMs = action.ms;
      return next;
    }
    case ActionType::Undo:
      return std::nullopt;  // handled by applyAction
  }
  return std::nullopt;
}

bool applyAction(Replay& replay, const Action& action) {
  if (action.type == ActionType::Undo) {
    if (replay.history.empty()) return false;
    replay.state = std::move(replay.history.back());
    replay.history.pop_back();
    return true;
  }
  std::optional<State> next = step(replay.state, action);
  if (!next) return false;
  replay.history.push_back(std::move(replay.state));
  replay.state = std::move(*next);
  return true;
}

Replay replay(const std::vector<Action>& actions) {
  Replay current;
  for (const Action& action : actions) applyAction(current, action);
  return current;
}

Signal signalAt(int64_t elapsedMs, const Profile& p) {
  const auto s = [](int64_t seconds) { return seconds * 1000; };
  const bool exceed = p.redAtExceed;
  const bool pastLimit = elapsedMs > s(int64_t{p.red} + p.graceSeconds);
  if (pastLimit && p.disqualifyEnabled) return Signal::Disqualified;
  // With red-on-exceed and no grace, red itself is the last signal; overtime would hide it.
  const bool overtimeShown = !p.overtimeNever && !(exceed && p.graceSeconds == 0);
  if (pastLimit && overtimeShown) return Signal::Overtime;
  if (exceed ? elapsedMs > s(p.red) : elapsedMs >= s(p.red)) return Signal::Red;
  if (p.redOnly) return Signal::None;
  if (elapsedMs >= s(p.amber)) return Signal::Amber;
  if (elapsedMs >= s(p.green)) return Signal::Green;
  return Signal::None;
}

Window qualifyingWindow(const Profile& p, WithinRule rule) {
  const bool useGrace = rule == WithinRule::Grace || p.disqualifyEnabled;
  const int64_t over = useGrace ? p.graceSeconds : 0;
  const int64_t under = useGrace && !p.redOnly ? p.graceUnderSeconds.value_or(p.graceSeconds) : 0;
  return Window{p.redOnly ? 0 : std::max<int64_t>(0, p.green - under) * 1000, (int64_t{p.red} + over) * 1000};
}

Result resultFor(int64_t elapsedMs, const Profile& p, WithinRule rule) {
  const Window w = qualifyingWindow(p, rule);
  const Result outcome = elapsedMs < w.minMs ? Result::Under : elapsedMs > w.maxMs ? Result::Over : Result::Within;
  return outcome != Result::Within && p.disqualifyEnabled ? Result::Disqualified : outcome;
}

int signalRank(Signal signal) { return static_cast<int>(signal); }

std::optional<NextSignal> nextSignal(int64_t elapsedMs, const Profile& p) {
  const Signal current = signalAt(elapsedMs, p);
  const int64_t limit = (int64_t{p.red} + p.graceSeconds) * 1000 + 1;
  const int64_t red = int64_t{p.red} * 1000 + (p.redAtExceed ? 1 : 0);
  std::vector<int64_t> candidates;
  if (!p.redOnly) {
    candidates.push_back(int64_t{p.green} * 1000);
    candidates.push_back(int64_t{p.amber} * 1000);
  }
  candidates.push_back(red);
  candidates.push_back(limit);
  for (int64_t at : candidates) {
    if (at <= elapsedMs) continue;
    const Signal signal = signalAt(at, p);
    if (signalRank(signal) > signalRank(current)) return NextSignal{signal, at - elapsedMs};
  }
  return std::nullopt;
}

namespace {

/** Length in bytes of the JavaScript whitespace character at `i`, or 0. */
size_t whitespaceAt(const std::string& t, size_t i) {
  const auto u = [&](size_t k) { return k < t.size() ? static_cast<unsigned char>(t[k]) : 0u; };
  const unsigned c = u(i);
  if (c == ' ' || (c >= 0x09 && c <= 0x0d)) return 1;
  if (c == 0xc2 && u(i + 1) == 0xa0) return 2;                     // U+00A0
  if (c == 0xe1 && u(i + 1) == 0x9a && u(i + 2) == 0x80) return 3;  // U+1680
  if (c == 0xe2 && u(i + 1) == 0x80) {
    const unsigned d = u(i + 2);
    if ((d >= 0x80 && d <= 0x8a) || d == 0xa8 || d == 0xa9 || d == 0xaf) return 3;  // U+2000-200A, 2028, 2029, 202F
  }
  if (c == 0xe2 && u(i + 1) == 0x81 && u(i + 2) == 0x9f) return 3;  // U+205F
  if (c == 0xe3 && u(i + 1) == 0x80 && u(i + 2) == 0x80) return 3;  // U+3000
  if (c == 0xef && u(i + 1) == 0xbb && u(i + 2) == 0xbf) return 3;  // U+FEFF
  return 0;
}

}  // namespace

std::string trimJs(const std::string& text) {
  size_t start = 0;
  while (start < text.size()) {
    const size_t n = whitespaceAt(text, start);
    if (!n) break;
    start += n;
  }
  // Scan forward, remembering where the last non-whitespace character ended.
  size_t end = start;
  for (size_t i = start; i < text.size();) {
    const size_t n = whitespaceAt(text, i);
    if (n) {
      i += n;
    } else {
      ++i;
      end = i;
    }
  }
  return text.substr(start, end - start);
}

const char* toString(Status v) {
  switch (v) {
    case Status::Idle: return "idle";
    case Status::Running: return "running";
    case Status::Paused: return "paused";
    case Status::Stopped: return "stopped";
  }
  return "idle";
}

const char* toString(Signal v) {
  switch (v) {
    case Signal::None: return "none";
    case Signal::Green: return "green";
    case Signal::Amber: return "amber";
    case Signal::Red: return "red";
    case Signal::Overtime: return "overtime";
    case Signal::Disqualified: return "disqualified";
  }
  return "none";
}

const char* toString(Result v) {
  switch (v) {
    case Result::Under: return "under";
    case Result::Within: return "within";
    case Result::Over: return "over";
    case Result::Disqualified: return "disqualified";
  }
  return "within";
}

const char* toString(ActionType v) {
  switch (v) {
    case ActionType::Start: return "start";
    case ActionType::Pause: return "pause";
    case ActionType::Resume: return "resume";
    case ActionType::Stop: return "stop";
    case ActionType::Reset: return "reset";
    case ActionType::Offset: return "offset";
    case ActionType::Edit: return "edit";
    case ActionType::Undo: return "undo";
  }
  return "start";
}

const char* toString(TimerEvent::Type v) {
  using T = TimerEvent::Type;
  switch (v) {
    case T::Started: return "started";
    case T::Paused: return "paused";
    case T::Resumed: return "resumed";
    case T::Stopped: return "stopped";
    case T::Reset: return "reset";
    case T::Undone: return "undone";
    case T::OffsetApplied: return "offsetApplied";
    case T::Edited: return "edited";
    case T::SignalChanged: return "signalChanged";
  }
  return "started";
}

template <typename E, size_t N>
static std::optional<E> parseEnum(const std::string& text, const E (&values)[N]) {
  for (E value : values)
    if (text == toString(value)) return value;
  return std::nullopt;
}

std::optional<Status> parseStatus(const std::string& t) {
  static const Status all[] = {Status::Idle, Status::Running, Status::Paused, Status::Stopped};
  return parseEnum(t, all);
}
std::optional<Signal> parseSignal(const std::string& t) {
  static const Signal all[] = {Signal::None, Signal::Green, Signal::Amber, Signal::Red, Signal::Overtime, Signal::Disqualified};
  return parseEnum(t, all);
}
std::optional<Result> parseResult(const std::string& t) {
  static const Result all[] = {Result::Under, Result::Within, Result::Over, Result::Disqualified};
  return parseEnum(t, all);
}
std::optional<ActionType> parseActionType(const std::string& t) {
  static const ActionType all[] = {ActionType::Start, ActionType::Pause, ActionType::Resume, ActionType::Stop,
                                   ActionType::Reset, ActionType::Offset, ActionType::Edit,  ActionType::Undo};
  return parseEnum(t, all);
}

// ---- Timer -------------------------------------------------------------------

Timer::Timer(Clock clock, Profile profile, WithinRule rule) : clock_(std::move(clock)), profile_(profile), rule_(rule) { load({}); }

void Timer::load(const std::vector<Action>& log) {
  actions_ = log;
  current_ = replay(actions_);
  lastSignal_ = signalFor(clock_());
}

Signal Timer::signalFor(int64_t now) const {
  return current_.state.status == Status::Idle ? Signal::None : signalAt(elapsedAt(current_.state, now), profile_);
}

void Timer::emit(const TimerEvent& event) {
  for (const Listener& listener : listeners_) listener(event);
}

void Timer::emitSignal(int64_t now) {
  const Signal signal = signalFor(now);
  if (signal == lastSignal_) return;
  TimerEvent event{TimerEvent::Type::SignalChanged, now, elapsedAt(current_.state, now)};
  event.from = lastSignal_;
  event.to = signal;
  lastSignal_ = signal;
  emit(event);
}

std::optional<Action> Timer::dispatch(ActionType type, int64_t ms, const std::string& reason) {
  const int64_t now = clock_();
  // Every action time is an evaluation point: report the signal reached just before it.
  emitSignal(now);
  Action action{type, now, ms, reason};
  Replay next = current_;
  if (!applyAction(next, action)) return std::nullopt;
  const int64_t before = elapsedAt(current_.state, now);
  actions_.push_back(action);
  current_ = std::move(next);
  TimerEvent event{TimerEvent::Type::Started, now, elapsedAt(current_.state, now)};
  switch (type) {
    case ActionType::Start: event.type = TimerEvent::Type::Started; break;
    case ActionType::Pause: event.type = TimerEvent::Type::Paused; break;
    case ActionType::Resume: event.type = TimerEvent::Type::Resumed; break;
    case ActionType::Stop: event.type = TimerEvent::Type::Stopped; break;
    case ActionType::Reset: event.type = TimerEvent::Type::Reset; break;
    case ActionType::Undo: event.type = TimerEvent::Type::Undone; break;
    case ActionType::Offset:
      event.type = TimerEvent::Type::OffsetApplied;
      event.ms = ms;
      break;
    case ActionType::Edit:
      event.type = TimerEvent::Type::Edited;
      event.fromMs = before;
      event.reason = trimJs(reason);
      break;
  }
  emit(event);
  emitSignal(now);
  return action;
}

}  // namespace tommy
