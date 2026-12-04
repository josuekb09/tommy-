#include "device_core.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cstdio>

namespace tommy {

namespace {

const std::vector<Action> kNoLog;

void writeActions(JsonArray out, const std::vector<Action>& log) {
  for (const Action& a : log) {
    JsonObject o = out.add<JsonObject>();
    o["type"] = toString(a.type);
    o["at"] = a.at;
    if (a.type == ActionType::Offset || a.type == ActionType::Edit) o["ms"] = a.ms;
    if (a.type == ActionType::Edit) o["reason"] = a.reason;
  }
}

std::vector<Action> readActions(JsonArrayConst in) {
  std::vector<Action> log;
  for (JsonVariantConst v : in) {
    const std::optional<ActionType> type = parseActionType(v["type"] | "");
    if (!type) continue;
    log.push_back(Action{*type, v["at"] | int64_t{0}, v["ms"] | int64_t{0}, v["reason"] | ""});
  }
  return log;
}

}  // namespace

DeviceCore::DeviceCore(Deps deps) : deps_(std::move(deps)), topics_(topicsFor(deps_.id)) {
  if (deps_.output) publisher_.emplace(*deps_.output);
  deps_.network.onMessage([this](const std::string& topic, const std::string& payload) { onMessage(topic, payload); });
  deps_.network.onConnection([this](bool connected) {
    if (connected) online();
  });
}

void DeviceCore::begin() {
  load();
  deps_.network.setWill(topics_.status, "offline", true);
  if (deps_.network.connected()) online();
  if (tokens_.empty() && !code_) newPairCode();
  // After a reboot the current signal is taken silently: a restart never replays a buzz.
  if (const std::optional<ItemView> busy = busyItem()) {
    cueItem_ = busy->item->id;
    cueSignal_ = busy->signal;
  }
}

void DeviceCore::online() {
  publish(topics_.status, "online", true);
  deps_.network.subscribe(topics_.cmd);
  deps_.network.subscribe(topics_.meeting);
  announce();
  // Every result not yet acknowledged is sent again.
  for (const QueuedResult& result : queue_) publish(topics_.result, result.json);
}

void DeviceCore::publish(const std::string& topic, const std::string& payload, bool retained) {
  deps_.network.publish(topic, payload, retained);
}

void DeviceCore::announce() {
  if (code_) publish(pairTopic(*code_), encodeAnnouncement(deps_.id, deps_.name, deps_.firmware), true);
}

std::string DeviceCore::newPairCode() {
  if (code_) publish(pairTopic(*code_), "", true);
  char digits[8];
  std::snprintf(digits, sizeof digits, "%06u", static_cast<unsigned>(deps_.random() % 1000000u));
  code_ = std::string(digits);
  saveState();
  announce();
  return *code_;
}

const std::vector<Action>& DeviceCore::log(const std::string& itemId) const {
  const auto it = logs_.find(itemId);
  return it == logs_.end() ? kNoLog : it->second;
}

ItemView DeviceCore::view(const ProgrammeItem& item, int64_t now) const {
  const std::vector<Action>& actions = log(item.id);
  const State state = replay(actions).state;
  const int64_t at = state.status == Status::Running || actions.empty() ? now : actions.back().at;
  const int64_t elapsed = elapsedAt(state, at);
  return ItemView{&item, state.status, elapsed, state.status == Status::Idle ? Signal::None : signalAt(elapsed, item.p)};
}

std::vector<ItemView> DeviceCore::items() const {
  std::vector<ItemView> out;
  if (!programme_) return out;
  const int64_t now = deps_.clock.nowMs();
  for (const ProgrammeItem& item : programme_->items) out.push_back(view(item, now));
  return out;
}

std::optional<ItemView> DeviceCore::busyItem() const {
  for (const ItemView& v : items())
    if (v.status == Status::Running || v.status == Status::Paused) return v;
  return std::nullopt;
}

void DeviceCore::select(const std::string& itemId) {
  if (programme_ && programme_->item(itemId)) selected_ = itemId;
}

bool DeviceCore::press(Input input) {
  if (!programme_) return false;
  const ProgrammeItem* item = programme_->item(selected_);
  if (!item) return false;
  const std::optional<ItemView> busy = busyItem();
  if (busy && busy->item->id != item->id) return false;
  const int64_t at = deps_.clock.nowMs();
  std::vector<Action> next = log(item->id);
  Replay current = replay(next);
  Action action{ActionType::Start, at};
  switch (input) {
    case Input::Offset:
      action.type = ActionType::Offset;
      action.ms = kOffsetMs;
      break;
    case Input::Undo: action.type = ActionType::Undo; break;
    case Input::Stop: action.type = ActionType::Stop; break;
    case Input::Start: action.type = current.state.status == Status::Paused ? ActionType::Resume : ActionType::Start; break;
  }
  if (!applyAction(current, action)) return false;
  next.push_back(action);
  logs_[item->id] = next;
  // Every change that leaves the speech stopped (Stop, or +10 s after Stop) sends a new result.
  if (current.state.status == Status::Stopped) finish(*item, next);
  // A programme received during the speech is applied once nothing is being timed.
  bool swapped = false;
  if (pending_ && !busyItem()) {
    apply(std::move(*pending_));
    swapped = true;
  }
  // The log is in flash after every action: a reboot recovers the exact time.
  saveState();
  if (swapped) saveProgrammes();
  return true;
}

void DeviceCore::finish(const ProgrammeItem& item, const std::vector<Action>& log) {
  DeviceResult result;
  result.meetingId = programme_->meetingId;
  result.itemId = item.id;
  result.actions = log;
  result.elapsedMs = elapsedAt(replay(log).state, log.back().at);
  result.signalReached = signalAt(result.elapsedMs, item.p);
  result.seq = ++seq_;
  result.epochClock = deps_.clock.epochSynced();
  QueuedResult queued{result.meetingId, result.itemId, result.seq, encodeResult(result)};
  queue_.push_back(queued);
  publish(topics_.result, queued.json);
}

void DeviceCore::onMessage(const std::string& topic, const std::string& payload) {
  if (topic == topics_.meeting) onMeeting(payload);
  else if (topic == topics_.cmd) onCommand(payload);
}

void DeviceCore::onMeeting(const std::string& payload) {
  // The site clears the retained copy once it has our meeting_loaded: keep what is in flash.
  if (payload.empty()) return;
  ProgrammeCheck check = parseProgramme(payload, tokens_);
  if (!check.ok()) return publish(topics_.event, encodeError(check.code, check.message, check.meetingId, check.rev));
  Programme programme = std::move(*check.programme);
  const std::optional<Programme>& latest = pending_ ? pending_ : programme_;
  if (latest && latest->meetingId == programme.meetingId) {
    // A reconnecting device receives the retained copy again: confirm, reload nothing.
    if (programme.rev == latest->rev) return publish(topics_.event, encodeMeetingLoaded(programme.meetingId, programme.rev));
    if (programme.rev < latest->rev) return publish(topics_.event, encodeError(ErrorCode::StaleRev, "", check.meetingId, check.rev));
  }
  const std::string meetingId = programme.meetingId;
  const int64_t rev = programme.rev;
  // Never swap the programme during a speech: keep it, apply it after Stop.
  if (busyItem()) pending_ = std::move(programme);
  else apply(std::move(programme));
  saveProgrammes();
  saveState();
  // Stored in flash: acknowledged, even when it waits for the speech to end.
  publish(topics_.event, encodeMeetingLoaded(meetingId, rev));
}

void DeviceCore::apply(Programme programme) {
  const bool sameMeeting = programme_ && programme_->meetingId == programme.meetingId;
  // Logs of the same meeting are kept; results of any meeting stay queued until acknowledged.
  std::map<std::string, std::vector<Action>> kept;
  if (sameMeeting)
    for (auto& entry : logs_)
      if (programme.item(entry.first)) kept.emplace(entry.first, std::move(entry.second));
  logs_ = std::move(kept);
  programme_ = std::move(programme);
  pending_.reset();
  if (selected_.empty() || !programme_->item(selected_)) {
    selected_.clear();
    for (const ProgrammeItem& item : programme_->items)
      if (log(item.id).empty()) {
        selected_ = item.id;
        break;
      }
  }
}

void DeviceCore::onCommand(const std::string& payload) {
  const std::optional<Command> command = parseCommand(payload);
  if (!command) return;
  const std::string& token = command->tok;
  if (command->kind == Command::Kind::Pair) {
    const bool ok = code_ && command->code == code_ && command->token == token && jsLength(token) >= 12;
    if (ok) {
      publish(pairTopic(*code_), "", true);  // clear the retained announcement
      tokens_.erase(std::remove(tokens_.begin(), tokens_.end(), token), tokens_.end());
      tokens_.push_back(token);
      code_.reset();
      saveState();
    }
    return publish(topics_.event, encodePaired(token, ok));
  }
  // Every other command needs a paired token.
  if (std::find(tokens_.begin(), tokens_.end(), token) == tokens_.end()) return;
  switch (command->kind) {
    case Command::Kind::Unpair:
      tokens_.erase(std::remove(tokens_.begin(), tokens_.end(), token), tokens_.end());
      if (tokens_.empty()) newPairCode();
      break;
    case Command::Kind::Ping: return publish(topics_.event, encodePong());
    case Command::Kind::ResultAck:
      queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                  [&](const QueuedResult& r) {
                                    return command->meetingId == r.meetingId && command->itemId == r.itemId &&
                                           command->seq == std::optional<int64_t>(r.seq);
                                  }),
                   queue_.end());
      break;
    default: return;
  }
  saveState();
}

