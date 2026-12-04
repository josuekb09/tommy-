#pragma once

// A broker, the site's connection, and a Tommy with its flash and every port faked.

#include <unity.h>

#include <memory>
#include <string>

#include "device_core.h"
#include "fakes.h"
#include "repo_file.h"

namespace tommy {

const std::string kToken = "fixture-token-0123456789abcdef";
const int64_t kT0 = 1760000000000;

inline std::string replaced(std::string text, const std::string& from, const std::string& to) {
  const size_t at = text.find(from);
  TEST_ASSERT_TRUE_MESSAGE(at != std::string::npos, from.c_str());
  return text.replace(at, from.size(), to);
}

inline std::string fixtureProgramme(const char* name, int rev = 1) {
  const std::string text = readRepoFile(std::string("firmware/test/fixtures/programme-") + name + ".json");
  TEST_ASSERT_FALSE_MESSAGE(text.empty(), "fixture file not found");
  return rev == 1 ? text : replaced(text, "\"rev\":1", "\"rev\":" + std::to_string(rev));
}

inline std::string command(const std::string& cmd, const std::string& val = "", const std::string& tok = kToken) {
  return "{\"v\":1,\"cmd\":\"" + cmd + "\"" + (val.empty() ? "" : ",\"val\":" + val) + ",\"tok\":\"" + tok + "\"}";
}

struct World {
  FakeBroker broker;
  FakeNetwork site{broker};
  FakeNetwork net{broker};
  FakeStorage flash;
  FakeClock clock;
  FakeSignalOutput output;
  FakeDisplay display;
  FakeLights lights;
  FakeHaptics haptics;
  FakeBattery battery;
  std::unique_ptr<DeviceCore> device;
  Topics t = topicsFor("tommy-01");

  World() {
    clock.now = kT0;
    site.connect();
    boot();
  }
  void boot() {
    if (device) net.drop();
    DeviceCore::Deps deps{net, flash, clock, [] { return 482913u; }, "tommy-01", "Tommy", "test", &output, &display};
    deps.site = "https://tommy.test";
    deps.lights = &lights;
    deps.haptics = &haptics;
    deps.battery = &battery;
    device.reset(new DeviceCore(deps));
    device->begin();
    net.connect();
  }
  void pair() { site.publish(t.cmd, command("pair", "{\"code\":\"482913\",\"token\":\"" + kToken + "\",\"name\":\"Chrome\"}"), false); }
  void load(const char* name = "pinelands", int rev = 1) { site.publish(t.meeting, fixtureProgramme(name, rev), true); }
  std::string lastOn(const std::string& topic) const {
    const std::vector<std::string> all = broker.on(topic);
    return all.empty() ? "" : all.back();
  }
  void tick() { device->tick(); }
};

}  // namespace tommy
