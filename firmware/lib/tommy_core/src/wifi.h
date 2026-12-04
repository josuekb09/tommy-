#pragma once

// Wi-Fi without fuss (PHASE 4, point 2): several saved networks (club room,
// phone hotspot...), joined automatically in order of preference when in
// range; the "Tommy-Setup" portal at first start (no saved network) or on demand.

#include <atomic>
#include <string>
#include <vector>

#include "ports.h"

namespace tommy {

struct WifiNetwork {
  std::string ssid;
  std::string password;
};

class WifiManager {
 public:
  static constexpr const char* kPortalName = "Tommy-Setup";
  static constexpr const char* kKey = "/wifi.json";
  static constexpr size_t kMaxNetworks = 5;

  WifiManager(WifiRadio& radio, Storage& storage) : radio_(radio), storage_(storage) {}

  /** Loads the saved networks; with none, opens the setup portal. Otherwise joins the first one in range. */
  void begin(const std::string& fallbackSsid = "", const std::string& fallbackPassword = "");
  /** Joins the first saved network that is in range, in order of preference. True when connected. */
  bool connectBest();
  /** The portal form: saves the network first in the list, closes the portal and joins. False if it cannot join. */
  bool submitPortal(const std::string& ssid, const std::string& password);
  /** Persist portal credentials now; a background worker can connect without blocking the signal loop. */
  bool stagePortalNetwork(const std::string& ssid, const std::string& password);
  void beginPortalConnection();
  /** Called by that worker. Reopens setup if the saved network cannot be joined. */
  bool connectAfterPortal();
  bool portalConnectPending() const { return portalConnectPending_.load(); }
  void openPortal();
  void forget(const std::string& ssid);

  const std::vector<WifiNetwork>& networks() const { return networks_; }
  bool portalOpen() const { return portal_.load(); }

 private:
  bool save();
  WifiRadio& radio_;
  Storage& storage_;
  std::vector<WifiNetwork> networks_;
  std::atomic<bool> portal_{false};
  std::atomic<bool> portalConnectPending_{false};
};

}  // namespace tommy
