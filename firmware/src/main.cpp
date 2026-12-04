// Tommy: offline-first meeting timer for the Waveshare ESP32-S3-Touch-LCD-7C.

#ifdef ARDUINO

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <WiFi.h>
#include <esp_system.h>
#include <freertos/semphr.h>

#include <optional>
#include <string>
#include <utility>

#include "board_config.h"
#include "board/board_7c.h"
#include "device_core.h"
#include "board/display_7c.h"
#include "board/esp_ports.h"
#include "io_link.h"
#include "touch_ui.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"  // CI uses placeholders; keep real credentials out of the repository.
#endif

namespace {

using namespace tommy;
constexpr size_t kSerialLineMax = 16 * 1024;

LittleFsStorage storage;
EspWifiRadio radio;
WifiManager wifi(radio, storage);
SetupPortal portal(wifi);
Board7c board;
MqttNetwork network({TOMMY_MQTT_HOST, TOMMY_MQTT_PORT, TOMMY_MQTT_USERNAME, TOMMY_MQTT_PASSWORD,
                     std::string("tommy-") + TOMMY_DEVICE_ID});
EspIoTransport ioTransport(board, network, TOMMY_DEVICE_ID);
IoLink io(TOMMY_DEVICE_ID, ioTransport);
Display7c display(board, false);
std::optional<EspClock> deviceClock;
std::optional<DeviceCore> device;
TouchUi* touchUi = nullptr;
TaskHandle_t wifiTaskHandle = nullptr;
SemaphoreHandle_t wifiMutex = nullptr;
bool touchWasDown = false;
uint32_t lastTick = 0;
String serialLine;

bool initTfCard() {
  static SPIClass tfSpi(FSPI);
  tfSpi.begin(TOMMY_SD_SCK, TOMMY_SD_MISO, TOMMY_SD_MOSI, TOMMY_SD_DUMMY_CS);

  // Waveshare's v0.3 firmware wakes the TF slot by driving expander EXIO4 high,
  // clocking ten idle bytes on the dummy CS, then lowering EXIO4 for SD.begin().
  board.exioWrite(TOMMY_EXIO_SD_CS, true);
  tfSpi.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  for (int i = 0; i < 10; ++i) tfSpi.transfer(0xFF);
  tfSpi.endTransaction();
  board.exioWrite(TOMMY_EXIO_SD_CS, false);

  return SD.begin(TOMMY_SD_DUMMY_CS, tfSpi, 20000000);
}

void wifiWorker(void*) {
  for (;;) {
    if (wifi.portalOpen() || (WiFi.status() == WL_CONNECTED && !wifi.portalConnectPending())) {
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    Serial.println("Wi-Fi: retrying saved networks in background");
    if (wifiMutex && xSemaphoreTake(wifiMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (!wifi.portalOpen() && (WiFi.status() != WL_CONNECTED || wifi.portalConnectPending())) {
        if (wifi.portalConnectPending()) wifi.connectAfterPortal();
        else wifi.connectBest();  // Blocking scans and joins stay off the timer/UI task.
      }
      xSemaphoreGive(wifiMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(15000));
  }
}

void handleSerialLine(const String& input) {
  const std::string line(input.c_str(), input.length());
  if (line == "wifi" || line == "portal") {
    if (wifiMutex && xSemaphoreTake(wifiMutex, 0) == pdTRUE) {
      wifi.openPortal();
      xSemaphoreGive(wifiMutex);
      Serial.println("Tommy-Setup is open. Join that Wi-Fi network and visit http://192.168.4.1/");
    } else {
      Serial.println("Wi-Fi scan in progress; try again in a moment");
    }
    return;
  }
  if (line == "status") {
    Serial.printf("Wi-Fi: %s, MQTT: %s, I/O: %s, TF: %s\n",
                  WiFi.status() == WL_CONNECTED ? "connected" : "offline",
                  network.connected() ? "connected" : "offline", io.via(deviceClock->nowMs()),
                  SD.cardType() == CARD_NONE ? "not found" : "ready");
    return;
  }
  if (line == "io") {
    Serial.println(io.lastLine().c_str());
    return;
  }
  for (const std::string& reply : device->onSerialLine(line)) Serial.println(reply.c_str());
}

}  // namespace

void setup() {
  Serial.begin(115200);
  serialLine.reserve(kSerialLineMax);
  Serial.println("Tommy firmware starting");

  const bool boardOk = board.begin();
  Serial.printf("Display/expander: %s (expander %s, touch %s at 0x%02X)\n",
                boardOk ? "ready" : "check wiring", board.expanderOk() ? "ready" : "not found",
                board.touchOk() ? "ready" : "not found", board.touchAddress());

  const bool tfOk = initTfCard();
  Serial.printf("TF card: %s\n", tfOk ? "ready" : "not found");
  display.setTfCardOk(tfOk);

  if (!storage.begin()) Serial.println("LittleFS: mount failed; meeting changes will not be acknowledged");
  else Serial.println("LittleFS: ready");

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  wifiMutex = xSemaphoreCreateMutex();
  portal.setWifiMutex(wifiMutex);
  if (!wifiMutex) Serial.println("Wi-Fi lock unavailable; network setup is disabled");
  wifi.begin(TOMMY_WIFI_SSID, TOMMY_WIFI_PASSWORD);  // First connection/setup happens before a meeting can be running.
  if (WiFi.status() == WL_CONNECTED) {
    configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
    const uint32_t until = millis() + 3000;
    while (time(nullptr) < 1700000000 && millis() < until) delay(50);
  }
  deviceClock.emplace();  // Captures epoch mode once; later SNTP cannot jump an active speech clock.

  network.begin();
  ioTransport.begin();
  network.subscribe(ioTransport.upTopic());
  network.onMessage([](const std::string& topic, const std::string& payload) {
    if (topic == ioTransport.upTopic()) io.onUp(payload, false, deviceClock->nowMs());
  });

  DeviceCore::Deps deps{network,
                        storage,
                        *deviceClock,
                        [] { return static_cast<uint32_t>(esp_random()); },
                        TOMMY_DEVICE_ID,
                        TOMMY_DEVICE_NAME,
                        "0.1.0",
                        &io,
                        &display,
                        "https://tommy-21n.pages.dev",
                        &io,
                        &io,
                        nullptr};
  device.emplace(std::move(deps));
  touchUi = new TouchUi(*device, &io);
  display.bind(*device, *touchUi);
  portal.setCanSave([] { return !device || !device->busyItem().has_value(); });
  device->begin();
  network.start();

  if (!xTaskCreatePinnedToCore(wifiWorker, "tommy-wifi", 6144, nullptr, 1, &wifiTaskHandle, 0))
    Serial.println("Wi-Fi retry task unavailable; saved networks will retry after reboot");

  Serial.println("Controls: tap the screen; cable: send programme JSON, or type status / io / wifi");
}

void loop() {
  network.loop();  // Only dispatches queued messages; TLS/socket work is on the MQTT task.
  portal.loop();

  int16_t x = 0, y = 0;
  const bool down = board.touch(x, y);
  if (down && !touchWasDown && touchUi) touchUi->tap(x, y);
  touchWasDown = down;

  for (const std::string& line : ioTransport.received()) io.onUp(line, true, deviceClock->nowMs());
  if (const std::optional<char> key = io.takeKey(); key && touchUi) touchUi->key(*key);

  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      handleSerialLine(serialLine);
      serialLine = "";
    } else if (serialLine.length() < kSerialLineMax) {
      serialLine += c;
    } else {
      serialLine = "";
      Serial.println("Input too long; discarded");
    }
  }

  const uint32_t now = millis();
  if (now - lastTick >= 20) {
    lastTick = now;
    const int64_t clockNow = deviceClock->nowMs();
    display.setNow(clockNow);
    device->tick();
    io.tick(clockNow);
  }
  delay(1);
}

#else
int main() { return 0; }
#endif
