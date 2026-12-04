#pragma once

// The links Tommy shows as QR codes (DEVICE_PROTOCOL.md, "QR codes"), built
// exactly like src/device/qr-links.ts: the pairing link, and the meeting's
// results as compact JSON → deflate-raw → base64url, in numbered parts.

#include <cstdint>
#include <string>
#include <vector>

#include "protocol.h"

namespace tommy {

/** The data part of one results QR code stays under this many characters (readable on Tommy's screen). */
constexpr size_t kQrChunkChars = 200;

std::string pairLink(const std::string& site, const std::string& code, const std::string& deviceId);

/** {"v":1,"i":<device>,"m":<meeting>,"r":[[itemId,seq,clock,signal,[[code,at|gap,ms?,reason?]...]]...]} */
std::string compactResults(const std::string& deviceId, const std::string& meetingId, const std::vector<DeviceResult>& results);
std::vector<std::string> resultsLinks(const std::string& site, const std::string& deviceId, const std::string& meetingId,
                                      const std::vector<DeviceResult>& results);

/** Raw DEFLATE (RFC 1951), one block with the fixed Huffman codes and LZ77 matches. */
std::vector<uint8_t> deflateRaw(const std::string& data);
/** Inflates the fixed-Huffman blocks deflateRaw writes; used by the tests. Empty on error. */
std::string inflateFixed(const std::vector<uint8_t>& data, bool* ok = nullptr);

std::string base64Url(const std::vector<uint8_t>& bytes);
/** FNV-1a, 32 bits, in base 36: groups the parts of one payload (payloadKey on the site). */
std::string payloadKey(const std::string& text);

}  // namespace tommy
