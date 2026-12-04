#pragma once

// Device link protocol v1 (docs/DEVICE_PROTOCOL.md), the device side:
// parsing and validating what the site sends, encoding what the device sends.
// Mirrors the zod schemas of src/device/protocol.ts. Pure: no network, no flash.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "timing.h"

namespace tommy {

constexpr int kProtocolVersion = 1;
constexpr size_t kMaxProgrammeBytes = 16 * 1024;
constexpr size_t kMaxItems = 80;
constexpr size_t kMaxResultActions = 500;

struct ProgrammeItem {
  std::string id;
  std::string seg;
  std::string role;
  std::optional<std::string> person;  // Timer's screen only; never on the front screen in contest mode
  std::string label;
  std::string range;
  Profile p;
};

struct Programme {
  std::string meetingId;
  int64_t rev = 0;
  int64_t sentAt = 0;
  std::string tok;
  std::string title;
  bool contest = false;
  std::vector<ProgrammeItem> items;
  std::optional<Profile> tableTopics;
  /** The JSON as received, kept for /meeting.json. */
  std::string json;
  const ProgrammeItem* item(const std::string& id) const;
};

enum class ErrorCode { BadVersion, BadToken, Invalid, TooBig, StaleRev };
const char* toString(ErrorCode code);

/** Either a valid programme, or the error event to send back (with meetingId and rev when they were readable). */
struct ProgrammeCheck {
  std::optional<Programme> programme;
  ErrorCode code = ErrorCode::Invalid;
  std::string message;
  std::optional<std::string> meetingId;
  std::optional<int64_t> rev;
  bool ok() const { return programme.has_value(); }
};

/**
 * Checks a programme in the order of DEVICE_PROTOCOL.md: JSON, `v`, `tok` among
 * the paired tokens, size, then the schema. With checkToken false (reloading
 * /meeting.json at boot) the token is not checked.
 */
ProgrammeCheck parseProgramme(const std::string& payload, const std::vector<std::string>& tokens, bool checkToken = true);

struct Command {
  enum class Kind { Pair, Unpair, Ping, ResultAck, AgendaAck, Unknown };
  Kind kind = Kind::Unknown;
  std::string tok;
  // pair: val.code, val.token, val.name (absent or not a string: nullopt)
  std::optional<std::string> code, token, name;
  // result_ack: val.meetingId, val.itemId, val.seq; agenda_ack: val.meetingId, val.seq
  // (absent or wrong type: nullopt, which matches nothing)
  std::optional<std::string> meetingId, itemId;
  std::optional<int64_t> seq;
};

/** nullopt when the message is not JSON, not v 1, or has no string `tok`: the device ignores it. */
std::optional<Command> parseCommand(const std::string& payload);

// ---- What the device sends -----------------------------------------------------

struct Topics {
  std::string meeting, cmd, event, result, status;
};
Topics topicsFor(const std::string& deviceId);
std::string pairTopic(const std::string& code);
/** [A-Za-z0-9_-]{1,32} */
bool isValidDeviceId(const std::string& id);

std::string encodeAnnouncement(const std::string& id, const std::string& name, const std::string& fw);
std::string encodeMeetingLoaded(const std::string& meetingId, int64_t rev);
std::string encodeError(ErrorCode code, const std::string& message, const std::optional<std::string>& meetingId,
                        const std::optional<int64_t>& rev);
std::string encodePaired(const std::string& token, bool ok);
std::string encodePong();

struct DeviceResult {
  std::string meetingId;
  std::string itemId;
  std::vector<Action> actions;
  int64_t elapsedMs = 0;
  Signal signalReached = Signal::None;
  int64_t seq = 0;
  bool epochClock = true;  // clock: "epoch" (SNTP time) or "device"
};
std::string encodeResult(const DeviceResult& result);
/** Reads back a result written by encodeResult (the device's own flash). */
std::optional<DeviceResult> parseDeviceResult(const std::string& json);

/** A change made on Tommy (DEVICE_PROTOCOL.md, "Agenda changes"). */
struct AgendaOp {
  std::string op;  // "skip", "move", "guest"
  std::string meetingId;
  int64_t seq = 0;
  std::string itemId;
  std::string after;  // move: the item it now follows
  std::string name;   // guest: "Guest 2"
};
std::string encodeAgendaEvent(const AgendaOp& op);
std::optional<AgendaOp> parseAgendaEvent(const std::string& json);

/** UTF-16 code units, as JavaScript (and zod's max length) count them. */
size_t jsLength(const std::string& utf8);

}  // namespace tommy
