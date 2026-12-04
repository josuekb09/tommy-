#include "device_core.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cstdio>

#include "qr.h"

namespace tommy {

namespace {

const std::vector<Action> kNoLog;
const std::vector<ProgrammeItem> kNoItems;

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

const char* presetName(RehearsalPreset preset) {
  switch (preset) {
    case RehearsalPreset::OneToTwo: return "1-2";
    case RehearsalPreset::TwoToThree: return "2-3";
    case RehearsalPreset::FiveToSeven: return "5-7";
  }
  return "5-7";
}

std::optional<RehearsalPreset> parsePreset(const std::string& name) {
  if (name == "1-2") return RehearsalPreset::OneToTwo;
  if (name == "2-3") return RehearsalPreset::TwoToThree;
  if (name == "5-7") return RehearsalPreset::FiveToSeven;
  return std::nullopt;
}

/** The same ranges as rehearsalPresets in src/device/simulator.ts. */
ProgrammeItem rehearsalItem(RehearsalPreset preset) {
  Profile p;
  switch (preset) {
    case RehearsalPreset::OneToTwo: p.green = 60, p.amber = 90, p.red = 120; break;
    case RehearsalPreset::TwoToThree: p.green = 120, p.amber = 150, p.red = 180; break;
    case RehearsalPreset::FiveToSeven: p.green = 300, p.amber = 360, p.red = 420; break;
  }
  p.graceSeconds = 30;
  ProgrammeItem item;
  item.id = DeviceCore::kRehearsalId;
  item.seg = "other";
  item.role = "Other";
  item.label = "Rehearsal";
  item.range = rangeLabel(p);
  item.p = p;
  return item;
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
  // Everything not yet acknowledged is sent again.
  for (const QueuedResult& result : queue_) publish(topics_.result, result.json);
  for (const AgendaOp& op : outbox_) publish(topics_.event, encodeAgendaEvent(op));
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

std::optional<std::string> DeviceCore::pairLink() const {
  if (!code_) return std::nullopt;
  return tommy::pairLink(deps_.site, *code_, deps_.id);
}

const std::vector<Action>& DeviceCore::log(const std::string& itemId) const {
  const auto it = logs_.find(itemId);
  return it == logs_.end() ? kNoLog : it->second;
}

const std::vector<ProgrammeItem>& DeviceCore::programmeItems() const {
  if (programme_) return programme_->items;
  return rehearsal_ ? rehearsalItems_ : kNoItems;
}

bool DeviceCore::isSkipped(const std::string& itemId) const {
  return std::any_of(ops_.begin(), ops_.end(), [&](const AgendaOp& op) { return op.op == "skip" && op.itemId == itemId; });
}

ItemView DeviceCore::view(const ProgrammeItem& item, int64_t now) const {
  const std::vector<Action>& actions = log(item.id);
  const State state = replay(actions).state;
  const int64_t at = state.status == Status::Running || actions.empty() ? now : actions.back().at;
  const int64_t elapsed = elapsedAt(state, at);
  return ItemView{&item, state.status, elapsed, state.status == Status::Idle ? Signal::None : signalAt(elapsed, item.p), isSkipped(item.id)};
}

std::vector<ItemView> DeviceCore::items() const {
  std::vector<ItemView> out;
  const int64_t now = deps_.clock.nowMs();
  for (const ProgrammeItem& item : programmeItems()) out.push_back(view(item, now));
  return out;
}

std::optional<ItemView> DeviceCore::busyItem() const {
  for (const ItemView& v : items())
    if (v.status == Status::Running || v.status == Status::Paused) return v;
  return std::nullopt;
}

void DeviceCore::select(const std::string& itemId) {
  for (const ProgrammeItem& item : programmeItems())
    if (item.id == itemId) selected_ = itemId;
}

bool DeviceCore::press(Input input) {
  const std::vector<ProgrammeItem>& all = programmeItems();
  const auto found = std::find_if(all.begin(), all.end(), [&](const ProgrammeItem& i) { return i.id == selected_; });
  if (found == all.end() || isSkipped(found->id)) return false;
  const ProgrammeItem item = *found;  // a copy: a pending programme may replace the list below
  const std::optional<ItemView> busy = busyItem();
  if (busy && busy->item->id != item.id) return false;
  const int64_t at = deps_.clock.nowMs();
  std::vector<Action> next = log(item.id);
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

  // Keep a rollback copy until the append-only log (and, on Stop, its queued result) is durable.
  // The MQTT publish happens only after this write succeeds.
  const auto oldProgramme = programme_;
  const auto oldPending = pending_;
  const auto oldLogs = logs_;
  const auto oldQueue = queue_;
  const auto oldOps = ops_;
  const auto oldLast = last_;
  const auto oldRehearsal = rehearsal_;
  const auto oldRehearsalItems = rehearsalItems_;
  const std::string oldSelected = selected_;
  const int64_t oldSeq = seq_;
  logs_[item.id] = next;
  // Every change that leaves the speech stopped (Stop, or +10 s after Stop) sends a new result. Rehearsals send nothing.
  const bool resultReady = current.state.status == Status::Stopped && item.id != kRehearsalId;
  if (resultReady) finish(item, next);
  // A programme received during the speech is applied once nothing is being timed.
  bool swapped = false;
  if (pending_ && !busyItem()) {
    apply(std::move(*pending_));
    swapped = true;
  }
  // The log and result queue are committed before the site can receive a result.
  const bool saved = (!swapped || saveProgrammes()) && saveState();
  if (!saved) {
    programme_ = oldProgramme;
    pending_ = oldPending;
    logs_ = oldLogs;
    queue_ = oldQueue;
    ops_ = oldOps;
    last_ = oldLast;
    rehearsal_ = oldRehearsal;
    rehearsalItems_ = oldRehearsalItems;
    selected_ = oldSelected;
    seq_ = oldSeq;
    return false;
  }
  if (resultReady && !queue_.empty()) publish(topics_.result, queue_.back().json);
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
  last_[item.id] = result;
}

void DeviceCore::onMessage(const std::string& topic, const std::string& payload) {
  if (topic == topics_.meeting) onProgramme(payload, [this](const std::string& event) { publish(topics_.event, event); });
  else if (topic == topics_.cmd) onCommand(payload);
}

std::vector<std::string> DeviceCore::onSerialLine(const std::string& line) {
  std::vector<std::string> replies;
  // Plan B by cable: the same programme JSON, checked the same way, answered with the same event.
  if (!line.empty()) onProgramme(line, [&replies](const std::string& event) { replies.push_back(event); });
  return replies;
}

void DeviceCore::onProgramme(const std::string& payload, const Reply& reply) {
  // The site clears the retained copy once it has our meeting_loaded: keep what is in flash.
  if (payload.empty()) return;
  ProgrammeCheck check = parseProgramme(payload, tokens_);
  if (!check.ok()) return reply(encodeError(check.code, check.message, check.meetingId, check.rev));
  Programme programme = std::move(*check.programme);
  const std::optional<Programme>& latest = pending_ ? pending_ : programme_;
  if (latest && latest->meetingId == programme.meetingId) {
    // A reconnecting device receives the retained copy again: confirm, reload nothing.
    if (programme.rev == latest->rev) {
      if (saveProgrammes() && saveState()) reply(encodeMeetingLoaded(programme.meetingId, programme.rev));
      return;
    }
    if (programme.rev < latest->rev) return reply(encodeError(ErrorCode::StaleRev, "", check.meetingId, check.rev));
  }
  const std::string meetingId = programme.meetingId;
  const int64_t rev = programme.rev;
  const auto oldProgramme = programme_;
  const auto oldPending = pending_;
  const auto oldLogs = logs_;
  const auto oldOps = ops_;
  const auto oldLast = last_;
  const auto oldRehearsal = rehearsal_;
  const auto oldRehearsalItems = rehearsalItems_;
  const std::string oldSelected = selected_;
  const auto oldReceivedAt = receivedAt_;
  // Never swap the programme during a speech: keep it, apply it after Stop.
  if (busyItem()) pending_ = std::move(programme);
  else apply(std::move(programme));
  receivedAt_ = deps_.clock.nowMs();
  if (!saveProgrammes() || !saveState()) {
    programme_ = oldProgramme;
    pending_ = oldPending;
    logs_ = oldLogs;
    ops_ = oldOps;
    last_ = oldLast;
    rehearsal_ = oldRehearsal;
    rehearsalItems_ = oldRehearsalItems;
    selected_ = oldSelected;
    receivedAt_ = oldReceivedAt;
    return;  // no meeting_loaded until the programme is safely on flash
  }
  // Stored in flash: acknowledged, even when it waits for the speech to end.
  reply(encodeMeetingLoaded(meetingId, rev));
}

void DeviceCore::apply(Programme programme) {
  const bool sameMeeting = programme_ && programme_->meetingId == programme.meetingId;
  programme_ = std::move(programme);
  pending_.reset();
  rehearsal_.reset();
  if (rehearsalItems_.size()) logs_.erase(kRehearsalId);
  rehearsalItems_.clear();
  // Changes made on Tommy are kept for the same meeting: re-applied until the site's new rev includes them.
  if (sameMeeting) {
    for (const AgendaOp& op : ops_) applyOp(op);
  } else {
    ops_.clear();
  }
  // Logs of the same meeting are kept; results of any meeting stay queued until acknowledged.
  std::map<std::string, std::vector<Action>> kept;
  if (sameMeeting)
    for (auto& entry : logs_)
      if (programme_->item(entry.first)) kept.emplace(entry.first, std::move(entry.second));
  logs_ = std::move(kept);
  if (!sameMeeting) last_.clear();
  if (selected_.empty() || !programme_->item(selected_)) {
    selected_.clear();
    for (const ProgrammeItem& item : programme_->items)
      if (log(item.id).empty() && !isSkipped(item.id)) {
        selected_ = item.id;
        break;
      }
  }
}

// ---- Agenda changes made on Tommy --------------------------------------------------

void DeviceCore::applyOp(const AgendaOp& op) {
  std::vector<ProgrammeItem>& items = programme_->items;
  if (op.op == "guest") {
    if (programme_->item(op.itemId) || !programme_->tableTopics) return;
    ProgrammeItem guest;
    guest.id = op.itemId;
    guest.seg = "table_topics";
    guest.role = "TableTopicsSpeaker";
    guest.person = op.name;
    guest.label = "Table Topics";
    guest.p = *programme_->tableTopics;
    guest.range = rangeLabel(guest.p);
    items.push_back(guest);
  } else if (op.op == "move") {
    const auto from = std::find_if(items.begin(), items.end(), [&](const ProgrammeItem& i) { return i.id == op.itemId; });
    if (from == items.end()) return;
    ProgrammeItem moved = *from;
    items.erase(from);
    const auto after = std::find_if(items.begin(), items.end(), [&](const ProgrammeItem& i) { return i.id == op.after; });
    items.insert(after == items.end() ? items.end() : after + 1, moved);
  }
}

bool DeviceCore::record(AgendaOp op) {
  const Programme oldProgramme = *programme_;
  const auto oldOps = ops_;
  const auto oldOutbox = outbox_;
  const int64_t oldSeq = seq_;
  op.meetingId = programme_->meetingId;
  op.seq = ++seq_;
  applyOp(op);
  ops_.push_back(op);
  outbox_.push_back(op);
  if (!saveState()) {
    programme_ = oldProgramme;
    ops_ = oldOps;
    outbox_ = oldOutbox;
    seq_ = oldSeq;
    return false;
  }
  publish(topics_.event, encodeAgendaEvent(op));
  return true;
}

bool DeviceCore::skip(const std::string& itemId) {
  if (!programme_ || !programme_->item(itemId) || !log(itemId).empty() || isSkipped(itemId)) return false;
  return record(AgendaOp{"skip", "", 0, itemId});
}

bool DeviceCore::moveLater(const std::string& itemId) {
  if (!programme_) return false;
  const std::vector<ProgrammeItem>& items = programme_->items;
  for (size_t i = 0; i + 1 < items.size(); ++i)
    if (items[i].id == itemId) return record(AgendaOp{"move", "", 0, itemId, items[i + 1].id});
  return false;
}

std::optional<std::string> DeviceCore::addGuest() {
  if (!programme_ || !programme_->tableTopics) return std::nullopt;
  size_t n = 1;
  for (const ProgrammeItem& item : programme_->items) n += item.role == "TableTopicsSpeaker";
  const std::string itemId = "tt-guest-" + std::to_string(seq_ + 1);
  record(AgendaOp{"guest", "", 0, itemId, "", "Guest " + std::to_string(n)});
  selected_ = itemId;
  return itemId;
}

std::vector<std::string> DeviceCore::resultsLinks() const {
  if (!programme_) return {};
  std::vector<DeviceResult> results;
  for (const ProgrammeItem& item : programme_->items) {
    const auto it = last_.find(item.id);
    if (it != last_.end() && it->second.meetingId == programme_->meetingId) results.push_back(it->second);
  }
  return results.empty() ? std::vector<std::string>{} : tommy::resultsLinks(deps_.site, deps_.id, programme_->meetingId, results);
}

// ---- Before the meeting ------------------------------------------------------------

ConnectionLight DeviceCore::connectionLight() const {
  if (busyItem()) return ConnectionLight::Off;  // nothing else during a speech
  if (receivedAt_ && deps_.clock.nowMs() - *receivedAt_ < kReceivedLightMs) return ConnectionLight::Received;
  return deps_.network.connected() && !programme_ ? ConnectionLight::Waiting : ConnectionLight::Off;
}

std::string DeviceCore::welcome() const {
  if (!programme_) return "";
  size_t speakers = 0;
  for (const ProgrammeItem& item : programme_->items) speakers += item.role == "Speaker";
  return "Good evening · " + programme_->title + " · " + std::to_string(speakers) + (speakers == 1 ? " speaker" : " speakers") + " · Ready";
}

bool DeviceCore::startReadyCheck() {
  if (busyItem()) return false;
  checkStartedAt_ = deps_.clock.nowMs();
  return true;
}

std::vector<std::string> DeviceCore::readyCheckLines() const {
  if (!checkStartedAt_) return {};
  const std::optional<int> battery = deps_.battery ? deps_.battery->percent() : std::nullopt;
  return {
      battery ? "Battery: " + std::to_string(*battery) + " %" : "Battery: mains power",
      deps_.network.connected() ? "Wi-Fi and broker: connected" : "Wi-Fi or broker: not connected",
      programme_ ? "Programme: " + programme_->title + ", rev " + std::to_string(programme_->rev) + ", " +
                       std::to_string(programme_->items.size()) + " items"
                 : "Programme: none yet",
  };
}

bool DeviceCore::startRehearsal(RehearsalPreset preset) {
  if (programme_ || busyItem()) return false;
  rehearsal_ = preset;
  rehearsalItems_ = {rehearsalItem(preset)};
  logs_.erase(kRehearsalId);
  selected_ = kRehearsalId;
  saveState();
  return true;
}

// ---- Commands ------------------------------------------------------------------------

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
    case Command::Kind::AgendaAck:
      outbox_.erase(std::remove_if(outbox_.begin(), outbox_.end(),
                                   [&](const AgendaOp& op) {
                                     return command->meetingId == op.meetingId && command->seq == std::optional<int64_t>(op.seq);
                                   }),
                    outbox_.end());
      break;
    default: return;
  }
  saveState();
}

// ---- Loop ------------------------------------------------------------------------------

void DeviceCore::tick() {
  const int64_t now = deps_.clock.nowMs();
  std::optional<ItemView> focus = busyItem();
  if (!focus)
    for (const ItemView& v : items())
      if (v.item->id == selected_) focus = v;

  if (focus) {
    const ProgrammeItem& item = *focus->item;
    const std::vector<Action>& actions = log(item.id);
    // Cues only while running and only when the signal moves up; a new item starts silently.
    if (cueItem_ != item.id) {
      cueItem_ = item.id;
      cueSignal_ = focus->signal;
    } else if (focus->signal != cueSignal_) {
      if (focus->status == Status::Running && signalRank(focus->signal) > signalRank(cueSignal_)) {
        if (deps_.output) deps_.output->cue(focus->signal);
        if (deps_.haptics) deps_.haptics->pulse(kPulseMs);  // the Timer feels it; the speaker sees only the colour
      }
      cueSignal_ = focus->signal;
    }
    if (publisher_) {
      const bool contest = programme_ && programme_->contest;
      SignalPublisher::Snapshot s;
      s.signal = focus->signal;
      if (!contest && item.person) s.details.person = item.person;  // never a name in contest mode
      s.details.activity = item.label;
      s.details.range = item.range;
      s.details.contest = contest;
      s.details.profile = item.p;
      const int64_t at = actions.empty() ? now : actions.back().at;
      s.clock = ClockState{elapsedAt(replay(actions).state, at), at, focus->status == Status::Running, true};
      s.clockKey = item.id + ":" + std::to_string(actions.size());
      publisher_->update(s);
    }
  }

  if (deps_.lights) {
    const ConnectionLight light = connectionLight();
    if (shownLight_ != light) deps_.lights->setConnectionLight(light);
    shownLight_ = light;
    std::optional<Signal> test;
    if (checkStartedAt_ && !busyItem()) {
      const int64_t step = (now - *checkStartedAt_) / kLedTestStepMs;
      if (step >= 0 && step < 3) test = step == 0 ? Signal::Green : step == 1 ? Signal::Amber : Signal::Red;
    }
    if (testShown_ && shownTest_ != test) deps_.lights->showTest(test);
    if (!testShown_ && test) deps_.lights->showTest(test);
    testShown_ = testShown_ || test.has_value();
    shownTest_ = test;
  }

  if (deps_.display) {
    RearView rear;
    rear.title = programme_ ? programme_->title : rehearsal_ ? "Rehearsal" : "No programme";
    rear.status = deps_.network.connected() ? "Connected" : "Offline";
    rear.pairCode = code_.value_or("");
    rear.pairLink = pairLink().value_or("");
    rear.queued = queue_.size();
    rear.pendingProgramme = pending_.has_value();
    rear.rehearsal = rehearsal_.has_value();
    rear.readyCheck = readyCheckLines();
    const bool nothingTimed = std::all_of(logs_.begin(), logs_.end(), [](const auto& e) { return e.second.empty(); });
    if (programme_ && nothingTimed) rear.welcome = welcome();
    FrontView front;
    if (focus) {
      rear.person = focus->item->person.value_or("");
      rear.label = focus->item->label;
      rear.range = focus->item->range;
      rear.elapsed = formatElapsed(focus->elapsedMs);
      rear.signal = focus->signal;
      rear.timerStatus = focus->status;
      if (focus->status == Status::Running)
        if (const std::optional<NextSignal> next = nextSignal(focus->elapsedMs, focus->item->p)) {
          std::string word = signalWord(next->signal);
          for (size_t i = 1; i < word.size(); ++i) word[i] = static_cast<char>(word[i] - 'A' + 'a');
          rear.hint = word + " in " + formatElapsed(next->inMs + 999);  // rounded up: never "in 0:00" before it shows
        }
      front.signal = focus->signal;
      front.elapsed = rear.elapsed;
      if (!(programme_ && programme_->contest)) front.person = rear.person;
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
      for (JsonVariantConst o : doc["ops"].as<JsonArrayConst>())
        if (const std::optional<AgendaOp> op = parseAgendaEvent(o | "")) ops_.push_back(*op);
      for (JsonVariantConst o : doc["outbox"].as<JsonArrayConst>())
        if (const std::optional<AgendaOp> op = parseAgendaEvent(o | "")) outbox_.push_back(*op);
      for (JsonVariantConst r : doc["last"].as<JsonArrayConst>())
        if (const std::optional<DeviceResult> result = parseDeviceResult(r | "")) last_[result->itemId] = *result;
      if (const std::optional<RehearsalPreset> preset = parsePreset(doc["rehearsal"] | "")) {
        rehearsal_ = preset;
        rehearsalItems_ = {rehearsalItem(*preset)};
      }
    }
  }
  // Programmes were validated when they arrived; the token may have been unpaired since.
  if (const std::optional<std::string> json = deps_.storage.read(kMeetingKey)) {
    ProgrammeCheck check = parseProgramme(*json, tokens_, false);
    if (check.ok()) {
      programme_ = std::move(check.programme);
      for (const AgendaOp& op : ops_) applyOp(op);  // the changes made on Tommy, again
    }
  }
  if (const std::optional<std::string> json = deps_.storage.read(kPendingKey)) {
    ProgrammeCheck check = parseProgramme(*json, tokens_, false);
    if (check.ok()) pending_ = std::move(check.programme);
  }
}

bool DeviceCore::saveState() {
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
  JsonArray ops = doc["ops"].to<JsonArray>();
  for (const AgendaOp& op : ops_) ops.add(encodeAgendaEvent(op));
  JsonArray outbox = doc["outbox"].to<JsonArray>();
  for (const AgendaOp& op : outbox_) outbox.add(encodeAgendaEvent(op));
  JsonArray last = doc["last"].to<JsonArray>();
  for (const auto& entry : last_) last.add(encodeResult(entry.second));
  if (rehearsal_) doc["rehearsal"] = presetName(*rehearsal_);
  std::string out;
  serializeJson(doc, out);
  return deps_.storage.write(kStateKey, out);
}

bool DeviceCore::saveProgrammes() {
  const auto store = [this](const char* key, const std::optional<Programme>& programme) {
    if (programme) return deps_.storage.write(key, programme->json);
    return !deps_.storage.read(key).has_value() || deps_.storage.remove(key);
  };
  return store(kMeetingKey, programme_) && store(kPendingKey, pending_);
}

}  // namespace tommy
