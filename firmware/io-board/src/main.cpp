// Tommy I/O board v0.3 integration. Hardware values follow
// _code-ami/firmware-ami/Tommy_IO/Tommy_IO.ino. This board owns the WS2812 8x8 panel,
// room-light relays, buzzer, speaker and local thermal protection. The tablet owns timing,
// touch and meeting storage. Network work runs in its own task; the signal loop never waits
// for Wi-Fi or MQTT.

#include <Arduino.h>
#include <algorithm>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Adafruit_NeoPixel.h>
#include <DHT.h>
#include <driver/i2s.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"  // CI builds use placeholders; real credentials stay local.
#endif
#include "broker_ca.h"
#include "tommy_link.h"
#include "tommy_thermal.h"

using namespace tommy;

#define FW_VERSION "0.3"

// ESP32 DevKit V1 pins from Tommy_IO.ino v0.3.
#define PIN_STATUS_LED 2
#define PIN_PANEL 4
#define PIN_HEART 12          // EXIO10; internal pull-up only (GPIO12 is a boot strap pin)
#define PIN_FAN 13
#define PIN_RELAY_ALARM 14
#define PIN_RELAY_RED 15
#define PIN_RELAY_GREEN 16
#define PIN_RELAY_AMBER 17
#define PIN_BUZZER 21
#define AMP_DIN 22            // MAX98357A I2S speaker
#define AMP_LRC 25
#define AMP_BCLK 26
#define PIN_DHT 27
#define PIN_WIRE_B0 34        // EXIO8: input-only, external 10 k pull-up
#define PIN_WIRE_B1 36        // EXIO9: input-only, external 10 k pull-up

#define RELAY_ON LOW
#define WIRE_ACTIVE_LOW 1
#define PANEL_ORDER NEO_GRB
#define PANEL_BOTTOM_FIRST 0
#define CH_BUZZER 2
#define AUDIO_RATE 16000

static Adafruit_NeoPixel panel(64, PIN_PANEL, PANEL_ORDER + NEO_KHZ800);
static DHT dht(PIN_DHT, DHT22);
static Thermal thermal;

struct LineMsg { char line[160]; uint8_t via; uint8_t mac[6]; };
struct UpMsg { char line[120]; };
static QueueHandle_t lineQ = nullptr;
static QueueHandle_t upQ = nullptr;

static uint8_t sig = 0, userBright = 0;
static uint16_t lastAct = 0;
static uint32_t lastLinkMs = 0, sigChangedAt = 0;
static bool linkSeen = false;
static uint8_t linkVia = 0;                       // 1 ESP-NOW, 2 MQTT
static volatile uint32_t nowLastOk = 0;
static uint8_t tabletMac[6] = {0};
static bool tabletPeer = false;
static uint32_t heartEdgeMs = 0;
static uint8_t wireCode = 0;
static float tempC = NAN, humidity = NAN;
static bool dhtOk = false;
static bool alarmOn = false;

// One small nonblocking tone queue serves the buzzer and speaker.
struct Tone { uint8_t device; uint16_t hz; uint16_t ms; };
static Tone toneQ[24];
static uint8_t toneHead = 0, toneTail = 0;
static uint32_t toneEnd = 0;
static bool tonePlaying = false;
static volatile uint16_t speakerHz = 0;
static bool ampOk = false;

static void queueTone(uint8_t device, uint16_t hz, uint16_t ms) {
  const uint8_t next = (toneTail + 1) % 24;
  if (next == toneHead) return;
  toneQ[toneTail] = {device, hz, ms};
  toneTail = next;
}

static void beep(uint16_t hz, uint16_t ms) { queueTone(0, hz, ms); }
static void chime(uint16_t first, uint16_t second) {
  queueTone(1, first, 90); queueTone(1, 0, 30); queueTone(1, second, 140);
}

static void buzzerOff() { ledcWrite(CH_BUZZER, 0); }
static void buzzerTone(uint16_t hz) { ledcWriteTone(CH_BUZZER, hz); }

static void serviceTones() {
  if (tonePlaying && static_cast<int32_t>(millis() - toneEnd) < 0) return;
  buzzerOff();
  speakerHz = 0;
  tonePlaying = false;
  if (toneHead == toneTail) return;
  const Tone t = toneQ[toneHead];
  toneHead = (toneHead + 1) % 24;
  if (t.hz) {
    if (t.device == 0) buzzerTone(t.hz);
    else speakerHz = t.hz;
  }
  toneEnd = millis() + t.ms;
  tonePlaying = true;
}

