#include "secrets.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiServer.h>
#include <PubSubClient.h>
#include <Wire.h>
#include <JPEGENC.h>
#include <OV7670.h>
#include "Config.h"
#include "JPEGEncoderWrapper.h"

// Wi-Fi, MQTT, alamat STB, dan kunci kamera berada di secrets.h (jangan unggah file rahasia).
// =====================================================
// UART KE ARDUINO MEGA
// =====================================================

#define MEGA_RX_PIN 16
#define MEGA_TX_PIN 17

// =====================================================
// PIN OV7670 - WIRING ASLI
// =====================================================

const int SIOD  = 21;
const int SIOC  = 22;

const int VSYNC = 25;
const int HREF  = 23;
const int XCLK  = 27;
const int PCLK  = 26;

const int D0 = 32;
const int D1 = 33;
const int D2 = 18;
const int D3 = 19;
const int D4 = 36;
const int D5 = 39;
const int D6 = 34;
const int D7 = 35;

// =====================================================
// CAMERA
// =====================================================

OV7670* camera = nullptr;

WiFiServer server(80);


static uint8_t jpegBuffer[JPEG_BUFFER_SIZE];

static size_t jpegLen = 0;

int jpegQuality = 20;

// =====================================================
// UPLOAD KAMERA KE SERVER STB (LAN, TANPA CLOUD)
// =====================================================
const char* UPLOAD_URL = STB_CAMERA_UPLOAD_URL;
const char* CAM_KEY = STB_CAM_KEY;
WiFiClient uploadClient;
WiFiClient mqttNetworkClient;
HTTPClient httpPush;
unsigned long lastPush = 0;

void pushFrame() {
  if (!captureJPEG()) return;
  if (!httpPush.begin(uploadClient, UPLOAD_URL)) return;
  httpPush.addHeader("Content-Type", "image/jpeg");
  httpPush.addHeader("X-Cam-Key", CAM_KEY);
  int code = httpPush.POST(jpegBuffer, jpegLen);
  Serial.printf("CAMERA PUSH -> %d\n", code);
  httpPush.end();
}

// =====================================================
// RECONNECTION TIMER
// =====================================================

unsigned long lastWiFiAttempt = 0;
unsigned long lastMqttAttempt = 0;

bool previousWiFiStatus = false;

String megaBuffer = "";
int tankLevel = 0;
int tankPumpState = 0;
int tankAutoState = 0;
int tankLowLimit = 20;
int tankHighLimit = 90;
int gasRawValue = 0;
int flameValue = 0;
int muteValue = 0;

// Status keselamatan diterima dari Mega dan diteruskan melalui MQTT.
int safAlarm = 0;

PubSubClient mqttClient(mqttNetworkClient);

void publishTankStatus() {
  if (!mqttClient.connected()) return;
  char payload[220];
  snprintf(payload, sizeof(payload),
    "{\"level\":%d,\"pump\":%s,\"auto\":%s,\"low\":%d,\"high\":%d,\"gas\":%d,\"flame\":%d,\"alarm\":%d,\"mute\":%s}",
    tankLevel, tankPumpState ? "true" : "false", tankAutoState ? "true" : "false",
    tankLowLimit, tankHighLimit, gasRawValue, flameValue, safAlarm, muteValue ? "true" : "false");
  mqttClient.publish("tank/status", payload, true);
}

void publishScalar(const char* topic, int value, bool retained = true) {
  if (!mqttClient.connected()) return;
  char buf[16]; snprintf(buf, sizeof(buf), "%d", value);
  mqttClient.publish(topic, buf, retained);
}

