#pragma once

// Wi-Fi without fuss (PHASE 4, point 2): several saved networks (club room,
// phone hotspot...), joined automatically in order of preference when in
// range; the "Tommy-Setup" portal at first start (no saved network) or on demand.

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
  void begin();
  /** Joins the first saved network that is in range, in order of preference. True when connected. */
  bool connectBest();
  /** The portal form: saves the network first in the list, closes the portal and joins. False if it cannot join. */
  bool submitPortal(const std::string& ssid, const std::string& password);
  void openPortal();
  void forget(const std::string& ssid);

  const std::vector<WifiNetwork>& networks() const { return networks_; }
  bool portalOpen() const { return portal_; }

 private:
  void save();
  WifiRadio& radio_;
  Storage& storage_;
  std::vector<WifiNetwork> networks_;
  bool portal_ = false;
};

}  // namespace tommy
