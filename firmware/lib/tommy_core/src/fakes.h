#pragma once

// In-memory implementations of ports.h, for the native tests and for
// developing without the board. Header-only.

#include <map>
#include <set>
#include <vector>

#include "ports.h"

namespace tommy {

class FakeClock : public Clock {
 public:
  int64_t now = 0;
  bool synced = true;
  int64_t nowMs() override { return now; }
  bool epochSynced() const override { return synced; }
};

class FakeStorage : public Storage {
 public:
  std::map<std::string, std::string> files;
  bool failWrites = false;
  int writes = 0;
  std::optional<std::string> read(const std::string& key) override {
    const auto it = files.find(key);
    return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
  }
  bool write(const std::string& key, const std::string& value) override {
    if (failWrites) return false;
    ++writes;
    files[key] = value;
    return true;
  }
  bool remove(const std::string& key) override { return files.erase(key) > 0; }
};

struct Published {
  std::string topic;
  std::string payload;
  bool retained;
};

/** A broker in memory: retained messages, exact-topic subscriptions, last wills. */
class FakeBroker {
 public:
  std::map<std::string, std::string> retained;
  std::vector<Published> log;

  struct Client {
    std::set<std::string> topics;
    std::function<void(const std::string&, const std::string&)> deliver;
  };

  void publish(const std::string& topic, const std::string& payload, bool keep) {
    log.push_back({topic, payload, keep});
    if (keep) {
      if (payload.empty()) retained.erase(topic);
      else retained[topic] = payload;
    }
    for (Client* client : clients_)
      if (client->topics.count(topic) && client->deliver) client->deliver(topic, payload);
  }
  void attach(Client* client) { clients_.insert(client); }
  void detach(Client* client) { clients_.erase(client); }
  /** Messages published on `topic`, oldest first. */
  std::vector<std::string> on(const std::string& topic) const {
    std::vector<std::string> out;
    for (const Published& p : log)
      if (p.topic == topic) out.push_back(p.payload);
    return out;
  }

 private:
  std::set<Client*> clients_;
};

/** A Network on a FakeBroker. connect()/drop() simulate the link; drop() publishes the last will. */
class FakeNetwork : public Network {
 public:
  explicit FakeNetwork(FakeBroker& broker) : broker_(broker) {
    client_.deliver = [this](const std::string& topic, const std::string& payload) {
      if (handler_) handler_(topic, payload);
    };
  }
  ~FakeNetwork() override { broker_.detach(&client_); }

  void connect() {
    if (connected_) return;
    connected_ = true;
    broker_.attach(&client_);
    if (connection_) connection_(true);
  }
  void drop() {
    if (!connected_) return;
    connected_ = false;
    broker_.detach(&client_);
    if (will_) broker_.publish(will_->topic, will_->payload, will_->retained);
    if (connection_) connection_(false);
  }

  void setWill(const std::string& topic, const std::string& payload, bool retained) override {
    will_ = Published{topic, payload, retained};
  }
  bool connected() const override { return connected_; }
  bool publish(const std::string& topic, const std::string& payload, bool retained) override {
    if (!connected_) return false;
    broker_.publish(topic, payload, retained);
    return true;
  }
  bool subscribe(const std::string& topic) override {
    client_.topics.insert(topic);
    // A new subscription receives the retained message, as on a real broker.
    const auto it = broker_.retained.find(topic);
    if (connected_ && it != broker_.retained.end() && handler_) handler_(topic, it->second);
    return true;
  }
  void onMessage(MessageHandler handler) override { handler_ = std::move(handler); }
  void onConnection(ConnectionHandler handler) override { connection_ = std::move(handler); }
  void loop() override {}

 private:
  FakeBroker& broker_;
  FakeBroker::Client client_;
  bool connected_ = false;
  std::optional<Published> will_;
  MessageHandler handler_;
  ConnectionHandler connection_;
};

/** Records every call, like createFakeDeviceOutput in src/engine/signal-output.ts. */
class FakeSignalOutput : public SignalOutput {
 public:
  struct Call {
    std::string method;
    Signal signal = Signal::None;
    SignalDetails details;
    ClockState clock;
    bool silent = false;
  };
  std::vector<Call> calls;
  void setSignal(Signal signal, const SignalDetails& details) override {
    Call c{"setSignal"};
    c.signal = signal;
    c.details = details;
    calls.push_back(c);
  }
  void setClock(const ClockState& clock) override {
    Call c{"setClock"};
    c.clock = clock;
    calls.push_back(c);
  }
  void setSilent(bool silent) override {
    Call c{"setSilent"};
    c.silent = silent;
    calls.push_back(c);
  }
  void cue(Signal signal) override {
    Call c{"cue"};
    c.signal = signal;
    calls.push_back(c);
  }
  std::vector<std::string> methods() const {
    std::vector<std::string> out;
    for (const Call& c : calls) out.push_back(c.method);
    return out;
  }
  std::vector<Signal> cues() const {
    std::vector<Signal> out;
    for (const Call& c : calls)
      if (c.method == "cue") out.push_back(c.signal);
    return out;
  }
};

class FakeLights : public StatusLights {
 public:
  std::vector<ConnectionLight> lights;  // every change, in order
  std::vector<std::optional<Signal>> tests;
  void setConnectionLight(ConnectionLight light) override { lights.push_back(light); }
  void showTest(std::optional<Signal> colour) override { tests.push_back(colour); }
  ConnectionLight current() const { return lights.empty() ? ConnectionLight::Off : lights.back(); }
};

class FakeHaptics : public Haptics {
 public:
  std::vector<uint16_t> pulses;
  void pulse(uint16_t ms) override { pulses.push_back(ms); }
};

class FakeBattery : public Battery {
 public:
  std::optional<int> level = 87;
  std::optional<int> percent() override { return level; }
};

/** Networks "in range" are set by the test; join succeeds when the password matches. */
class FakeWifiRadio : public WifiRadio {
 public:
  struct Network {
    std::string ssid, password;
    int rssi;
  };
  std::vector<Network> inRange;
  std::vector<std::string> joins;  // every attempt
  std::optional<std::string> accessPoint;
  std::string joined;
  std::vector<Seen> scan() override {
    std::vector<Seen> seen;
    for (const Network& n : inRange) seen.push_back({n.ssid, n.rssi});
    return seen;
  }
  bool join(const std::string& ssid, const std::string& password) override {
    joins.push_back(ssid);
    for (const Network& n : inRange)
      if (n.ssid == ssid && n.password == password) {
        joined = ssid;
        return true;
      }
    joined.clear();
    return false;
  }
  bool connected() const override { return !joined.empty(); }
  int rssi() const override {
    for (const Network& n : inRange)
      if (n.ssid == joined) return n.rssi;
    return 0;
  }
  void startAccessPoint(const std::string& name) override { accessPoint = name; }
  void stopAccessPoint() override { accessPoint.reset(); }
};

class FakeDisplay : public Display {
 public:
  RearView rear;
  FrontView front;
  int frames = 0;
  void showRear(const RearView& view) override {
    rear = view;
    ++frames;
  }
  void showFront(const FrontView& view) override { front = view; }
};

}  // namespace tommy
