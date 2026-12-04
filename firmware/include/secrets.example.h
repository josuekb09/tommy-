#pragma once

// Copy this file to secrets.h (ignored by git) and fill it in.
// Never commit secrets.h. See docs/DEVICE_PROTOCOL.md, "Security".

// Wi-Fi of the meeting room. More networks can be added in phase 3b.
#define TOMMY_WIFI_SSID "your-wifi"
#define TOMMY_WIFI_PASSWORD "your-wifi-password"

// HiveMQ Cloud cluster: MQTT over TLS, port 8883.
#define TOMMY_MQTT_HOST "xxxxxxxx.s1.eu.hivemq.cloud"
#define TOMMY_MQTT_PORT 8883
#define TOMMY_MQTT_USERNAME "tommy-device"
#define TOMMY_MQTT_PASSWORD "change-me"

// Device id used in the topics tommy/<id>/...: [A-Za-z0-9_-]{1,32}.
#define TOMMY_DEVICE_ID "tommy-01"
#define TOMMY_DEVICE_NAME "Tommy"
