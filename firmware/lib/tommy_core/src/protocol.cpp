#include "protocol.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cmath>

namespace tommy {

namespace {

const char* const kSegments[] = {"opening", "prepared_speeches", "table_topics", "evaluations", "reports", "other"};
const char* const kRoles[] = {"Toastmaster",        "GeneralEvaluator",     "TableTopicsMaster", "Speaker",   "EvaluatorBrief",
                              "Evaluator",          "TableTopicsSpeaker",   "TableTopicsEvaluator", "Timer", "AhCounter",
                              "Grammarian",         "SergeantAtArms",       "President",         "Other"};

template <size_t N>
bool oneOf(const char* value, const char* const (&list)[N]) {
  for (const char* entry : list)
    if (std::string(value) == entry) return true;
  return false;
}

/** A JavaScript integer: a JSON integer, or a float with no fraction (Number.isInteger). */
std::optional<int64_t> jsInteger(JsonVariantConst v) {
  if (v.is<int64_t>()) return v.as<int64_t>();
  if (v.is<double>()) {
    const double d = v.as<double>();
    if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) <= 9007199254740991.0) return static_cast<int64_t>(d);
  }
  return std::nullopt;
}

/** Collects the first schema problem, like zod's first issue. */
struct Checker {
  std::string problem;

  bool fail(const std::string& path, const std::string& what) {
    if (problem.empty()) problem = path + ": " + what;
    return false;
  }

  bool string(JsonVariantConst v, const std::string& path, size_t min, size_t max, std::string& out) {
    if (!v.is<const char*>()) return fail(path, "expected a string");
    out = v.as<const char*>();
    const size_t length = jsLength(out);
    if (length < min) return fail(path, "too short");
    if (length > max) return fail(path, "too long");
    return true;
  }

  bool integer(JsonVariantConst v, const std::string& path, int64_t min, int64_t max, int64_t& out) {
    const std::optional<int64_t> n = jsInteger(v);
    if (!n) return fail(path, "expected a whole number");
    if (*n < min || *n > max) return fail(path, "out of range");
    out = *n;
    return true;
  }

  bool boolean(JsonVariantConst v, const std::string& path, bool& out) {
    if (!v.is<bool>()) return fail(path, "expected true or false");
    out = v.as<bool>();
    return true;
  }

  bool seconds(JsonVariantConst v, const std::string& path, int32_t& out) {
    int64_t n = 0;
    if (!integer(v, path, 0, 24 * 3600, n)) return false;
    out = static_cast<int32_t>(n);
    return true;
  }

  /** shortProfileSchema: short keys, optional fields only when they differ from the default. */
  bool profile(JsonVariantConst v, const std::string& path, Profile& p) {
    if (!v.is<JsonObjectConst>()) return fail(path, "expected an object");
    if (!seconds(v["green"], path + ".green", p.green) || !seconds(v["amber"], path + ".amber", p.amber) ||
        !seconds(v["red"], path + ".red", p.red) || !seconds(v["grace"], path + ".grace", p.graceSeconds) ||
        !boolean(v["dq"], path + ".dq", p.disqualifyEnabled))
      return false;
    if (present(v, "graceUnder")) {
      int32_t under = 0;
      if (!seconds(v["graceUnder"], path + ".graceUnder", under)) return false;
      p.graceUnderSeconds = under;
    }
    if (present(v, "redOnly")) {
      if (!(v["redOnly"].is<bool>() && v["redOnly"].as<bool>())) return fail(path + ".redOnly", "expected true");
      p.redOnly = true;
    }
    if (present(v, "redAt")) {
      const char* s = v["redAt"].is<const char*>() ? v["redAt"].as<const char*>() : nullptr;
      if (!s || (std::string(s) != "reach" && std::string(s) != "exceed")) return fail(path + ".redAt", "expected reach or exceed");
      p.redAtExceed = std::string(s) == "exceed";
    }
    if (present(v, "overtime")) {
      const char* s = v["overtime"].is<const char*>() ? v["overtime"].as<const char*>() : nullptr;
      if (!s || (std::string(s) != "afterGrace" && std::string(s) != "never"))
        return fail(path + ".overtime", "expected afterGrace or never");
      p.overtimeNever = std::string(s) == "never";
    }
    return true;
  }