// =====================================================
// AKSES RFID (pintu utama, gerbang, pintu kamar, pintu belakang)
// =====================================================
// Semua perangkat akses dan pembaca RFID ada di Arduino Mega.
// ESP hanya meneruskan perintah dan melaporkan status ke MQTT.
// Protokol memakai awalan "K" supaya tidak bentrok dengan perintah lama
// (L, S, P, A, T ke Mega; LEVEL, PUMP, AUTO, LIMITS dari Mega).
//
//   ESP -> Mega : KD,<id>,<0|1>   buka (1) / kunci (0) satu pintu
//                 KM,<0|1>        mode kunci RFID (1 = RFID diblokir)
//                 KY              minta status semua pintu
//   Mega -> ESP : KR              Mega baru menyala
//                 KH              heartbeat tiap 2 detik
//                 KS,<id>,<0|1>   status pintu
//                 KE,<uid>,<nama>,<pintu>,<hasil>   hasil scan kartu
//
// ID pintu : 0 Gerbang Depan, 1 Pintu Utama, 2 Pintu Kamar, 3 Pintu Belakang
//
#define ACC_DOOR_COUNT      4
#define ACC_MEGA_TIMEOUT_MS 6000

bool accDoorState[ACC_DOOR_COUNT] = {false, false, false, false};
bool accRfidBlocked = true;          // aman: diblokir sampai dashboard mengizinkan
bool accMegaAlive = false;
String accPendingEvent = "";         // event terakhir yang belum terkirim (MQTT putus)
unsigned long accLastHeartbeat = 0;

void accSend(const String& msg) {
  Serial2.println(msg);
  Serial.print("-> Mega: ");
  Serial.println(msg);
}

void accSendDoorCommand(uint8_t id, int value) {
  accSend("KD," + String(id) + "," + String(value == 1 ? 1 : 0));
}

void accSendMode() {
  accSend("KM," + String(accRfidBlocked ? 1 : 0));
}

// Publikasikan status pintu aktual setelah MQTT tersambung.
void accPublishState() {
  for (uint8_t i = 0; i < ACC_DOOR_COUNT; i++) {
    char topic[48]; snprintf(topic, sizeof(topic), "access/status/door/%u", i);
    publishScalar(topic, accDoorState[i] ? 1 : 0);
  }
  publishScalar("access/status/rfid-blocked", accRfidBlocked ? 1 : 0);
  if (accPendingEvent.length() > 0 && mqttClient.connected()) {
    mqttClient.publish("access/event", accPendingEvent.c_str(), false);
    accPendingEvent = "";
  }
}

void accHandleStatus(int id, int value) {
  if (id < 0 || id >= ACC_DOOR_COUNT) return;

  accDoorState[id] = (value == 1);

  char topic[48]; snprintf(topic, sizeof(topic), "access/status/door/%d", id);
  publishScalar(topic, value == 1 ? 1 : 0);
}

// Dari Mega: KE,<uid>,<nama>,<pintu>,<hasil>; diteruskan sebagai event lokal.
void accHandleEvent(const String& payload) {
  String out = String(millis()) + "|" + payload;
  out.replace(",", "|");
  if (mqttClient.connected()) mqttClient.publish("access/event", out.c_str(), false);
  accPendingEvent = out;
}

// Mengembalikan true jika baris adalah pesan akses (berawalan K)
bool accHandleLine(String line) {
  line.trim();

  if (!line.startsWith("K")) return false;

  if (line == "KH") {
    accLastHeartbeat = millis();
    accMegaAlive = true;
    return true;
  }

  if (line == "KR") {
    // Mega baru menyala ulang: kirim ulang mode RFID yang sedang berlaku
    accLastHeartbeat = millis();
    accMegaAlive = true;
    accSendMode();
  } else if (line.startsWith("KS,")) {
    int c = line.indexOf(',', 3);
    if (c > 0) {
      accHandleStatus(line.substring(3, c).toInt(), line.substring(c + 1).toInt());
    }
  } else if (line.startsWith("KE,")) {
    accHandleEvent(line.substring(3));
  }

  Serial.print("<- Mega: ");
  Serial.println(line);

  return true;
}

