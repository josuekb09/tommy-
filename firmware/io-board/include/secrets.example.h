#pragma once

// Copy this file to secrets.h (ignored by git) and fill it in: the same Wi-Fi, broker and DEVICE_ID as the
// screen board (firmware/include/secrets.h). Never commit secrets.h.

struct IoWifi {
  const char* ssid;
  const char* pass;
};
// The I/O board joins the first one in range (WiFiMulti). With no Wi-Fi at all it still finds the screen board
// by ESP-NOW, channel by channel.
static const IoWifi WIFI_NETS[] = {
    {"your-wifi", "your-wifi-password"},
    {"", ""},
};
static const int WIFI_COUNT = sizeof(WIFI_NETS) / sizeof(WIFI_NETS[0]);

// EMQX Cloud Serverless: MQTT over TLS, port 8883, checked against firmware/include/broker_ca.h.
// Use the device login (Access Control > Authentication), not the site's.
#define MQTT_HOST "g17bcdbe.aka.eu-central-1.emqxsl.com"
#define MQTT_PORT 8883
#define MQTT_USER "tommy-device"
#define MQTT_PASS "change-me"

// Same id as the screen board: the ESP-NOW packets and the topics tommy/<id>/io/* use it.
#define DEVICE_ID "tommy-01"
