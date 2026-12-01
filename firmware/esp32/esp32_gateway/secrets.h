#pragma once
// Salin menjadi secrets.h lalu isi sesuai jaringan lokal.
// Jangan pernah mengunggah secrets.h ke Git atau membagikannya.
#define WIFI_SSID "kos_bu_atun"
#define WIFI_PASS "berkah_kos_cemerlang11"

// Gunakan IP LAN STB, bukan IP Tailscale, untuk komunikasi ESP32 di rumah.
#define MQTT_HOST "192.168.1.100"
#define MQTT_PORT 1883
#define MQTT_USERNAME "iot_esp32"
#define MQTT_PASSWORD "123123123"

#define STB_CAMERA_UPLOAD_URL "http://192.168.1.100:3000/api/cam-upload/waterCannon"
#define STB_CAM_KEY "123123132"
