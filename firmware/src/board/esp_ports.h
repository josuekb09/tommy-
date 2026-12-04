#pragma once

// The ports of lib/tommy_core/src/ports.h on the ESP32-S3: LittleFS, the clock (SNTP), MQTT 3.1.1 over TLS
// (PubSubClient, broker certificate checked against include/broker_ca.h), the Wi-Fi chip with the
// "Tommy-Setup" portal, and the I/O board transport (ESP-NOW, broker, expander wires).

#ifdef ARDUINO
#include <DNSServer.h>
#include <PubSubClient.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "board_7c.h"
#include "io_link.h"
#include "ports.h"
#include "timing.h"
#include "wifi.h"

namespace tommy {

class LittleFsStorage : public Storage {
 public:
  bool begin();
  std::optional<std::string> read(const std::string& key) override;
  bool write(const std::string& key, const std::string& value) override;
  bool remove(const std::string& key) override;
};

/** Wall clock in ms (SNTP once Wi-Fi is up), never backwards. Before SNTP, results say clock "device". */
class EspClock : public Clock {
 public:
  EspClock();
  int64_t nowMs() override;
  bool epochSynced() const override;

 private:
  MonotonicClock mono_;
  bool epochMode_ = false;
  int64_t epochOffset_ = 0;
};

class MqttNetwork : public Network {
 public:
  struct Config {
    const char* host;
    uint16_t port;
    const char* username;
    const char* password;
    std::string clientId;
  };
  explicit MqttNetwork(Config config);
  /** Create queues before DeviceCore::begin; it may queue its retained pairing announcement here. */
  bool begin();
  /** Start the MQTT worker after DeviceCore has installed the last will and handlers. */
  bool start();
  void setWill(const std::string& topic, const std::string& payload, bool retained) override;
  bool connected() const override { return connected_; }
  bool publish(const std::string& topic, const std::string& payload, bool retained) override;
  bool subscribe(const std::string& topic) override;
  void onMessage(MessageHandler handler) override { messages_.push_back(std::move(handler)); }
  void onConnection(ConnectionHandler handler) override { connections_.push_back(std::move(handler)); }
  /** Main loop: dispatches inbound MQTT messages and connection changes without socket I/O. */
  void loop() override;
  int state() { return mqtt_.state(); }

 private:
  struct Operation;
  struct Incoming;
  static void worker(void* arg);
  void run();
  Config config_;
  WiFiClientSecure tls_;
  PubSubClient mqtt_;
  std::string willTopic_, willPayload_;
  bool willRetained_ = false;
  volatile bool connected_ = false;
  bool observedConnected_ = false;
  uint32_t lastTry_ = 0;
  QueueHandle_t operations_ = nullptr;
  QueueHandle_t incoming_ = nullptr;
  TaskHandle_t task_ = nullptr;
  bool started_ = false;
  std::vector<MessageHandler> messages_;
  std::vector<ConnectionHandler> connections_;
};

class EspWifiRadio : public WifiRadio {
 public:
  std::vector<Seen> scan() override;
  bool join(const std::string& ssid, const std::string& password) override;
  bool connected() const override;
  int rssi() const override;
  void startAccessPoint(const std::string& name) override;
  void stopAccessPoint() override;
};

/** The "Tommy-Setup" captive portal: enter and save a network; a background task joins it. */
class SetupPortal {
 public:
  explicit SetupPortal(WifiManager& wifi) : wifi_(wifi) {}
  void setWifiMutex(SemaphoreHandle_t mutex) { wifiMutex_ = mutex; }
  void setCanSave(std::function<bool()> predicate) { canSave_ = std::move(predicate); }
  void loop();

 private:
  void start();
  void stop();
  WifiManager& wifi_;
  DNSServer dns_;
  WebServer web_{80};
  SemaphoreHandle_t wifiMutex_ = nullptr;
  std::function<bool()> canSave_;
  bool running_ = false;
};

/** The I/O board link on this board: ESP-NOW packets, the broker topic io/down, and the expander wires. */
class EspIoTransport : public IoLink::Transport {
 public:
  EspIoTransport(Board7c& board, Network& network, std::string deviceId);
  /** After Wi-Fi is in station mode. */
  bool begin();
  void sendNow(const std::string& packet) override;
  void sendMqtt(const std::string& line) override;
  void setWires(uint8_t code, bool beat) override;
  /** Lines the I/O board sent by ESP-NOW since the last call (queued by the Wi-Fi task). */
  std::vector<std::string> received();
  const std::string& upTopic() const { return upTopic_; }

 private:
  Board7c& board_;
  Network& network_;
  std::string id_, downTopic_, upTopic_;
  bool started_ = false;
  uint8_t wireCode_ = 0xFF;
  int beat_ = -1;
};

}  // namespace tommy
#endif