static void speakerTask(void*) {
  static int16_t samples[256 * 2];
  float phase = 0;
  for (;;) {
    const uint16_t hz = speakerHz;
    const float amplitude = hz ? 8000.0f : 0.0f;   // low level for the 0.5 W speaker
    const float step = 2.0f * PI * hz / AUDIO_RATE;
    for (int i = 0; i < 256; ++i) {
      const int16_t sample = static_cast<int16_t>(amplitude * sinf(phase));
      samples[2 * i] = sample;
      samples[2 * i + 1] = sample;
      phase += step;
      if (phase > 2 * PI) phase -= 2 * PI;
    }
    if (!hz) phase = 0;
    size_t written = 0;
    i2s_write(I2S_NUM_1, samples, sizeof(samples), &written, pdMS_TO_TICKS(30));
  }
}

static bool speakerBegin() {
  i2s_config_t config = {};
  config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
  config.sample_rate = AUDIO_RATE;
  config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  config.dma_buf_count = 4;
  config.dma_buf_len = 256;
  config.tx_desc_auto_clear = true;
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = AMP_BCLK;
  pins.ws_io_num = AMP_LRC;
  pins.data_out_num = AMP_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  return i2s_driver_install(I2S_NUM_1, &config, 0, nullptr) == ESP_OK &&
         i2s_set_pin(I2S_NUM_1, &pins) == ESP_OK;
}

static bool radioOk() { return linkSeen && millis() - lastLinkMs < LINK_TIMEOUT_MS; }
static bool wireAlive() { return heartEdgeMs && millis() - heartEdgeMs < LINK_WIRE_TIMEOUT_MS; }

static uint8_t shownSignal(bool* fromWire) {
  *fromWire = false;
  if (radioOk()) return sig;
  if (wireAlive()) {
    *fromWire = true;
    return linkWireSig(wireCode);
  }
  return 0;                                        // no stale signal after the tablet disappears
}

static uint32_t panelColor(uint8_t signal) {
  switch (signal) {
    case 1: return panel.Color(0, 255, 40);
    case 2: return panel.Color(255, 150, 0);
    case 3: case 4: case 5: return panel.Color(255, 0, 0);
    case LINK_SIG_WAITING: return panel.Color(0, 60, 255);
    case LINK_SIG_RECEIVED: return panel.Color(255, 255, 255);
    default: return 0;
  }
}

static uint32_t lastPanelKey = 0xFFFFFFFF;
static bool selfTestActive = false;
static uint8_t selfTestStep = 0;
static uint32_t selfTestAt = 0;

// The self-test is a state machine; it never delays signal handling.
static void startSelfTest() {
  if (selfTestActive || (radioOk() && sig >= 1 && sig <= 5)) return;
  selfTestActive = true;
  selfTestStep = 0;
  selfTestAt = 0;
  beep(2000, 60);
  queueTone(0, 0, 40);
  chime(523, 784);
}

static void serviceSelfTest(uint32_t now) {
  if (!selfTestActive || static_cast<int32_t>(now - selfTestAt) < 0) return;
  const int relays[] = {PIN_RELAY_GREEN, PIN_RELAY_AMBER, PIN_RELAY_RED};
  for (int pin : relays) digitalWrite(pin, !RELAY_ON);
  if (selfTestStep < 3) {
    const uint8_t code = selfTestStep + 1;
    digitalWrite(relays[selfTestStep], RELAY_ON);
    panel.setBrightness(static_cast<uint8_t>(30 * thermal.brightnessPct() / 100));
    panel.fill(panelColor(code));
    panel.show();
    ++selfTestStep;
    selfTestAt = now + 250;
    return;
  }
  selfTestActive = false;
  selfTestStep = 0;
  lastPanelKey = 0xFFFFFFFF;
}

