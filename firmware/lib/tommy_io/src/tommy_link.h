// tommy_link.h - the link between the screen board (tablet, master) and the I/O board.
// From the friend's firmware v0.3 (Tommy_IO/tommy_link.h). One copy, in firmware/lib/tommy_io, used by both
// boards (firmware/ and firmware/io-board/); tested by firmware/test/test_io.
// Tommy change: sig 6 and 7 for the connection light (phase 4), shown on the panel only, never on the lamps
// or the wires.
//
// One text line each way, NMEA-style XOR checksum. The SAME lines travel on three paths
// (fastest first; the I/O board answers on the path the line came in on):
//   1. ESP-NOW : direct radio between the two ESP32s, a packet every 100 ms, ~2-5 ms, no router
//                or internet needed. Packet = "TMY1|<deviceId>|<line>" (linkNowWrap below).
//   2. MQTT    : tommy/<id>/io/down and io/up through the broker, only while ESP-NOW is silent.
//   3. Wires   : not lines - the colour as 2 bits + a heartbeat on the tablet's isolated outputs
//                (linkWireCode below), so the light still follows the timer if both radios fail.
// (v0.2 sent these lines over RS485 at 115200 8N1; the 7C tablet has no RS485 port.)
// Lines:
//   screen -> IO, every 100 ms:
//     $S,<sig>,<bright>,<actId>,<kind>,<a1>,<a2>,<a3>,<a4>,<rec>*HH\n
//   IO -> screen, straight after each valid $S line:
//     $R,<ackId>,<temp_x10>,<hum_x10>,<fan>,<level>,<flags>,<recSec>,<keyId>,<key>*HH\n
// keyId/key : remote-control key on the I/O board. keyId goes up by one per press and is repeated
//          in every line, so the tablet acts once per new keyId (a lost line loses nothing).
// sig    : 0 none, 1 green, 2 yellow, 3 red, 4 overtime, 5 over limit (tommy::Signal values),
//          6 waiting for the programme (blue breathing), 7 programme received (white). 6 and 7 never mean a
//          speech signal: the lamps and the wires stay dark.
// bright : light panel brightness 0..80 (the IO board applies its own thermal cap on top)
// action : one-shot sound, resent with the same actId until the IO board acks it.
//          actId 0 = no action. kind: 'B' beeps(count,hz,onMs,offMs)  'C' chime(hzA,hzB)
//          'K' key click  'T' self test
// rec    : the recording that should be running now: a file name, or '-' for none. It is
//          STATE repeated in every line (not a one-shot), so a lost line cannot lose a Start
//          or a Stop, and a rebooted I/O board simply catches up.
// temp/hum : DHT22 x10 (e.g. 312 = 31.2 C), -999 when there is no valid reading
// level  : tommy::ThermLevel (0 ok, 1 warm, 2 hot, 3 critical, 4 sensor fail)
// flags  : bit0 SD card ok, bit1 recording, bit2 DHT22 ok
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace tommy {

static const uint32_t LINK_BAUD = 115200;
static const uint32_t LINK_PERIOD_MS = 100;     // screen board sends this often
static const uint32_t LINK_TIMEOUT_MS = 3000;   // either side: no valid line this long = link lost
static const uint8_t LINK_SIG_WAITING = 6, LINK_SIG_RECEIVED = 7, LINK_SIG_MAX = 7;

struct LinkDown {          // screen -> IO
  uint8_t sig = 0, bright = 0;
  uint16_t actId = 0;
  char kind = '-';
  int32_t a[4] = {0, 0, 0, 0};
  char name[40] = "-";
};
struct LinkUp {            // IO -> screen
  uint16_t ackId = 0;
  int16_t tempX10 = -999, humX10 = -999;
  uint8_t fan = 0, level = 0, flags = 0;
  uint16_t recSec = 0;
  uint16_t keyId = 0;      // counts remote-control presses on the I/O board (IR remote)
  char key = 0;            // the last one: 'S' start/pause, 'N' next, 'R' reset, 'X' stop; 0 none
};

inline uint8_t linkChecksum(const char* s, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; i++) c ^= (uint8_t)s[i];
  return c;
}

// Wraps "<body>" as "$<body>*HH\n". Returns the length, 0 if it did not fit.
inline size_t linkWrap(char* out, size_t cap, const char* body) {
  size_t n = strlen(body);
  if (n + 6 > cap) return 0;
  out[0] = '$';
  memcpy(out + 1, body, n);
  snprintf(out + 1 + n, cap - 1 - n, "*%02X\n", linkChecksum(body, n));
  return n + 5;
}

