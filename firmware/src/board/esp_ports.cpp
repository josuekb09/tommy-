#ifdef ARDUINO
#include "esp_ports.h"

#include <LittleFS.h>
#include <WiFi.h>
#include <esp_partition.h>
#include <esp_now.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <sys/time.h>
#include <time.h>

#include <algorithm>
#include <cstring>
#include <deque>
#include <new>

#include "broker_ca.h"
#include "protocol.h"
#include "tommy_link.h"

namespace tommy {

// ---- LittleFS ----------------------------------------------------------------------------

bool LittleFsStorage::begin() {
  if (LittleFS.begin(false)) return true;

  // A new board has an erased filesystem partition. Format only if every byte is still erased;
  // never turn a mount error in a populated partition into silent loss of meeting records.
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                                                         "spiffs");
  if (!part) return false;
  uint8_t buf[512];
  for (size_t offset = 0; offset < part->size; offset += sizeof(buf)) {
    const size_t n = std::min(sizeof(buf), static_cast<size_t>(part->size - offset));
    if (esp_partition_read(part, offset, buf, n) != ESP_OK) return false;
    for (size_t i = 0; i < n; ++i)
      if (buf[i] != 0xFF) return false;
  }
  return LittleFS.format() && LittleFS.begin(false);
}

std::optional<std::string> LittleFsStorage::read(const std::string& key) {
  if (!LittleFS.exists(key.c_str())) return std::nullopt;
  File f = LittleFS.open(key.c_str(), "r");
  if (!f) return std::nullopt;
  std::string out;
  out.reserve(f.size());
  uint8_t buf[512];
  while (f.available()) {
    const size_t n = f.read(buf, sizeof buf);
    if (!n) break;
    out.append(reinterpret_cast<const char*>(buf), n);
  }
  f.close();
  return out;
}

bool LittleFsStorage::write(const std::string& key, const std::string& value) {
  // A complete temporary file is flushed, then atomically renamed over the old value.
  const std::string tmp = key + ".tmp";
  LittleFS.remove(tmp.c_str());
  File f = LittleFS.open(tmp.c_str(), "w");
  if (!f) return false;
  const bool ok = f.write(reinterpret_cast<const uint8_t*>(value.data()), value.size()) == value.size();
  f.flush();
  f.close();
  if (!ok) return false;
  return LittleFS.rename(tmp.c_str(), key.c_str());
}

bool LittleFsStorage::remove(const std::string& key) { return !LittleFS.exists(key.c_str()) || LittleFS.remove(key.c_str()); }

// ---- Clock -------------------------------------------------------------------------------

EspClock::EspClock()
    : mono_([] { return esp_timer_get_time() / 1000; }),
      epochMode_(time(nullptr) > 1700000000),
      epochOffset_(epochMode_ ? int64_t{time(nullptr)} * 1000 - esp_timer_get_time() / 1000 : 0) {}

int64_t EspClock::nowMs() { return mono_() + epochOffset_; }

bool EspClock::epochSynced() const { return epochMode_; }

// ---- MQTT over TLS -----------------------------------------------------------------------

struct MqttNetwork::Operation {
  enum class Kind { Publish, Subscribe } kind;
  std::string topic;
  std::string payload;
  bool retained = false;
};

struct MqttNetwork::Incoming {
  std::string topic;
  std::string payload;
};

MqttNetwork::MqttNetwork(Config config) : config_(std::move(config)), mqtt_(tls_) {
  tls_.setCACert(kBrokerRootCa);  // never setInsecure(): the broker's certificate is checked
  tls_.setHandshakeTimeout(8);
  mqtt_.setServer(config_.host, config_.port);
  mqtt_.setBufferSize(kMaxProgrammeBytes + 1024);  // a whole programme in one message
  mqtt_.setKeepAlive(20);
  mqtt_.setSocketTimeout(3);
  mqtt_.setCallback([this](char* topic, uint8_t* payload, unsigned int len) {
    if (!incoming_) return;
    Incoming* event = new (std::nothrow) Incoming{topic, std::string(reinterpret_cast<const char*>(payload), len)};
    if (!event || xQueueSend(incoming_, &event, 0) != pdTRUE) delete event;
  });
}

bool MqttNetwork::begin() {
  if (operations_ && incoming_) return true;
  operations_ = xQueueCreate(20, sizeof(Operation*));
  incoming_ = xQueueCreate(12, sizeof(Incoming*));
  if (!operations_ || !incoming_) {
    if (operations_) vQueueDelete(operations_);
    if (incoming_) vQueueDelete(incoming_);
    operations_ = nullptr;
    incoming_ = nullptr;
    return false;
  }
  return true;
}

bool MqttNetwork::start() {
  if (started_) return true;
  if (!begin()) return false;
  started_ = xTaskCreatePinnedToCore(worker, "tommy-mqtt", 8192, this, 1, &task_, 0) == pdPASS;
  return started_;
}

void MqttNetwork::worker(void* arg) { static_cast<MqttNetwork*>(arg)->run(); }