void DeviceCore::tick() {
  const int64_t now = deps_.clock.nowMs();
  std::optional<ItemView> focus = busyItem();
  if (!focus && programme_)
    if (const ProgrammeItem* item = programme_->item(selected_)) focus = view(*item, now);

  if (focus) {
    const ProgrammeItem& item = *focus->item;
    const std::vector<Action>& actions = log(item.id);
    // Cues only while running and only when the signal moves up; a new item starts silently.
    if (cueItem_ != item.id) {
      cueItem_ = item.id;
      cueSignal_ = focus->signal;
    } else if (focus->signal != cueSignal_) {
      if (focus->status == Status::Running && signalRank(focus->signal) > signalRank(cueSignal_) && deps_.output)
        deps_.output->cue(focus->signal);
      cueSignal_ = focus->signal;
    }
    if (publisher_) {
      SignalPublisher::Snapshot s;
      s.signal = focus->signal;
      if (!programme_->contest && item.person) s.details.person = item.person;  // never a name in contest mode
      s.details.activity = item.label;
      s.details.range = item.range;
      s.details.contest = programme_->contest;
      s.details.profile = item.p;
      const int64_t at = actions.empty() ? now : actions.back().at;
      s.clock = ClockState{elapsedAt(replay(actions).state, at), at, focus->status == Status::Running, true};
      s.clockKey = item.id + ":" + std::to_string(actions.size());
      publisher_->update(s);
    }
  }

  if (deps_.display) {
    RearView rear;
    rear.title = programme_ ? programme_->title : "No programme";
    rear.status = deps_.network.connected() ? "Connected" : "Offline";
    rear.pairCode = code_.value_or("");
    rear.queued = queue_.size();
    rear.pendingProgramme = pending_.has_value();
    FrontView front;
    if (focus) {
      rear.person = focus->item->person.value_or("");
      rear.label = focus->item->label;
      rear.range = focus->item->range;
      rear.elapsed = formatElapsed(focus->elapsedMs);
      rear.signal = focus->signal;
      rear.timerStatus = focus->status;
      front.signal = focus->signal;
      front.elapsed = rear.elapsed;
      if (!programme_->contest) front.person = rear.person;
    }
    front.word = signalWord(front.signal);
    deps_.display->showRear(rear);
    deps_.display->showFront(front);
  }
}