// Tandai Mega mati jika heartbeat berhenti dan publikasikan status ke STB.
void accUpdateMegaAlive() {
  if (accMegaAlive && millis() - accLastHeartbeat > ACC_MEGA_TIMEOUT_MS) {
    accMegaAlive = false;
    Serial.println("Mega tidak mengirim heartbeat");
  }
  static bool previous = false;
  if (previous != accMegaAlive) {
    if (mqttClient.connected()) mqttClient.publish("home/status/mega", accMegaAlive ? "online" : "offline", true);
    previous = accMegaAlive;
  }
}

// =====================================================
// MQTT -> ARDUINO MEGA
// =====================================================

void sendLamp(int index, int value) {

  Serial2.printf(
    "L%d,%d\n",
    index,
    value ? 1 : 0
  );

  Serial.printf(
    "-> Mega: L%d,%d\n",
    index,
    value ? 1 : 0
  );
}

void sendServo(char axis, int deg) {

  deg = constrain(deg, 0, 180);

  Serial2.printf(
    "S%c,%d\n",
    axis,
    deg
  );

  Serial.printf(
    "-> Mega: S%c,%d\n",
    axis,
    deg
  );
}

void readMegaData() {
  while (Serial2.available()) {
    char c = Serial2.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (megaBuffer.startsWith("LEVEL,")) {
        tankLevel = megaBuffer.substring(6).toInt();
        Serial.printf("Tank Level = %d%%\n", tankLevel);
        publishTankStatus();
      } else if (megaBuffer.startsWith("PUMP,")) {
        tankPumpState = megaBuffer.substring(5).toInt(); publishTankStatus();
      } else if (megaBuffer.startsWith("AUTO,")) {
        tankAutoState = megaBuffer.substring(5).toInt(); publishTankStatus();
      } else if (megaBuffer.startsWith("LIMITS,")) {
        int comma = megaBuffer.indexOf(',', 7);
        if (comma > 0) { tankLowLimit = megaBuffer.substring(7, comma).toInt(); tankHighLimit = megaBuffer.substring(comma + 1).toInt(); }
        publishTankStatus();
      } else if (megaBuffer.startsWith("GAS,")) {
        gasRawValue = megaBuffer.substring(4).toInt(); publishScalar("security/status/gas", gasRawValue); publishTankStatus();
      } else if (megaBuffer.startsWith("FLAME,")) {
        flameValue = megaBuffer.substring(6).toInt(); publishScalar("security/status/flame", flameValue); publishTankStatus();
      } else if (megaBuffer.startsWith("ALARM,")) {
        safAlarm = megaBuffer.substring(6).toInt(); publishScalar("security/status/alarm", safAlarm); publishTankStatus();
      } else if (megaBuffer.startsWith("MUTE,")) {
        muteValue = megaBuffer.substring(5).toInt(); publishScalar("security/status/mute", muteValue); publishTankStatus();
      } else if (megaBuffer.startsWith("K")) {
        accHandleLine(megaBuffer);
      }
      megaBuffer = "";
    } else if (megaBuffer.length() < 180) {
      megaBuffer += c;
    } else {
      megaBuffer = "";
    }
  }
}

void sendPump(bool on) {

  Serial2.printf(
    "P,%d\n",
    on ? 1 : 0
  );

  Serial.printf(
    "-> Mega: P,%d\n",
    on ? 1 : 0
  );
}

