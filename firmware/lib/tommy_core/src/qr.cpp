#include "qr.h"

#include <ArduinoJson.h>

namespace tommy {

namespace {

const uint16_t kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                  31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

constexpr size_t kWindow = 4096;  // enough for a meeting's results; keeps the search cheap on the device

/** Bits are packed from the least significant bit; Huffman codes go most significant bit first (RFC 1951 §3.1.1). */
struct BitWriter {
  std::vector<uint8_t> out;
  uint32_t acc = 0;
  int count = 0;
  void bits(uint32_t value, int n) {
    for (int i = 0; i < n; ++i) {
      acc |= ((value >> i) & 1u) << count;
      if (++count == 8) {
        out.push_back(static_cast<uint8_t>(acc));
        acc = 0;
        count = 0;
      }
    }
  }
  void huffman(uint32_t code, int length) {
    for (int i = length - 1; i >= 0; --i) bits((code >> i) & 1u, 1);
  }
  void flush() {
    if (count) out.push_back(static_cast<uint8_t>(acc));
    acc = 0;
    count = 0;
  }
};

void literalOrLength(BitWriter& w, unsigned symbol) {
  if (symbol <= 143) w.huffman(0x30 + symbol, 8);
  else if (symbol <= 255) w.huffman(0x190 + symbol - 144, 9);
  else if (symbol <= 279) w.huffman(symbol - 256, 7);
  else w.huffman(0xC0 + symbol - 280, 8);
}

struct BitReader {
  const std::vector<uint8_t>& data;
  size_t pos = 0;
  int bit = 0;
  bool bad = false;
  uint32_t bits(int n) {
    uint32_t value = 0;
    for (int i = 0; i < n; ++i) {
      if (pos >= data.size()) {
        bad = true;
        return 0;
      }
      value |= static_cast<uint32_t>((data[pos] >> bit) & 1u) << i;
      if (++bit == 8) {
        bit = 0;
        ++pos;
      }
    }
    return value;
  }
  int symbol() {
    uint32_t code = 0;
    for (int length = 1; length <= 9 && !bad; ++length) {
      code = (code << 1) | bits(1);
      if (length == 7 && code <= 23) return static_cast<int>(256 + code);
      if (length == 8 && code >= 0x30 && code <= 0xBF) return static_cast<int>(code - 0x30);
      if (length == 8 && code >= 0xC0 && code <= 0xC7) return static_cast<int>(280 + code - 0xC0);
      if (length == 9 && code >= 0x190 && code <= 0x1FF) return static_cast<int>(144 + code - 0x190);
    }
    bad = true;
    return -1;
  }
};

const char* actionCode(ActionType type) {
  switch (type) {
    case ActionType::Start: return "s";
    case ActionType::Pause: return "p";
    case ActionType::Resume: return "r";
    case ActionType::Stop: return "t";
    case ActionType::Reset: return "z";
    case ActionType::Offset: return "o";
    case ActionType::Edit: return "e";
    case ActionType::Undo: return "u";
  }
  return "s";
}

const char* signalCode(Signal signal) {
  switch (signal) {
    case Signal::None: return "n";
    case Signal::Green: return "g";
    case Signal::Amber: return "a";
    case Signal::Red: return "r";
    case Signal::Overtime: return "o";
    case Signal::Disqualified: return "d";
  }
  return "n";
}

}  // namespace

std::vector<uint8_t> deflateRaw(const std::string& text) {
  const auto* data = reinterpret_cast<const uint8_t*>(text.data());
  const size_t n = text.size();
  BitWriter w;
  w.bits(1, 1);  // BFINAL
  w.bits(1, 2);  // BTYPE = 01, fixed Huffman codes
  for (size_t i = 0; i < n;) {
    size_t bestLength = 0, bestDistance = 0;
    const size_t start = i > kWindow ? i - kWindow : 0;
    for (size_t j = i; j-- > start;) {
      size_t length = 0;
      while (length < 258 && i + length < n && data[j + length] == data[i + length]) ++length;
      if (length > bestLength) {
        bestLength = length;
        bestDistance = i - j;
        if (length == 258) break;
      }
    }
    if (bestLength >= 3) {
      unsigned code = 28;
      while (kLengthBase[code] > bestLength) --code;
      literalOrLength(w, 257 + code);
      w.bits(static_cast<uint32_t>(bestLength - kLengthBase[code]), kLengthExtra[code]);
      unsigned dcode = 29;
      while (kDistBase[dcode] > bestDistance) --dcode;
      w.huffman(dcode, 5);
      w.bits(static_cast<uint32_t>(bestDistance - kDistBase[dcode]), kDistExtra[dcode]);
      i += bestLength;
    } else {
      literalOrLength(w, data[i]);
      ++i;
    }
  }
  literalOrLength(w, 256);  // end of block
  w.flush();
  return w.out;
}

std::string inflateFixed(const std::vector<uint8_t>& data, bool* ok) {
  BitReader r{data};
  std::string out;
  bool last = false;
  while (!last && !r.bad) {
    last = r.bits(1) == 1;
    if (r.bits(2) != 1) {
      r.bad = true;
      break;
    }
    for (;;) {
      const int symbol = r.symbol();
      if (r.bad || symbol == 256) break;
      if (symbol < 256) {
        out.push_back(static_cast<char>(symbol));
        continue;
      }
      const int code = symbol - 257;
      if (code > 28) {
        r.bad = true;
        break;
      }
      const size_t length = kLengthBase[code] + r.bits(kLengthExtra[code]);
      uint32_t dcode = 0;
      for (int b = 0; b < 5; ++b) dcode = (dcode << 1) | r.bits(1);
      if (dcode > 29) {
        r.bad = true;
        break;
      }
      const size_t distance = kDistBase[dcode] + r.bits(kDistExtra[dcode]);
      if (distance > out.size()) {
        r.bad = true;
        break;
      }
      for (size_t k = 0; k < length; ++k) out.push_back(out[out.size() - distance]);
    }
  }
  if (ok) *ok = !r.bad;
  return r.bad ? std::string() : out;
}

std::string base64Url(const std::vector<uint8_t>& bytes) {
  static const char* alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  size_t i = 0;
  for (; i + 2 < bytes.size(); i += 3) {
    const uint32_t v = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
    out += alphabet[(v >> 6) & 63];
    out += alphabet[v & 63];
  }
  if (bytes.size() - i == 1) {
    const uint32_t v = bytes[i] << 16;
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
  } else if (bytes.size() - i == 2) {
    const uint32_t v = (bytes[i] << 16) | (bytes[i + 1] << 8);
    out += alphabet[(v >> 18) & 63];
    out += alphabet[(v >> 12) & 63];
    out += alphabet[(v >> 6) & 63];
  }
  return out;
}

std::string payloadKey(const std::string& text) {
  uint32_t hash = 0x811c9dc5u;
  for (unsigned char c : text) hash = (hash ^ c) * 0x01000193u;
  if (!hash) return "0";
  std::string out;
  while (hash) {
    out.insert(out.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[hash % 36]);
    hash /= 36;
  }
  return out;
}

std::string pairLink(const std::string& site, const std::string& code, const std::string& deviceId) {
  return site + "/#/pair?code=" + code + "&id=" + deviceId;  // ids are [A-Za-z0-9_-]: nothing to escape
}

std::string compactResults(const std::string& deviceId, const std::string& meetingId, const std::vector<DeviceResult>& results) {
  JsonDocument doc;
  doc["v"] = kProtocolVersion;
  doc["i"] = deviceId;
  doc["m"] = meetingId;
  JsonArray list = doc["r"].to<JsonArray>();
  for (const DeviceResult& result : results) {
    JsonArray r = list.add<JsonArray>();
    r.add(result.itemId);
    r.add(result.seq);
    r.add(result.epochClock ? 1 : 0);
    r.add(signalCode(result.signalReached));
    JsonArray actions = r.add<JsonArray>();
    for (size_t i = 0; i < result.actions.size(); ++i) {
      const Action& a = result.actions[i];
      JsonArray entry = actions.add<JsonArray>();
      entry.add(actionCode(a.type));
      entry.add(i == 0 ? a.at : a.at - result.actions[i - 1].at);
      if (a.type == ActionType::Offset || a.type == ActionType::Edit) entry.add(a.ms);
      if (a.type == ActionType::Edit) entry.add(a.reason);
    }
  }
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::vector<std::string> resultsLinks(const std::string& site, const std::string& deviceId, const std::string& meetingId,
                                      const std::vector<DeviceResult>& results) {
  const std::string data = base64Url(deflateRaw(compactResults(deviceId, meetingId, results)));
  const std::string key = payloadKey(data);
  const size_t count = (data.size() + kQrChunkChars - 1) / kQrChunkChars;
  std::vector<std::string> links;
  for (size_t i = 0; i < count; ++i)
    links.push_back(site + "/#/import?d=" + data.substr(i * kQrChunkChars, kQrChunkChars) + "&p=" + std::to_string(i + 1) + "-" +
                    std::to_string(count) + "&k=" + key);
  return links;
}

}  // namespace tommy