// ---- Flash ------------------------------------------------------------------------

void DeviceCore::load() {
  if (const std::optional<std::string> text = deps_.storage.read(kStateKey)) {
    JsonDocument doc;
    if (deserializeJson(doc, *text) == DeserializationError::Ok) {
      for (JsonVariantConst t : doc["tokens"].as<JsonArrayConst>())
        if (t.is<const char*>()) tokens_.push_back(t.as<const char*>());
      seq_ = doc["seq"] | int64_t{0};
      if (doc["code"].is<const char*>()) code_ = std::string(doc["code"].as<const char*>());
      selected_ = doc["selected"] | "";
      for (JsonPairConst entry : doc["logs"].as<JsonObjectConst>())
        logs_[entry.key().c_str()] = readActions(entry.value().as<JsonArrayConst>());
      for (JsonVariantConst q : doc["queue"].as<JsonArrayConst>())
        queue_.push_back(QueuedResult{q["meetingId"] | "", q["itemId"] | "", q["seq"] | int64_t{0}, q["json"] | ""});
    }
  }
  // Programmes were validated when they arrived; the token may have been unpaired since.
  if (const std::optional<std::string> json = deps_.storage.read(kMeetingKey)) {
    ProgrammeCheck check = parseProgramme(*json, tokens_, false);
    if (check.ok()) programme_ = std::move(check.programme);
  }
  if (const std::optional<std::string> json = deps_.storage.read(kPendingKey)) {
    ProgrammeCheck check = parseProgramme(*json, tokens_, false);
    if (check.ok()) pending_ = std::move(check.programme);
  }
}

void DeviceCore::saveState() {
  JsonDocument doc;
  JsonArray tokens = doc["tokens"].to<JsonArray>();
  for (const std::string& t : tokens_) tokens.add(t);
  doc["seq"] = seq_;
  if (code_) doc["code"] = *code_;
  doc["selected"] = selected_;
  JsonObject logs = doc["logs"].to<JsonObject>();
  for (const auto& entry : logs_) writeActions(logs[entry.first].to<JsonArray>(), entry.second);
  JsonArray queue = doc["queue"].to<JsonArray>();
  for (const QueuedResult& r : queue_) {
    JsonObject o = queue.add<JsonObject>();
    o["meetingId"] = r.meetingId;
    o["itemId"] = r.itemId;
    o["seq"] = r.seq;
    o["json"] = r.json;
  }
  std::string out;
  serializeJson(doc, out);
  deps_.storage.write(kStateKey, out);
}

void DeviceCore::saveProgrammes() {
  if (programme_) deps_.storage.write(kMeetingKey, programme_->json);
  else deps_.storage.remove(kMeetingKey);
  if (pending_) deps_.storage.write(kPendingKey, pending_->json);
  else deps_.storage.remove(kPendingKey);
}

}  // namespace tommy