// =====================================================
// MQTT COMMANDS DARI STB
// =====================================================
void mqttCallback(char* topicRaw, byte* payload, unsigned int length) {
  String topic(topicRaw), value;
  for (unsigned int i = 0; i < length; i++) value += (char)payload[i];
  value.trim();
  int v = value.toInt() ? 1 : 0;
  if (topic.startsWith("home/command/lamp/")) {
    int id = topic.substring(String("home/command/lamp/").length()).toInt();
    if (id >= 0 && id <= 3) { sendLamp(id, v); char statusTopic[48]; snprintf(statusTopic, sizeof(statusTopic), "home/status/lamp/%d", id); publishScalar(statusTopic, v); }
  } else if (topic == "home/command/servo/x") { int a=constrain(value.toInt(),0,180); sendServo('X',a); publishScalar("home/status/servo/x",a); }
  else if (topic == "home/command/servo/y") { int a=constrain(value.toInt(),0,180); sendServo('Y',a); publishScalar("home/status/servo/y",a); }
  else if (topic == "tank/command/pump") sendPump(v == 1);
  else if (topic == "tank/command/auto") Serial2.printf("A,%d\n", v);
  else if (topic == "tank/command/limits") {
    int lo, hi; if (sscanf(value.c_str(), "%d,%d", &lo, &hi) == 2) Serial2.printf("T,%d,%d\n", lo, hi);
  } else if (topic.startsWith("access/command/door/")) {
    int id = topic.substring(String("access/command/door/").length()).toInt();
    if (id >= 0 && id < ACC_DOOR_COUNT) accSendDoorCommand(id, v);
  } else if (topic == "access/command/rfid-blocked") {
    accRfidBlocked = (v == 1); accSendMode(); publishScalar("access/status/rfid-blocked", v);
  } else if (topic == "security/command/mute") Serial2.printf("MUTE,%d\n", v);
}

void mqttReconnect() {
  if (WiFi.status() != WL_CONNECTED || mqttClient.connected()) return;
  if (millis() - lastMqttAttempt < 3000) return;
  lastMqttAttempt = millis();
  Serial.printf("Connecting MQTT %s:%u...\n", MQTT_HOST, MQTT_PORT);
  bool ok;
  if (strlen(MQTT_USERNAME)) {
    ok = mqttClient.connect("esp32-gateway", MQTT_USERNAME, MQTT_PASSWORD,
      "device/esp32/status", 1, true, "offline");
  } else {
    ok = mqttClient.connect("esp32-gateway", "device/esp32/status", 1, true, "offline");
  }
  if (ok) {
    Serial.println("MQTT connected");
    mqttClient.publish("device/esp32/status", "online", true);
    mqttClient.subscribe("home/command/#"); mqttClient.subscribe("tank/command/#");
    mqttClient.subscribe("access/command/#"); mqttClient.subscribe("security/command/#");
    accSendMode(); accSend("KY"); accPublishState(); publishTankStatus();
    mqttClient.publish("home/status/mega", accMegaAlive ? "online" : "offline", true);
  } else Serial.printf("MQTT failed, state=%d\n", mqttClient.state());
}

// =====================================================
// CAMERA INITIALIZATION
// =====================================================

bool initCamera() {

  Serial.println("Initializing OV7670...");

  camera = new OV7670(
    OV7670::Mode::QQVGA_RGB565,

    SIOD,
    SIOC,
    VSYNC,
    HREF,
    XCLK,
    PCLK,

    D0,
    D1,
    D2,
    D3,
    D4,
    D5,
    D6,
    D7
  );

  if (camera == nullptr) {

    Serial.println("Camera allocation failed!");

    return false;
  }

  Serial.println("OV7670 initialized.");

  Serial.printf(
    "Resolution: %d x %d\n",
    camera->xres,
    camera->yres
  );

  return true;
}

// =====================================================
// CEK ID SENSOR OV7670 (diagnosa SCCB)
// Harapan: PID=0x76, VER=0x73
// =====================================================

void checkCameraID() {
  const uint8_t ADDR = 0x21;
  const uint8_t regs[2] = {0x0A, 0x0B};
  const char* names[2] = {"PID", "VER"};

  for (int i = 0; i < 2; i++) {
    Wire.beginTransmission(ADDR);
    Wire.write(regs[i]);
    uint8_t err = Wire.endTransmission();

    Wire.requestFrom(ADDR, (uint8_t)1);
    int v = Wire.available() ? Wire.read() : -1;

    Serial.printf("%s reg 0x%02X -> err=%d value=0x%02X\n",
                  names[i], regs[i], err, v & 0xFF);
  }
}