  /** An optional key: absent or null both count as "not given". */
  static bool present(JsonVariantConst object, const char* key) { return !object[key].isNull(); }
};

std::optional<std::string> optionalString(JsonVariantConst v) {
  if (v.is<const char*>()) return std::string(v.as<const char*>());
  return std::nullopt;
}

}  // namespace

const ProgrammeItem* Programme::item(const std::string& id) const {
  for (const ProgrammeItem& entry : items)
    if (entry.id == id) return &entry;
  return nullptr;
}

const char* toString(ErrorCode code) {
  switch (code) {
    case ErrorCode::BadVersion: return "bad_version";
    case ErrorCode::BadToken: return "bad_token";
    case ErrorCode::Invalid: return "invalid";
    case ErrorCode::TooBig: return "too_big";
    case ErrorCode::StaleRev: return "stale_rev";
  }
  return "invalid";
}

size_t jsLength(const std::string& utf8) {
  size_t units = 0;
  for (size_t i = 0; i < utf8.size();) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    const size_t n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
    units += n == 4 ? 2 : 1;  // characters outside the BMP are surrogate pairs in JavaScript
    i += n;
  }
  return units;
}

ProgrammeCheck parseProgramme(const std::string& payload, const std::vector<std::string>& tokens, bool checkToken) {
  ProgrammeCheck check;
  JsonDocument doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok || !doc.is<JsonObjectConst>()) {
    check.code = ErrorCode::Invalid;
    check.message = "Not JSON";
    return check;
  }
  JsonObjectConst raw = doc.as<JsonObjectConst>();
  if (raw["meetingId"].is<const char*>()) check.meetingId = std::string(raw["meetingId"].as<const char*>());
  if (const std::optional<int64_t> rev = jsInteger(raw["rev"])) check.rev = rev;

  if (jsInteger(raw["v"]) != std::optional<int64_t>(kProtocolVersion)) {
    check.code = ErrorCode::BadVersion;
    return check;
  }
  if (checkToken) {
    const std::optional<std::string> tok = optionalString(raw["tok"]);
    if (!tok || std::find(tokens.begin(), tokens.end(), *tok) == tokens.end()) {
      check.code = ErrorCode::BadToken;
      return check;
    }
  }
  if (payload.size() > kMaxProgrammeBytes) {
    check.code = ErrorCode::TooBig;
    return check;
  }

  Checker c;
  Programme p;
  const auto invalid = [&]() {
    check.code = ErrorCode::Invalid;
    check.message = c.problem;
    return check;
  };
  if (!raw["type"].is<const char*>() || std::string(raw["type"].as<const char*>()) != "meeting") {
    c.fail("type", "expected \"meeting\"");
    return invalid();
  }
  if (!c.string(raw["meetingId"], "meetingId", 1, 64, p.meetingId) || !c.integer(raw["rev"], "rev", 1, INT64_MAX, p.rev) ||
      !c.integer(raw["sentAt"], "sentAt", INT64_MIN, INT64_MAX, p.sentAt) || !c.string(raw["tok"], "tok", 12, 39, p.tok) ||
      !c.string(raw["title"], "title", 0, 80, p.title) || !c.boolean(raw["contest"], "contest", p.contest))
    return invalid();
  if (!raw["items"].is<JsonArrayConst>()) {
    c.fail("items", "expected a list");
    return invalid();
  }
  JsonArrayConst items = raw["items"].as<JsonArrayConst>();
  if (items.size() > kMaxItems) {
    c.fail("items", "too many items");
    return invalid();
  }
  size_t index = 0;
  for (JsonVariantConst entry : items) {
    const std::string path = "items[" + std::to_string(index++) + "]";
    if (!entry.is<JsonObjectConst>()) {
      c.fail(path, "expected an object");
      return invalid();
    }
    ProgrammeItem item;
    if (!c.string(entry["id"], path + ".id", 1, 64, item.id)) return invalid();
    if (!entry["seg"].is<const char*>() || !oneOf(entry["seg"].as<const char*>(), kSegments)) {
      c.fail(path + ".seg", "unknown segment");
      return invalid();
    }
    item.seg = entry["seg"].as<const char*>();
    if (!entry["role"].is<const char*>() || !oneOf(entry["role"].as<const char*>(), kRoles)) {
      c.fail(path + ".role", "unknown role");
      return invalid();
    }
    item.role = entry["role"].as<const char*>();
    if (Checker::present(entry, "person")) {
      std::string person;
      if (!c.string(entry["person"], path + ".person", 0, 80, person)) return invalid();
      item.person = person;
    }
    if (!c.string(entry["label"], path + ".label", 0, 60, item.label) || !c.string(entry["range"], path + ".range", 0, 40, item.range) ||
        !c.profile(entry["p"], path + ".p", item.p))
      return invalid();
    p.items.push_back(std::move(item));
  }
  if (Checker::present(raw, "tableTopics")) {
    JsonVariantConst tt = raw["tableTopics"];
    if (!tt.is<JsonObjectConst>()) {
      c.fail("tableTopics", "expected an object");
      return invalid();
    }
    Profile profile;
    if (!c.profile(tt["p"], "tableTopics.p", profile)) return invalid();
    p.tableTopics = profile;
  }
  p.json = payload;
  check.programme = std::move(p);
  return check;
}