static void servicePanel(uint32_t now) {
  if (selfTestActive) return;
  bool fromWire;
  const uint8_t s = shownSignal(&fromWire);
  bool lit = true;
  if (!fromWire && s == 4) lit = ((now / 400) % 2) == 0;  // overtime: pulse, red: solid
  if (!fromWire && s && now - sigChangedAt < 1500 && s <= 3)
    lit = ((now - sigChangedAt) / 250) % 2 == 0;
  uint8_t brightness = static_cast<uint8_t>(static_cast<uint16_t>(std::min<uint8_t>(radioOk() ? userBright : 40, 80)) *
                                             thermal.brightnessPct() / 100);
  if (s == LINK_SIG_WAITING) {
    const uint32_t phase = (now / 20) % 100;
    brightness = static_cast<uint8_t>(brightness * (phase < 50 ? phase : 100 - phase) / 50);
  }
  const uint32_t color = lit && brightness ? panelColor(s) : 0;
  const uint8_t rows = s == 1 ? 3 : s == 2 ? 6 : 8;
  const uint32_t key = color ^ (static_cast<uint32_t>(brightness) << 24) ^
                       (static_cast<uint32_t>(rows) << 20) ^ (static_cast<uint32_t>(s) << 16);
  if (key == lastPanelKey) return;
  lastPanelKey = key;
  panel.setBrightness(brightness);
  panel.clear();
  if (color) {
    if (s == 5) {                                   // disqualified: X pattern, red and shape
      for (int i = 0; i < 8; ++i) {
        panel.setPixelColor(i * 8 + i, color);
        panel.setPixelColor(i * 8 + 7 - i, color);
      }
    } else {
      const uint16_t start = PANEL_BOTTOM_FIRST ? 0 : (8 - rows) * 8;
      panel.fill(color, start, rows * 8);
    }
  }
  panel.show();
}

static void serviceLamps() {
  if (selfTestActive) return;
  static uint32_t redSeen = 0;
  bool fromWire;
  const uint8_t s = shownSignal(&fromWire);
  const uint32_t now = millis();
  if (s >= 3 && s <= 5) redSeen = now;
  const bool red = (s >= 3 && s <= 5) || (fromWire && redSeen && now - redSeen < 1000 && s == 0);
  digitalWrite(PIN_RELAY_GREEN, !red && s == 1 ? RELAY_ON : !RELAY_ON);
  digitalWrite(PIN_RELAY_AMBER, !red && s == 2 ? RELAY_ON : !RELAY_ON);
  digitalWrite(PIN_RELAY_RED, red ? RELAY_ON : !RELAY_ON);
}

static void serviceFan() {
  static uint32_t onSince = 0;
  static bool on = false;
  const uint32_t now = millis();
  if (thermal.fanOn()) {
    if (!on) onSince = now;
    on = true;
  } else if (on && now - onSince >= 60000) {
    on = false;
  }
  digitalWrite(PIN_FAN, on ? HIGH : LOW);
}

static void serviceAlarm() {
  static uint32_t changedAt = 0;
  const ThermLevel level = thermal.level();
  const bool want = level == TH_HOT || level == TH_CRIT || level == TH_SENSOR_FAIL;
  if (want != alarmOn && millis() - changedAt > 5000) {
    alarmOn = want;
    changedAt = millis();
  }
  digitalWrite(PIN_RELAY_ALARM, alarmOn ? RELAY_ON : !RELAY_ON);
}

static void serviceWires() {
  static int lastBeat = -1;
  const int beat = digitalRead(PIN_HEART);
  if (lastBeat >= 0 && beat != lastBeat) heartEdgeMs = millis() ? millis() : 1;
  lastBeat = beat;
  uint8_t b0 = digitalRead(PIN_WIRE_B0), b1 = digitalRead(PIN_WIRE_B1);
  if (WIRE_ACTIVE_LOW) { b0 = !b0; b1 = !b1; }
  wireCode = b0 | (b1 << 1);
}

static void runAction(const LinkDown& down) {
  switch (down.kind) {
    case 'B':
      for (int i = 0; i < constrain(down.a[0], 1, 5); ++i) {
        beep(down.a[1], down.a[2]);
        queueTone(0, 0, down.a[3]);
      }
      break;
    case 'C': chime(down.a[0], down.a[1]); break;
    case 'K': beep(2200, 12); break;
    case 'T': startSelfTest(); break;
    default: break;
  }
}

static void buildUp(char* out, size_t cap) {
  LinkUp up;
  up.ackId = lastAct;
  if (dhtOk) {
    up.tempX10 = static_cast<int16_t>(lroundf(tempC * 10));
    up.humX10 = static_cast<int16_t>(lroundf(humidity * 10));
  }
  up.fan = thermal.fanOn();
  up.level = thermal.level();
  up.flags = dhtOk ? 4 : 0;                         // bit 2 = DHT22 reading valid
  const size_t n = linkEncodeUp(up, out, cap);
  if (n) out[n - 1] = 0; else out[0] = 0;
}

static void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
}