// =====================================================
// CAPTURE + JPEG
// =====================================================

bool captureJPEG() {

  if (!camera) {
    Serial.println("Camera NULL");
    return false;
  }

  Serial.println("Capture frame...");

  camera->oneFrame();
    Serial.printf(
    "frame=%p\n",
    I2SCamera::frame
  );

  Serial.println("Frame captured");

  jpegLen = 0;

  Serial.printf(
    "x=%d y=%d\n",
    camera->xres,
    camera->yres
  );

  bool ok = I2SCamera::encodeFrameToJPEG(
      jpegBuffer,
      &jpegLen,
      jpegQuality
  );

  Serial.printf(
      "JPEG Result: %s, Size=%u\n",
      ok ? "OK" : "FAILED",
      (unsigned)jpegLen
  );

  if (!ok || jpegLen == 0) {
      Serial.println("JPEG encoding failed!");
      return false;
  }

  return true;
}

// =====================================================
// WIFI CONNECTION
// =====================================================

bool connectWiFi(unsigned long timeoutMs) {

  Serial.println();
  Serial.println("Connecting to WiFi...");

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(false);

  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long startTime = millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - startTime < timeoutMs
  ) {

    Serial.print(".");
    delay(500);
  }

  if (WiFi.status() == WL_CONNECTED) {

    Serial.println();
    Serial.println("WiFi Connected!");

    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());

    return true;
  }

  Serial.println();
  Serial.println("WiFi Connection Failed!");

  return false;
}

// =====================================================
// HTTP RESPONSE - JPEG
// =====================================================

void sendJPEG(
  WiFiClient& client,
  const uint8_t* data,
  size_t len
) {

  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: image/jpeg");

  client.print("Content-Length: ");
  client.println(len);

  client.println("Access-Control-Allow-Origin: *");
  client.println("Connection: close");
  client.println();

  client.write(data, len);
}

// =====================================================
// CAPTURE ENDPOINT
// http://IP/capture
// =====================================================

void handleCapture(WiFiClient& client) {

  Serial.println("Capture requested");

  if (!captureJPEG()) {

    client.println(
      "HTTP/1.1 500 Internal Server Error"
    );

    client.println("Connection: close");
    client.println();

    return;
  }

  sendJPEG(
    client,
    jpegBuffer,
    jpegLen
  );
}

// =====================================================
// STREAM ENDPOINT
// http://IP/stream
// =====================================================

void handleStream(WiFiClient& client) {

  Serial.println("MJPEG stream started");

  client.println("HTTP/1.1 200 OK");

  client.println(
    "Content-Type: multipart/x-mixed-replace; boundary=frame"
  );

  client.println("Access-Control-Allow-Origin: *");
  client.println("Cache-Control: no-cache");
  client.println("Connection: keep-alive");
  client.println();

  while (client.connected()) {

    // Tetap layani MQTT selama streaming kamera.
    mqttClient.loop();

    // Ambil gambar
    if (!captureJPEG()) {

      delay(30);
      continue;
    }

    // Kirim frame JPEG
    client.print("--frame\r\n");

    client.print(
      "Content-Type: image/jpeg\r\n"
    );

    client.print("Content-Length: ");
    client.print(jpegLen);

    client.print("\r\n\r\n");

    size_t written = client.write(
      jpegBuffer,
      jpegLen
    );

    client.print("\r\n");

    if (written != jpegLen) {
      break;
    }

    yield();
  }

  Serial.println("MJPEG stream stopped");
}

// =====================================================
// HTTP SERVER
// =====================================================