// Checks "$<body>*HH" (trailing \r\n already removed) and copies <body> out.
inline bool linkUnwrap(const char* line, char* body, size_t cap) {
  size_t n = strlen(line);
  if (n < 5 || line[0] != '$' || line[n - 3] != '*') return false;
  size_t bn = n - 4;
  if (bn + 1 > cap) return false;
  char hex[3] = {line[n - 2], line[n - 1], 0};
  char* end = nullptr;
  long ck = strtol(hex, &end, 16);
  if (!end || *end) return false;
  if ((uint8_t)ck != linkChecksum(line + 1, bn)) return false;
  memcpy(body, line + 1, bn);
  body[bn] = 0;
  return true;
}

// Splits a body on commas in place. Returns the number of fields.
inline int linkSplit(char* body, char** f, int maxF) {
  int k = 0;
  char* p = body;
  while (k < maxF) {
    f[k++] = p;
    char* c = strchr(p, ',');
    if (!c) break;
    *c = 0;
    p = c + 1;
  }
  return k;
}

inline size_t linkEncodeDown(const LinkDown& d, char* out, size_t cap) {
  char name[40];
  size_t j = 0;    // the name must not contain the separators
  for (const char* s = d.name; *s && j < sizeof name - 1; s++)
    name[j++] = (*s == ',' || *s == '*' || *s == '$' || *s == '\n' || *s == '\r') ? '_' : *s;
  name[j] = 0;
  if (!j) { name[0] = '-'; name[1] = 0; }
  char body[128];
  snprintf(body, sizeof body, "S,%u,%u,%u,%c,%ld,%ld,%ld,%ld,%s", d.sig, d.bright, d.actId,
           d.kind ? d.kind : '-', (long)d.a[0], (long)d.a[1], (long)d.a[2], (long)d.a[3], name);
  return linkWrap(out, cap, body);
}

inline bool linkDecodeDown(const char* line, LinkDown& d) {
  char body[128];
  if (!linkUnwrap(line, body, sizeof body)) return false;
  char* f[10];   // S, sig, bright, actId, kind, a0..a3, name
  if (linkSplit(body, f, 10) != 10 || strcmp(f[0], "S")) return false;
  d.sig = (uint8_t)atoi(f[1]);
  d.bright = (uint8_t)atoi(f[2]);
  d.actId = (uint16_t)atoi(f[3]);
  d.kind = f[4][0];
  for (int i = 0; i < 4; i++) d.a[i] = atol(f[5 + i]);
  strncpy(d.name, f[9], sizeof d.name - 1);
  d.name[sizeof d.name - 1] = 0;
  return d.sig <= LINK_SIG_MAX;
}

inline size_t linkEncodeUp(const LinkUp& u, char* out, size_t cap) {
  char body[96];
  snprintf(body, sizeof body, "R,%u,%d,%d,%u,%u,%u,%u,%u,%c", u.ackId, u.tempX10, u.humX10, u.fan, u.level,
           u.flags, u.recSec, u.keyId, u.key ? u.key : '-');
  return linkWrap(out, cap, body);
}

// Accepts the v0.3 line (10 fields) and the older v0.2 line without a key (8 fields).
inline bool linkDecodeUp(const char* line, LinkUp& u) {
  char body[96];
  if (!linkUnwrap(line, body, sizeof body)) return false;
  char* f[10];
  int nf = linkSplit(body, f, 10);
  if ((nf != 8 && nf != 10) || strcmp(f[0], "R")) return false;
  u.keyId = nf == 10 ? (uint16_t)atoi(f[8]) : 0;
  u.key = nf == 10 && f[9][0] != '-' ? f[9][0] : 0;
  u.ackId = (uint16_t)atoi(f[1]);
  u.tempX10 = (int16_t)atoi(f[2]);
  u.humX10 = (int16_t)atoi(f[3]);
  u.fan = (uint8_t)atoi(f[4]);
  u.level = (uint8_t)atoi(f[5]);
  u.flags = (uint8_t)atoi(f[6]);
  u.recSec = (uint16_t)atoi(f[7]);
  return u.level <= 4;
}