std::optional<Command> parseCommand(const std::string& payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok || !doc.is<JsonObjectConst>()) return std::nullopt;
  JsonObjectConst m = doc.as<JsonObjectConst>();
  if (jsInteger(m["v"]) != std::optional<int64_t>(kProtocolVersion) || !m["tok"].is<const char*>()) return std::nullopt;
  Command command;
  command.tok = m["tok"].as<const char*>();
  const std::string cmd = m["cmd"].is<const char*>() ? m["cmd"].as<const char*>() : "";
  JsonVariantConst val = m["val"];
  if (cmd == "pair") {
    command.kind = Command::Kind::Pair;
    command.code = optionalString(val["code"]);
    command.token = optionalString(val["token"]);
    command.name = optionalString(val["name"]);
  } else if (cmd == "unpair") {
    command.kind = Command::Kind::Unpair;
  } else if (cmd == "ping") {
    command.kind = Command::Kind::Ping;
  } else if (cmd == "agenda_ack") {
    command.kind = Command::Kind::AgendaAck;
    command.meetingId = optionalString(val["meetingId"]);
    command.seq = jsInteger(val["seq"]);
  } else if (cmd == "result_ack") {
    command.kind = Command::Kind::ResultAck;
    command.meetingId = optionalString(val["meetingId"]);
    command.itemId = optionalString(val["itemId"]);
    command.seq = jsInteger(val["seq"]);
  }
  return command;
}

Topics topicsFor(const std::string& id) {
  const std::string base = "tommy/" + id + "/";
  return Topics{base + "meeting", base + "cmd", base + "event", base + "result", base + "status"};
}

std::string pairTopic(const std::string& code) { return "tommy/pair/" + code; }

bool isValidDeviceId(const std::string& id) {
  if (id.empty() || id.size() > 32) return false;
  return std::all_of(id.begin(), id.end(), [](char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
  });
}

namespace {
std::string serialize(const JsonDocument& doc) {
  std::string out;
  serializeJson(doc, out);
  return out;
}
}  // namespace