static void onLine(const LineMsg& msg) {
  LinkDown down;
  if (!linkDecodeDown(msg.line, down)) return;
  lastLinkMs = millis();
  linkSeen = true;
  linkVia = msg.via;
  if (down.sig != sig) { sig = down.sig; sigChangedAt = millis(); }
  userBright = std::min<uint8_t>(down.bright, 80);
  if (down.actId && down.actId != lastAct) {
    lastAct = down.actId;
    runAction(down);
  }
  char response[120];
  buildUp(response, sizeof(response));
  if (!response[0]) return;
  if (msg.via == 1) {
    if (!tabletPeer || memcmp(tabletMac, msg.mac, 6)) {
      memcpy(tabletMac, msg.mac, 6);
      addPeer(tabletMac);
      tabletPeer = true;
    }
    char packet[250];
    const size_t n = linkNowWrap(DEVICE_ID, response, packet, sizeof(packet));
    if (n) esp_now_send(tabletMac, reinterpret_cast<const uint8_t*>(packet), n);
  } else {
    UpMsg up;
    strlcpy(up.line, response, sizeof(up.line));
    xQueueSend(upQ, &up, 0);
  }
}

// ESP-NOW and MQTT callbacks only copy into queues. No display, filesystem or signal work here.
static void nowRecv(const uint8_t* mac, const uint8_t* data, int len) {
  if (!mac) return;
  LineMsg msg;
  if (len <= 0 || !linkNowUnwrap(data, static_cast<size_t>(len), DEVICE_ID, msg.line, sizeof(msg.line))) return;
  if (msg.line[1] != 'S') return;
  msg.via = 1;
  memcpy(msg.mac, mac, 6);
  nowLastOk = millis();
  xQueueSend(lineQ, &msg, 0);
}

static WiFiMulti wifiMulti;
static WiFiClientSecure tls;
static PubSubClient mqtt(tls);
static char topicDown[48], topicUp[48], topicStatus[48];
static volatile bool wifiUp = false, mqttUp = false;
static void mqttMessage(char* topic, byte* payload, unsigned int len) {
  LineMsg msg;
  if (strcmp(topic, topicDown) || len >= sizeof(msg.line)) return;
  memcpy(msg.line, payload, len);
  msg.line[len] = 0;
  while (len && (msg.line[len - 1] == '\n' || msg.line[len - 1] == '\r')) msg.line[--len] = 0;
  msg.via = 2;
  memset(msg.mac, 0, sizeof(msg.mac));
  xQueueSend(lineQ, &msg, 0);
}

static bool nowFresh() {
  const uint32_t at = nowLastOk;
  return at && millis() - at < LINK_TIMEOUT_MS;
}

