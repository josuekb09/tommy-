#pragma once

// Copy this file to secrets.h (ignored by git) and fill it in.
// Never commit secrets.h. See docs/DEVICE_PROTOCOL.md, "Security".

// Wi-Fi of the meeting room. More networks can be added in phase 3b.
#define TOMMY_WIFI_SSID "your-wifi"
#define TOMMY_WIFI_PASSWORD "your-wifi-password"

// EMQX Cloud Serverless: MQTT over TLS, port 8883, checked against include/broker_ca.h.
// The device login is created in the EMQX console (Access Control > Authentication), separate from the site's.
#define TOMMY_MQTT_HOST "g17bcdbe.aka.eu-central-1.emqxsl.com"
#define TOMMY_MQTT_PORT 8883
#define TOMMY_MQTT_USERNAME "tommy-device"
#define TOMMY_MQTT_PASSWORD "change-me"

// Device id used in the topics tommy/<id>/...: [A-Za-z0-9_-]{1,32}.
#define TOMMY_DEVICE_ID "tommy-01"
#define TOMMY_DEVICE_NAME "Tommy"