// Line reader: feed bytes one at a time; returns true when a full line is in buf.
struct LineReader {
  char buf[160];
  size_t n = 0;
  bool overflow = false;
  bool feed(char c) {
    if (c == '\r') return false;
    if (c == '\n') {
      bool ok = !overflow && n > 0;
      buf[ok ? n : 0] = 0;
      n = 0; overflow = false;
      return ok;
    }
    if (c == '$') { n = 0; overflow = false; }   // a new frame always restarts the buffer
    if (n < sizeof buf - 1) buf[n++] = c; else overflow = true;
    return false;
  }
};

// ---------- ESP-NOW packets ----------
// The device id keeps two Tommys in one room apart. ESP-NOW packets carry at most 250 bytes.
static const char LINK_NOW_TAG[] = "TMY1|";
inline size_t linkNowWrap(const char* id, const char* line, char* out, size_t cap) {
  size_t n = strlen(line);
  while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;          // the packet needs no newline
  int k = snprintf(out, cap, "%s%s|%.*s", LINK_NOW_TAG, id, (int)n, line);
  return (k > 0 && (size_t)k < cap && k <= 250) ? (size_t)k : 0;
}
// Copies the line out of a packet meant for this device id. False for any other packet.
inline bool linkNowUnwrap(const uint8_t* data, size_t len, const char* id, char* line, size_t cap) {
  if (!data || len == 0 || len > 250) return false;
  char buf[251];
  memcpy(buf, data, len); buf[len] = 0;
  size_t tl = strlen(LINK_NOW_TAG), il = strlen(id);
  if (strncmp(buf, LINK_NOW_TAG, tl) || strncmp(buf + tl, id, il) || buf[tl + il] != '|') return false;
  const char* l = buf + tl + il + 1;
  size_t n = strlen(l);
  while (n && (l[n - 1] == '\n' || l[n - 1] == '\r')) n--;
  if (!n || n + 1 > cap) return false;
  memcpy(line, l, n); line[n] = 0;
  return true;
}

// ---------- spoken text, tablet -> I/O board: "$V,<sayId>,<text>*HH" ----------
// Sent by ESP-NOW (works with no internet: the I/O board then speaks from its recorded voice pack). The I/O board
// says each sayId once, so the tablet may send a line twice. Longer text goes by MQTT io/cmd {"cmd":"say"}.
static const size_t LINK_SAY_MAX = 180;
inline size_t linkEncodeSay(uint16_t id, const char* text, char* out, size_t cap) {
  char body[200];
  int k = snprintf(body, sizeof body, "V,%u,", id);
  size_t j = (size_t)k;
  for (const char* s = text; *s && j < sizeof body - 1 && j < (size_t)k + LINK_SAY_MAX; s++)
    body[j++] = (*s == '*' || *s == '$' || *s == '\n' || *s == '\r') ? ' ' : *s;
  body[j] = 0;
  return linkWrap(out, cap, body);
}
inline bool linkDecodeSay(const char* line, uint16_t& id, char* text, size_t cap) {
  char body[220];
  if (!cap || !linkUnwrap(line, body, sizeof body) || body[0] != 'V' || body[1] != ',') return false;
  char* c = strchr(body + 2, ',');
  if (!c) return false;
  *c = 0;
  id = (uint16_t)atoi(body + 2);
  strncpy(text, c + 1, cap - 1);
  text[cap - 1] = 0;
  return text[0] != 0;
}

// ---------- wired backup ----------
// Tablet EXIO8 = bit0, EXIO9 = bit1: 0 dark, 1 green, 2 amber, 3 red.
// On the I/O board (Tommy_IO.ino v0.3, the reference): EXIO8 -> GPIO34, EXIO9 -> GPIO36, EXIO10 -> GPIO12.
// (The tablet's old io_link.h said GPIO26/14/4: wrong for v0.3, see firmware/BENCH.md.) Overtime and over-limit
// blink red on the wires themselves, so the I/O board needs no clock for it.
// Tablet EXIO10 toggles every 250 ms: no edge for 1 s means the tablet is gone -> dark.
static const uint32_t LINK_WIRE_BEAT_MS = 250, LINK_WIRE_TIMEOUT_MS = 1000;
inline uint8_t linkWireCode(uint8_t sig, uint32_t nowMs) {
  if (sig >= 1 && sig <= 3) return sig;
  if (sig == 4 || sig == 5) return ((nowMs / 400) % 2) ? 0 : 3;
  return 0;
}
// The signal the I/O board shows for a wire code (the blinking already happens on the wires).
inline uint8_t linkWireSig(uint8_t code) { return code & 3; }

}  // namespace tommy