void handleClient() {

  WiFiClient client = server.available();

  if (!client) {
    return;
  }

  client.setTimeout(1500);

  String request = client.readStringUntil('\r');

  client.readStringUntil('\n');

  // Buang HTTP headers
  while (client.connected()) {

    String header = client.readStringUntil('\n');

    if (header == "\r" || header.length() == 0) {
      break;
    }
  }

  Serial.println(request);

  if (request.indexOf("GET /capture") >= 0) {

    handleCapture(client);

  } else if (request.indexOf("GET /stream") >= 0) {

    handleStream(client);

  } else {

    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: text/html");
    client.println("Connection: close");
    client.println();

    client.println(
      "<!DOCTYPE html>"
      "<html><head>"
      "<meta name='viewport' content='width=device-width, initial-scale=1'>"
      "<title>OV7670 Camera</title>"
      "</head><body>"
      "<h2>ESP32 Smart Home Camera</h2>"
      "<img src='/stream' style='width:100%;max-width:640px;'>"
      "<br><br>"
      "<a href='/capture'>Capture Image</a>"
      "</body></html>"
    );
  }

  if (client.connected()) {
    client.stop();
  }
}

// =====================================================
// SETUP
// =====================================================

void setup() {
  Serial.begin(115200);

  httpPush.setReuse(true);
  httpPush.setTimeout(5000);
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);
  mqttClient.setBufferSize(512);
  mqttClient.setKeepAlive(20);
  mqttClient.setSocketTimeout(3);

  Serial.printf(
    "PSRAM: %s\n",
    psramFound() ? "YES" : "NO"
  );

  Serial2.begin(
    9600,
    SERIAL_8N1,
    MEGA_RX_PIN,
    MEGA_TX_PIN
  );

  delay(1000);

  Serial.println();
  Serial.println("==============================");
  Serial.println("SMART HOME");
  Serial.println("==============================");

  // CAMERA
  if (!initCamera()) {

    Serial.println("Camera initialization failed!");

    while (true) {
      delay(1000);
    }
  }

  // WIFI
  bool wifiConnected = connectWiFi(15000);

  if (wifiConnected) mqttReconnect();

  // HTTP SERVER
  server.begin();

  Serial.println();
  Serial.println("==============================");

  if (WiFi.status() == WL_CONNECTED) {

    Serial.print("Camera Page: http://");
    Serial.println(WiFi.localIP());

    Serial.print("Stream: http://");
    Serial.print(WiFi.localIP());
    Serial.println("/stream");

    Serial.print("Capture: http://");
    Serial.print(WiFi.localIP());
    Serial.println("/capture");

  } else {

    Serial.println("Camera server waiting for WiFi...");
  }

  previousWiFiStatus = (WiFi.status() == WL_CONNECTED);

  Serial.println("==============================");
  Serial.printf("JPEG available: %s\n", JPEGEncoderWrapper::available() ? "YES" : "NO");
  checkCameraID();
}

// =====================================================
// LOOP
// =====================================================

void loop() {

  bool wifiConnected = (
    WiFi.status() == WL_CONNECTED
  );

  // WIFI RECONNECT
  if (!wifiConnected) {

    if (millis() - lastWiFiAttempt >= 10000) {

      lastWiFiAttempt = millis();

      Serial.println("Reconnecting WiFi...");

      WiFi.reconnect();
    }
  }

  // DETEKSI WIFI KEMBALI TERHUBUNG
  wifiConnected = (WiFi.status() == WL_CONNECTED);

  if (wifiConnected && !previousWiFiStatus) {

    Serial.println("WiFi reconnected!");

    Serial.print("IP Address: ");
    Serial.println(WiFi.localIP());
  }

  previousWiFiStatus = wifiConnected;

  // MQTT reconnect dan keepalive.
  if (wifiConnected) {
    if (!mqttClient.connected()) mqttReconnect();
    else mqttClient.loop();
  }

// Kirim frame ke server tiap ~200 ms

if (wifiConnected && millis() - lastPush >= 500) {
  lastPush = millis();
  pushFrame();
}

// handleClient();  // dinonaktifkan: web server lokal memblokir loop saat /stream dibuka
  readMegaData();
  accUpdateMegaAlive();   // AKSES RFID: pantau heartbeat Mega

  delay(2);
}