static void networkTask(void*) {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                             // keep the direct ESP-NOW receiver awake
  for (int i = 0; i < WIFI_COUNT; ++i)
    if (WIFI_NETS[i].ssid[0]) wifiMulti.addAP(WIFI_NETS[i].ssid, WIFI_NETS[i].pass);
  if (esp_now_init() == ESP_OK) esp_now_register_recv_cb(nowRecv);
  else Serial.println("ESP-NOW init failed; MQTT and EXIO remain available");
  tls.setCACert(kBrokerRootCa);
  tls.setHandshakeTimeout(8);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(20);
  mqtt.setSocketTimeout(3);
  mqtt.setCallback(mqttMessage);

  uint32_t lastWifiTry = 0, lastMqttTry = 0, lastChannelHop = 0;
  uint8_t channel = 1;
  bool firstWifiTry = true;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      wifiUp = false;
      mqttUp = false;
      if (firstWifiTry || (!nowFresh() && millis() - lastWifiTry > 20000)) {
        firstWifiTry = false;
        lastWifiTry = millis();
        if (wifiMulti.run(10000) == WL_CONNECTED) wifiUp = true;
      } else if (!nowFresh() && millis() - lastChannelHop > 300) {
        lastChannelHop = millis();
        channel = channel % 13 + 1;
        esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
      }
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    wifiUp = true;
    if (!mqtt.connected()) {
      mqttUp = false;
      if (millis() - lastMqttTry > 5000) {
        lastMqttTry = millis();
        const String clientId = String("tommy-io-") + DEVICE_ID + "-" + String(static_cast<uint32_t>(ESP.getEfuseMac()), HEX);
        if (mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS, topicStatus, 1, true, "offline")) {
          mqtt.publish(topicStatus, "online", true);
          mqtt.subscribe(topicDown, 0);
          mqttUp = true;
        }
      }
    }
    if (mqtt.connected()) {
      mqttUp = true;
      mqtt.loop();
      UpMsg up;
      while (xQueueReceive(upQ, &up, 0) == pdTRUE) mqtt.publish(topicUp, up.line);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

static void statusLed() {
  const uint32_t now = millis();
  const bool on = radioOk() ? true : wireAlive() ? (now / 600) % 2 : (now / 120) % 2;
  digitalWrite(PIN_STATUS_LED, on);
}

static void serialCommands() {
  static char line[96];
  static uint8_t length = 0;
  while (Serial.available()) {
    const char ch = static_cast<char>(Serial.read());
    if (ch != '\n' && ch != '\r') {
      if (length < sizeof(line) - 1) line[length++] = ch;
      continue;
    }
    line[length] = 0;
    length = 0;
    if (!strcmp(line, "status")) {
      bool fromWire;
      const uint8_t shown = shownSignal(&fromWire);
      Serial.printf("fw %s; signal %u; link %s; DHT %s; case %.1f C; thermal %s; fan %s; EXIO8/GPIO34=%d EXIO9/GPIO36=%d EXIO10/GPIO12=%s\n",
                    FW_VERSION, shown, radioOk() ? (linkVia == 1 ? "ESP-NOW" : "MQTT") : fromWire ? "wires" : "offline",
                    dhtOk ? "ok" : "lost", dhtOk ? tempC : -99.0f, thermName(thermal.level()), thermal.fanOn() ? "on" : "off",
                    digitalRead(PIN_WIRE_B0), digitalRead(PIN_WIRE_B1), wireAlive() ? "alive" : "no edges");
    } else if (!strcmp(line, "test")) {
      startSelfTest();
    } else if (line[0]) {
      Serial.println("commands: status, test");
    }
  }
}

void setup() {
  Serial.begin(115200);
  for (int pin : {PIN_RELAY_GREEN, PIN_RELAY_AMBER, PIN_RELAY_RED, PIN_RELAY_ALARM}) {
    digitalWrite(pin, !RELAY_ON);
    pinMode(pin, OUTPUT);
  }
  pinMode(PIN_FAN, OUTPUT);
  digitalWrite(PIN_FAN, HIGH);                       // fail-safe until the first good reading
  pinMode(PIN_STATUS_LED, OUTPUT);
  pinMode(PIN_HEART, INPUT_PULLUP);                  // GPIO12 has no external pull-up
  pinMode(PIN_WIRE_B0, INPUT);                       // GPIO34/36 require external 10 k pull-ups
  pinMode(PIN_WIRE_B1, INPUT);

  snprintf(topicDown, sizeof(topicDown), "tommy/%s/io/down", DEVICE_ID);
  snprintf(topicUp, sizeof(topicUp), "tommy/%s/io/up", DEVICE_ID);
  snprintf(topicStatus, sizeof(topicStatus), "tommy/%s/io/status", DEVICE_ID);
  if (!ledcSetup(CH_BUZZER, 2000, 8)) Serial.println("Buzzer PWM unavailable");
  ledcAttachPin(PIN_BUZZER, CH_BUZZER);
  buzzerOff();
  ampOk = speakerBegin();
  if (ampOk) xTaskCreatePinnedToCore(speakerTask, "speaker", 3072, nullptr, 2, nullptr, 1);
  panel.begin();
  panel.clear();
  panel.show();
  dht.begin();
  lineQ = xQueueCreate(8, sizeof(LineMsg));
  upQ = xQueueCreate(4, sizeof(UpMsg));
  startSelfTest();
  xTaskCreatePinnedToCore(networkTask, "network", 8192, nullptr, 1, nullptr, 0);
  Serial.printf("Tommy I/O firmware %s; speaker %s\n", FW_VERSION, ampOk ? "ready" : "unavailable");
}

void loop() {
  const uint32_t now = millis();
  LineMsg msg;
  while (lineQ && xQueueReceive(lineQ, &msg, 0) == pdTRUE) onLine(msg);

  static uint32_t lastDht = 0, lastLog = 0;
  if (now - lastDht >= 2500) {
    lastDht = now;
    const float t = dht.readTemperature();
    const float h = dht.readHumidity();
    dhtOk = !isnan(t) && !isnan(h);
    if (dhtOk) { tempC = t; humidity = h; }
    thermal.update(dhtOk, dhtOk ? t : 0, now);
  }

  serviceWires();
  serviceFan();
  serviceAlarm();
  serviceLamps();
  servicePanel(now);
  serviceSelfTest(now);
  serviceTones();
  statusLed();
  serialCommands();

  if (now - lastLog > 10000) {
    lastLog = now;
    bool fromWire;
    const uint8_t shown = shownSignal(&fromWire);
    Serial.printf("link %s; signal %u; case %.1f C; thermal %s; fan %s; alarm %s\n",
                  radioOk() ? (linkVia == 1 ? "ESP-NOW" : "MQTT") : fromWire ? "wires" : "lost", shown,
                  dhtOk ? tempC : -99.0f, thermName(thermal.level()), thermal.fanOn() ? "on" : "off", alarmOn ? "on" : "off");
  }
  delay(2);
}