void MqttNetwork::run() {
  std::vector<std::string> topics;
  std::deque<Operation*> pending;
  lastTry_ = millis() - 5000;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      if (mqtt_.connected()) mqtt_.disconnect();
      connected_ = false;
    } else if (!mqtt_.connected() && millis() - lastTry_ >= 5000) {
      lastTry_ = millis();
      const bool ok = willTopic_.empty()
                          ? mqtt_.connect(config_.clientId.c_str(), config_.username, config_.password)
                          : mqtt_.connect(config_.clientId.c_str(), config_.username, config_.password, willTopic_.c_str(),
                                          1, willRetained_, willPayload_.c_str());
      if (ok) {
        for (const std::string& topic : topics) mqtt_.subscribe(topic.c_str(), 0);
      } else {
        Serial.printf("MQTT: connect failed (%d)\n", mqtt_.state());
      }
      connected_ = mqtt_.connected();
    }

    if (mqtt_.connected()) {
      mqtt_.loop();
      connected_ = mqtt_.connected();
    }

    Operation* op = nullptr;
    while (operations_ && xQueueReceive(operations_, &op, 0) == pdTRUE) {
      if (op->kind == Operation::Kind::Subscribe) {
        if (std::find(topics.begin(), topics.end(), op->topic) == topics.end()) {
          topics.push_back(op->topic);
          if (mqtt_.connected()) mqtt_.subscribe(op->topic.c_str(), 0);
        }
        delete op;
      } else if (mqtt_.connected() && mqtt_.publish(op->topic.c_str(),
                                                    reinterpret_cast<const uint8_t*>(op->payload.data()),
                                                    op->payload.size(), op->retained)) {
        delete op;
      } else {
        pending.push_back(op);
      }
    }
    while (mqtt_.connected() && !pending.empty()) {
      Operation* next = pending.front();
      if (next->kind == Operation::Kind::Publish &&
          !mqtt_.publish(next->topic.c_str(), reinterpret_cast<const uint8_t*>(next->payload.data()),
                         next->payload.size(), next->retained)) break;
      pending.pop_front();
      delete next;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void MqttNetwork::setWill(const std::string& topic, const std::string& payload, bool retained) {
  willTopic_ = topic;
  willPayload_ = payload;
  willRetained_ = retained;
}

bool MqttNetwork::publish(const std::string& topic, const std::string& payload, bool retained) {
  if (!operations_) return false;
  Operation* op = new (std::nothrow) Operation{Operation::Kind::Publish, topic, payload, retained};
  if (!op) return false;
  if (xQueueSend(operations_, &op, 0) == pdTRUE) return true;
  delete op;
  return false;
}

bool MqttNetwork::subscribe(const std::string& topic) {
  if (!operations_) return false;
  Operation* op = new (std::nothrow) Operation{Operation::Kind::Subscribe, topic, "", false};
  if (!op) return false;
  if (xQueueSend(operations_, &op, 0) == pdTRUE) return true;
  delete op;
  return false;
}

void MqttNetwork::loop() {
  const bool now = connected_;
  if (now != observedConnected_) {
    observedConnected_ = now;
    for (const ConnectionHandler& h : connections_) h(now);
  }
  Incoming* event = nullptr;
  while (incoming_ && xQueueReceive(incoming_, &event, 0) == pdTRUE) {
    if (event) {
      for (const MessageHandler& h : messages_) h(event->topic, event->payload);
      delete event;
    }
  }
}

// ---- Wi-Fi -------------------------------------------------------------------------------

std::vector<WifiRadio::Seen> EspWifiRadio::scan() {
  std::vector<Seen> out;
  const int n = WiFi.scanNetworks();
  for (int i = 0; i < n; ++i) out.push_back({WiFi.SSID(i).c_str(), WiFi.RSSI(i)});
  WiFi.scanDelete();
  return out;
}

bool EspWifiRadio::join(const std::string& ssid, const std::string& password) {
  WiFi.begin(ssid.c_str(), password.c_str());
  for (int i = 0; i < 80 && WiFi.status() != WL_CONNECTED; ++i) delay(100);  // at most 8 s
  return WiFi.status() == WL_CONNECTED;
}

bool EspWifiRadio::connected() const { return WiFi.status() == WL_CONNECTED; }
int EspWifiRadio::rssi() const { return WiFi.RSSI(); }

void EspWifiRadio::startAccessPoint(const std::string& name) {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(name.c_str());
}

void EspWifiRadio::stopAccessPoint() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
}

// ---- "Tommy-Setup" portal ------------------------------------------------------------------