std::string encodeAnnouncement(const std::string& id, const std::string& name, const std::string& fw) {
  JsonDocument doc;
  doc["id"] = id;
  doc["name"] = name;
  doc["fw"] = fw;
  return serialize(doc);
}

std::string encodeMeetingLoaded(const std::string& meetingId, int64_t rev) {
  JsonDocument doc;
  doc["ev"] = "meeting_loaded";
  doc["meetingId"] = meetingId;
  doc["rev"] = rev;
  return serialize(doc);
}

std::string encodeError(ErrorCode code, const std::string& message, const std::optional<std::string>& meetingId,
                        const std::optional<int64_t>& rev) {
  JsonDocument doc;
  doc["ev"] = "error";
  doc["code"] = toString(code);
  if (!message.empty()) doc["message"] = message;
  if (meetingId) doc["meetingId"] = *meetingId;
  if (rev) doc["rev"] = *rev;
  return serialize(doc);
}

std::string encodePaired(const std::string& token, bool ok) {
  JsonDocument doc;
  doc["ev"] = ok ? "paired" : "pairFailed";
  doc["token"] = token;
  return serialize(doc);
}

std::string encodePong() { return "{\"ev\":\"pong\"}"; }

std::string encodeResult(const DeviceResult& r) {
  JsonDocument doc;
  doc["v"] = kProtocolVersion;
  doc["type"] = "result";
  doc["meetingId"] = r.meetingId;
  doc["itemId"] = r.itemId;
  JsonArray actions = doc["actions"].to<JsonArray>();
  for (const Action& a : r.actions) {
    JsonObject o = actions.add<JsonObject>();
    o["type"] = toString(a.type);
    o["at"] = a.at;
    if (a.type == ActionType::Offset || a.type == ActionType::Edit) o["ms"] = a.ms;
    if (a.type == ActionType::Edit) o["reason"] = a.reason;
  }
  doc["elapsedMs"] = r.elapsedMs;
  doc["signalReached"] = toString(r.signalReached);
  doc["seq"] = r.seq;
  doc["clock"] = r.epochClock ? "epoch" : "device";
  return serialize(doc);
}

std::optional<DeviceResult> parseDeviceResult(const std::string& json) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return std::nullopt;
  DeviceResult r;
  r.meetingId = doc["meetingId"] | "";
  r.itemId = doc["itemId"] | "";
  for (JsonVariantConst a : doc["actions"].as<JsonArrayConst>()) {
    const std::optional<ActionType> type = parseActionType(a["type"] | "");
    if (!type) return std::nullopt;
    r.actions.push_back(Action{*type, a["at"] | int64_t{0}, a["ms"] | int64_t{0}, a["reason"] | ""});
  }
  r.elapsedMs = doc["elapsedMs"] | int64_t{0};
  r.signalReached = parseSignal(doc["signalReached"] | "none").value_or(Signal::None);
  r.seq = doc["seq"] | int64_t{0};
  r.epochClock = std::string(doc["clock"] | "epoch") != "device";
  if (r.itemId.empty() || r.actions.empty()) return std::nullopt;
  return r;
}

std::string encodeAgendaEvent(const AgendaOp& op) {
  JsonDocument doc;
  doc["ev"] = "agenda";
  doc["meetingId"] = op.meetingId;
  doc["seq"] = op.seq;
  doc["op"] = op.op;
  doc["itemId"] = op.itemId;
  if (op.op == "move") doc["after"] = op.after;
  if (op.op == "guest") doc["name"] = op.name;
  return serialize(doc);
}

std::optional<AgendaOp> parseAgendaEvent(const std::string& json) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok) return std::nullopt;
  AgendaOp op{doc["op"] | "", doc["meetingId"] | "", doc["seq"] | int64_t{0}, doc["itemId"] | "", doc["after"] | "", doc["name"] | ""};
  if (op.op.empty() || op.itemId.empty()) return std::nullopt;
  return op;
}

}  // namespace tommy
