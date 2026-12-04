#include "wifi.h"

#include <ArduinoJson.h>

#include <algorithm>

namespace tommy {

void WifiManager::begin() {
  networks_.clear();
  if (const std::optional<std::string> text = storage_.read(kKey)) {
    JsonDocument doc;
    if (deserializeJson(doc, *text) == DeserializationError::Ok)
      for (JsonVariantConst n : doc["networks"].as<JsonArrayConst>())
        if (n["ssid"].is<const char*>()) networks_.push_back({n["ssid"].as<const char*>(), n["password"] | ""});
  }
  if (networks_.empty()) return openPortal();
  connectBest();
}

bool WifiManager::connectBest() {
  const std::vector<WifiRadio::Seen> seen = radio_.scan();
  for (const WifiNetwork& network : networks_) {
    const bool inRange = std::any_of(seen.begin(), seen.end(), [&](const WifiRadio::Seen& s) { return s.ssid == network.ssid; });
    if (inRange && radio_.join(network.ssid, network.password)) return true;
  }
  return false;
}

void WifiManager::openPortal() {
  portal_ = true;
  radio_.startAccessPoint(kPortalName);
}

bool WifiManager::submitPortal(const std::string& ssid, const std::string& password) {
  if (ssid.empty()) return false;
  networks_.erase(std::remove_if(networks_.begin(), networks_.end(), [&](const WifiNetwork& n) { return n.ssid == ssid; }), networks_.end());
  networks_.insert(networks_.begin(), WifiNetwork{ssid, password});
  if (networks_.size() > kMaxNetworks) networks_.resize(kMaxNetworks);
  save();
  portal_ = false;
  radio_.stopAccessPoint();
  if (connectBest()) return true;
  openPortal();  // wrong password or out of range: the portal stays available
  return false;
}

void WifiManager::forget(const std::string& ssid) {
  networks_.erase(std::remove_if(networks_.begin(), networks_.end(), [&](const WifiNetwork& n) { return n.ssid == ssid; }), networks_.end());
  save();
}

void WifiManager::save() {
  JsonDocument doc;
  JsonArray list = doc["networks"].to<JsonArray>();
  for (const WifiNetwork& n : networks_) {
    JsonObject o = list.add<JsonObject>();
    o["ssid"] = n.ssid;
    o["password"] = n.password;
  }
  std::string out;
  serializeJson(doc, out);
  storage_.write(kKey, out);
}

}  // namespace tommy