void SetupPortal::start() {
  dns_.start(53, "*", WiFi.softAPIP());
  web_.on("/save", HTTP_POST, [this]() {
    if (canSave_ && !canSave_()) {
      web_.send(409, "text/html", "<p>Tommy will save this network after the current speech is stopped.</p>");
      return;
    }
    const std::string ssid = web_.arg("ssid").c_str(), password = web_.arg("password").c_str();
    if (!wifiMutex_ || xSemaphoreTake(wifiMutex_, 0) != pdTRUE) {
      web_.send(503, "text/html", "<p>Tommy is busy with Wi-Fi. Please submit again in a moment.</p>");
      return;
    }
    if (!wifi_.stagePortalNetwork(ssid, password)) {
      xSemaphoreGive(wifiMutex_);
      web_.send(500, "text/html", "<p>Tommy could not save this network. Check storage and try again.</p>");
      return;
    }
    web_.send(200, "text/html",
              "<!doctype html><meta name=viewport content='width=device-width'><p>Saved. Tommy is connecting in the "
              "background. Reconnect to Tommy-Setup if the network is out of range or the password is wrong.</p>");
    wifi_.beginPortalConnection();
    xSemaphoreGive(wifiMutex_);
  });
  web_.onNotFound([this]() {
    web_.send(200, "text/html",
              "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width'>"
              "<title>Tommy setup</title><body style='font-family:sans-serif;max-width:420px;margin:auto;padding:16px'>"
              "<h1>Tommy: Wi-Fi</h1><form method=post action=/save><p><label>Network name<br><input name=ssid required>"
              "</label></p><p><label>Password<br><input name=password type=password>"
              "</label></p><p><button>Save and connect</button></p></form><p>Tommy remembers up to 5 networks and joins the "
              "first saved network in range. Enter the network name exactly as it appears on your router.</p></body></html>");
  });
  web_.begin();
  running_ = true;
}

void SetupPortal::stop() {
  web_.stop();
  dns_.stop();
  running_ = false;
}

void SetupPortal::loop() {
  if (wifi_.portalOpen() && !running_) start();
  if (!wifi_.portalOpen() && running_) stop();
  if (!running_) return;
  dns_.processNextRequest();
  web_.handleClient();
}

// ---- I/O board transport -------------------------------------------------------------------

namespace {
QueueHandle_t nowQueue = nullptr;
std::string nowId;
uint8_t ioMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
volatile bool ioMacNew = false;
const uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
struct NowLine {
  char line[160];
};

// Wi-Fi task: keep it short. Learns the I/O board's address from its answers, then sends to it directly.
void onNowReceive(const uint8_t* mac, const uint8_t* data, int len) {
  if (!mac) return;
  NowLine m;
  if (len <= 0 || !linkNowUnwrap(data, static_cast<size_t>(len), nowId.c_str(), m.line, sizeof m.line)) return;
  if (m.line[1] != 'R') return;
  if (memcmp(mac, ioMac, 6)) {
    memcpy(ioMac, mac, 6);
    ioMacNew = true;
  }
  if (nowQueue) xQueueSend(nowQueue, &m, 0);
}

void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;  // whatever channel the Wi-Fi is on now
  p.ifidx = WIFI_IF_STA;
  p.encrypt = false;
  esp_now_add_peer(&p);
}
}  // namespace

EspIoTransport::EspIoTransport(Board7c& board, Network& network, std::string deviceId)
    : board_(board), network_(network), id_(std::move(deviceId)) {
  downTopic_ = "tommy/" + id_ + "/io/down";
  upTopic_ = "tommy/" + id_ + "/io/up";
}

bool EspIoTransport::begin() {
  if (started_) return true;
  nowId = id_;
  nowQueue = xQueueCreate(8, sizeof(NowLine));
  WiFi.setSleep(false);  // radio always listening: no ESP-NOW answer is missed
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW: init failed (broker and wires only)");
    return false;
  }
  esp_now_register_recv_cb(onNowReceive);
  addPeer(kBroadcast);
  started_ = true;
  return true;
}

void EspIoTransport::sendNow(const std::string& packet) {
  if (!started_) return;
  if (ioMacNew) {
    ioMacNew = false;
    addPeer(ioMac);
  }
  const uint8_t* to = esp_now_is_peer_exist(ioMac) ? ioMac : kBroadcast;
  esp_now_send(to, reinterpret_cast<const uint8_t*>(packet.data()), packet.size());
}

void EspIoTransport::sendMqtt(const std::string& line) { network_.publish(downTopic_, line, false); }

void EspIoTransport::setWires(uint8_t code, bool beat) {
#if TOMMY_EXIO_WIRED
  if (code != wireCode_) {
    wireCode_ = code;
    // The I/O board reads these as active-low open-collector inputs (v0.3).
    board_.exioWrite(TOMMY_EXIO_WIRE_B0, !(code & 1));
    board_.exioWrite(TOMMY_EXIO_WIRE_B1, !((code >> 1) & 1));
  }
  if (beat_ != static_cast<int>(beat)) {
    beat_ = beat;
    board_.exioWrite(TOMMY_EXIO_HEART, beat);
  }
#else
  (void)code;
  (void)beat;
#endif
}

std::vector<std::string> EspIoTransport::received() {
  std::vector<std::string> out;
  NowLine m;
  while (nowQueue && xQueueReceive(nowQueue, &m, 0) == pdTRUE) out.emplace_back(m.line);
  return out;
}

}  // namespace tommy
#endif
