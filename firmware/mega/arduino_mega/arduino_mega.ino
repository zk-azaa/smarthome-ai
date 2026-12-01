/*
  Arduino Mega = otak utama: 4 relay lampu + 2 servo (pan/tilt) + pompa tangki
                             + akses RFID (pintu utama, gerbang, pintu kamar, pintu belakang)

  Pin:
    Relay lampu : 22 (Tamu), 23 (Kamar), 24 (Dapur), 25 (Teras)
    Servo X     : 7   (horizontal / pan)
    Servo Y     : 6   (vertikal / tilt)
    Pompa       : 26
    Ultrasonik  : TRIG 30, ECHO 31
    Serial1 RX  : 19  <- ESP32 GPIO17 (TX2)
    Serial1 TX  : 18  -> ESP32 GPIO16 (RX2)  (5V -> 3.3V: pakai pembagi tegangan!)

  Pin sensor keselamatan:
    Sensor asap MQ (MQ-2)  : AO -> A0, VCC 5V, GND
    Flame sensor HL-01     : DO -> 33, VCC 5V, GND
    Buzzer alarm           : memakai buzzer RFID di pin 32

  Pin akses RFID:
    MFRC522     : SS 53, RST 49, SCK 52, MOSI 51, MISO 50, 3.3V, GND
                  (SCK/MOSI/SS/RST dari Mega ke modul: pakai pembagi tegangan 5V -> 3.3V)
    Relay Pintu Utama : 27
    Servo Gerbang     : 9   (0 = tutup, 180 = buka)
    LED Pintu Kamar   : 28  (lewat resistor 150-220 ohm)
    LED Pintu Belakang: 29  (lewat resistor 150-220 ohm)

  Perintah dari ESP32:
    L<i>,<0|1>   lampu
    SX,<deg> SY,<deg>   servo
    P,<0|1>      pompa manual
    A,<0|1>      mode otomatis pompa
    T,<low>,<high>   batas otomatis (disimpan di EEPROM; 5 <= low, high <= 95, selisih >= 10)

    Akses RFID (semua berawalan K):
    KD,<id>,<0|1>   buka (1) / kunci (0) satu pintu
    KM,<0|1>        mode kunci RFID (1 = RFID diblokir, 0 = diizinkan)
    KY              minta status semua pintu
    id pintu: 0 Gerbang Depan, 1 Pintu Utama, 2 Pintu Kamar, 3 Pintu Belakang

  Sensor keselamatan:
    MUTE,<0|1>    (dari ESP32) bungkam buzzer alarm; otomatis lepas saat alarm selesai
    GAS,<0-1023>  nilai mentah sensor MQ
    FLAME,<0|1>   api terdeteksi
    ALARM,<0-3>   0 aman, 1 asap/gas, 2 api, 3 keduanya
    MUTE,<0|1>    (ke ESP32) status bungkam

  Laporan ke ESP32 (tiap 2 detik dan saat berubah):
    LEVEL,<0-100>  atau LEVEL,-1 (sensor error)
    PUMP,<0|1>     status pompa yang SEBENARNYA
    AUTO,<0|1>     status mode otomatis
    LIMITS,<low>,<high>   batas otomatis yang sedang berlaku

    Akses RFID:
    KR              Mega baru menyala
    KH              heartbeat tiap 2 detik
    KS,<id>,<0|1>   status pintu terkini
    KE,<uid>,<nama>,<pintu>,<hasil>   hasil scan kartu (DIBUKA | MODE_KUNCI | TIDAK_DIKENAL)

  Pengaman pompa (selalu aktif, juga saat manual):
    - mati di level >= PUMP_CUTOFF_PCT
    - mati setelah menyala terus PUMP_MAX_MS
    - tidak mau menyala / langsung mati kalau sensor error
    - mode otomatis selalu MATI setelah boot, dan dimatikan kalau pompa kena batas waktu
*/
#include <Servo.h>
#include <EEPROM.h>
#include <SPI.h>
#include <MFRC522.h>   // Library Manager: "MFRC522" oleh GithubCommunity
// Deklarasi tipe kartu RFID
struct AccCard {
  const char* uid;
  const char* name;
  uint8_t mask;
};


const uint8_t RELAY_PINS[4] = { 22, 23, 24, 25 };
const bool RELAY_ACTIVE_LOW = false;

const uint8_t SERVO_X_PIN = 7;
const uint8_t SERVO_Y_PIN = 6;
const uint8_t PUMP_PIN = 26;
const uint8_t TRIG_PIN = 30;
const uint8_t ECHO_PIN = 31;

// ---- KALIBRASI TANGKI: kosong 45 cm, penuh 20 cm ----
const float TANK_EMPTY_CM = 45.0;  // jarak sensor ke dasar saat tangki kosong
const float TANK_FULL_CM = 20.0;     // jarak sensor ke permukaan saat tangki penuh

// ---- Pompa ----
const int PUMP_CUTOFF_PCT = 98;                // pengaman mutlak
// Batas otomatis bisa diubah dari dashboard (perintah T,low,high) dan disimpan di EEPROM.
const int DEFAULT_LOW_PCT = 20;                // otomatis: nyala di <= ini
const int DEFAULT_HIGH_PCT = 90;               // otomatis: mati di >= ini
const int LIMIT_MIN_LOW = 5;                   // batas bawah tidak boleh di bawah ini
const int LIMIT_MAX_HIGH = 95;                 // batas atas tidak boleh di atas ini (harus < cut-off)
const int LIMIT_MIN_GAP = 10;                  // jarak minimal antara bawah dan atas
const int EEPROM_ADDR = 0;                     // [0]=magic, [1]=low, [2]=high
const uint8_t EEPROM_MAGIC = 0x7A;
int autoLow = DEFAULT_LOW_PCT;
int autoHigh = DEFAULT_HIGH_PCT;
const unsigned long PUMP_MAX_MS = 600000UL;    // 10 menit
const unsigned long SENSE_INTERVAL = 1000;     // baca sensor tiap 1 detik
const unsigned long REPORT_INTERVAL = 2000;    // lapor ke ESP32 tiap 2 detik
const uint8_t SENSOR_FAIL_LIMIT = 3;           // gagal berturut-turut sebelum dianggap error

const int SERVO_STEP = 3;
const unsigned long SERVO_DELAY = 15;

Servo servoX, servoY;
int targetX = 90, targetY = 90;
int currentX = 90, currentY = 90;
unsigned long lastStep = 0;

int tankLevel = -1;  // -1 = belum ada data / sensor error
uint8_t sensorFails = SENSOR_FAIL_LIMIT;
bool pumpOn = false;
bool autoMode = false;
unsigned long pumpStart = 0;
unsigned long lastSense = 0;
unsigned long lastReport = 0;
bool statusDirty = false;

char buf[24];
uint8_t len = 0;

// ------------------------------------------------------------------
// Lampu
// ------------------------------------------------------------------
void setRelay(int index, bool on) {
  if (index < 0 || index > 3) return;
  digitalWrite(RELAY_PINS[index], (on ^ RELAY_ACTIVE_LOW) ? HIGH : LOW);
  Serial.print("Lampu ");
  Serial.print(index);
  Serial.println(on ? " ON" : " OFF");
}

// ------------------------------------------------------------------
// Sensor level
// ------------------------------------------------------------------
// Satu pembacaan jarak (cm). -1 kalau tidak ada echo / di luar jangkauan.
float readDistanceOnce() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) return -1;  // tidak ada echo (sensor lepas / terlalu jauh)

  float d = duration * 0.0343 / 2.0;
  if (d < 2.0) return -1;  // di bawah jangkauan minimum sensor
  return d;
}

// Median dari 5 sampel. Mengembalikan persen 0-100, atau -1 kalau gagal.
int readLevelPercent() {
  float s[5];
  uint8_t n = 0;

  for (uint8_t i = 0; i < 5; i++) {
    float d = readDistanceOnce();
    if (d > 0) s[n++] = d;
    delay(30);
  }
  if (n < 3) return -1;  // terlalu banyak yang gagal

  for (uint8_t i = 1; i < n; i++) {  // insertion sort
    float v = s[i];
    int j = i - 1;
    while (j >= 0 && s[j] > v) {
      s[j + 1] = s[j];
      j--;
    }
    s[j + 1] = v;
  }
  float median = s[n / 2];

  Serial.print("Jarak Ultrasonik = ");
  Serial.print(median);
  Serial.println(" cm");

  float pct = (TANK_EMPTY_CM - median) / (TANK_EMPTY_CM - TANK_FULL_CM) * 100.0;
  return constrain((int)(pct + 0.5), 0, 100);
}

// ------------------------------------------------------------------
// Pompa
// ------------------------------------------------------------------
void setPump(bool on, const char* reason) {
  if (on) {
    if (tankLevel < 0) {
      Serial.println("Pompa DITOLAK: sensor error");
      on = false;
    } else if (tankLevel >= PUMP_CUTOFF_PCT) {
      Serial.println("Pompa DITOLAK: tangki sudah penuh");
      on = false;
    }
  }

  if (on && !pumpOn) pumpStart = millis();
  if (on != pumpOn) statusDirty = true;

  pumpOn = on;
  digitalWrite(PUMP_PIN, on ? HIGH : LOW);

  Serial.print(on ? "Pompa ON  (" : "Pompa OFF (");
  Serial.print(reason);
  Serial.println(")");
  statusDirty = true;  // laporkan status sebenarnya, termasuk kalau perintah ditolak
}

void setAuto(bool on) {
  autoMode = on;
  statusDirty = true;
  Serial.println(on ? "Mode otomatis ON" : "Mode otomatis OFF");
  if (!on && pumpOn) setPump(false, "otomatis dimatikan");
}

// Dijalankan di setiap loop: pengaman selalu menang atas perintah apa pun.
void runPumpSafety() {
  if (!pumpOn) return;

  if (tankLevel < 0) {
    setPump(false, "sensor error");
  } else if (tankLevel >= PUMP_CUTOFF_PCT) {
    setPump(false, "cut-off penuh");
  } else if (millis() - pumpStart >= PUMP_MAX_MS) {
    setPump(false, "batas waktu 10 menit");
    if (autoMode) setAuto(false);  // jangan nyala lagi sendiri
  }
}

// Dijalankan setelah tiap pembacaan sensor.
void runAutoLogic() {
  if (!autoMode || tankLevel < 0) return;

  if (!pumpOn && tankLevel <= autoLow) {
    setPump(true, "otomatis: level rendah");
  } else if (pumpOn && tankLevel >= autoHigh) {
    setPump(false, "otomatis: level cukup");
  }
}

bool limitsValid(int lo, int hi) {
  return lo >= LIMIT_MIN_LOW && hi <= LIMIT_MAX_HIGH && hi - lo >= LIMIT_MIN_GAP;
}

void loadLimits() {
  if (EEPROM.read(EEPROM_ADDR) == EEPROM_MAGIC) {
    int lo = EEPROM.read(EEPROM_ADDR + 1);
    int hi = EEPROM.read(EEPROM_ADDR + 2);
    if (limitsValid(lo, hi)) {
      autoLow = lo;
      autoHigh = hi;
    }
  }
}

void setLimits(int lo, int hi) {
  if (!limitsValid(lo, hi)) {
    Serial.println("Batas ditolak (tidak valid)");
    statusDirty = true;  // laporkan nilai yang sebenarnya berlaku
    return;
  }
  autoLow = lo;
  autoHigh = hi;
  EEPROM.update(EEPROM_ADDR, EEPROM_MAGIC);
  EEPROM.update(EEPROM_ADDR + 1, lo);
  EEPROM.update(EEPROM_ADDR + 2, hi);
  statusDirty = true;
  Serial.print("Batas otomatis: ");
  Serial.print(lo);
  Serial.print("% - ");
  Serial.print(hi);
  Serial.println("%");
}

void sendSafetyStatus();  // didefinisikan di bagian sensor keselamatan

void sendStatus() {
  Serial1.print("LEVEL,");
  Serial1.println(tankLevel);
  Serial1.print("PUMP,");
  Serial1.println(pumpOn ? 1 : 0);
  Serial1.print("AUTO,");
  Serial1.println(autoMode ? 1 : 0);
  Serial1.print("LIMITS,");
  Serial1.print(autoLow);
  Serial1.print(",");
  Serial1.println(autoHigh);

  sendSafetyStatus();
}

// ==================================================================
// AKSES RFID
// RFID MFRC522, Pintu Utama (relay), Gerbang (servo 0-180),
// Pintu Kamar dan Pintu Belakang (LED simulasi).
// Keputusan akses dibuat di sini, jadi kartu tetap bekerja walau WiFi mati.
// ==================================================================

// ---- Link ke ESP (port yang sama dengan fitur lama) ----
#define ACC_LINK           Serial1

// ---- Pin (sudah dicek tidak bentrok dengan pin di atas) ----
#define ACC_PIN_RFID_SS         53
#define ACC_PIN_RFID_RST        49
// SCK = 52, MOSI = 51, MISO = 50 (SPI hardware Mega, tidak bisa diganti)
#define ACC_PIN_RELAY_UTAMA     27
#define ACC_PIN_SERVO_GERBANG    9
#define ACC_PIN_LED_KAMAR       28
#define ACC_PIN_LED_BELAKANG    29

// ---- Pengaturan ----
#define ACC_RELAY_ACTIVE_LOW    true   // relay pintu utama. Lampu di atas memakai pengaturan sendiri
#define ACC_SERVO_CLOSED_DEG    0
#define ACC_SERVO_OPEN_DEG      180
#define ACC_SERVO_STEP_DEG      3      // derajat per langkah (gerakan halus)
#define ACC_SERVO_STEP_MS       15     // jeda antar langkah
#define ACC_HEARTBEAT_MS        2000
#define ACC_SCAN_COOLDOWN_MS    1500   // cegah satu kartu terbaca berulang
#define ACC_PIN_BUZZER          32

// Kunci otomatis setelah dibuka lewat kartu RFID (milidetik).
// Pintu yang dibuka dari dashboard TIDAK dikunci otomatis.
const unsigned long ACC_AUTO_RELOCK_MS[4] = {
  15000,  // 0 Gerbang Depan
  5000,   // 1 Pintu Utama
  5000,   // 2 Pintu Kamar
  5000    // 3 Pintu Belakang
};

// ---- Daftar kartu ----
// uid  : hex huruf besar tanpa spasi (lihat Serial Monitor saat kartu di-scan)
// mask : bit0 = Gerbang, bit1 = Pintu Utama, bit2 = Pintu Kamar, bit3 = Pintu Belakang
// nama : tanpa koma dan tanpa karakter |


const AccCard ACC_CARDS[] = {
  {"EE249DAA", "Pemilik", 0b1111},   // GANTI dengan UID kartu Anda
  {"DE759DAA", "idoo",    0b0011},   // GANTI dengan UID kartu Anda
};
const uint8_t ACC_CARD_COUNT = sizeof(ACC_CARDS) / sizeof(ACC_CARDS[0]);

// ---- State ----
enum AccDoor : uint8_t {
  ACC_GERBANG = 0, ACC_UTAMA = 1, ACC_KAMAR = 2, ACC_BELAKANG = 3, ACC_DOOR_COUNT = 4
};

const char* const ACC_DOOR_NAME[ACC_DOOR_COUNT] = {
  "Gerbang Depan", "Pintu Utama", "Pintu Kamar", "Pintu Belakang"
};

MFRC522 accRfid(ACC_PIN_RFID_SS, ACC_PIN_RFID_RST);
Servo accGateServo;

bool accDoorOpen[ACC_DOOR_COUNT]           = {false, false, false, false};
unsigned long accRelockAt[ACC_DOOR_COUNT]  = {0, 0, 0, 0};   // 0 = tidak ada kunci otomatis

bool accRfidBlocked = false;   // aman: RFID diblokir sampai dashboard mengizinkan

int accServoAngle  = ACC_SERVO_CLOSED_DEG;
int accServoTarget = ACC_SERVO_CLOSED_DEG;
unsigned long accLastServoStep = 0;

unsigned long accLastScan = 0;
unsigned long accLastHeartbeat = 0;
unsigned long accLastReaderCheck = 0;

// ---- Kirim ke ESP ----
void accSendState(uint8_t id) {
  ACC_LINK.print("KS,");
  ACC_LINK.print(id);
  ACC_LINK.print(",");
  ACC_LINK.println(accDoorOpen[id] ? 1 : 0);
}

void accSendAllState() {
  for (uint8_t i = 0; i < ACC_DOOR_COUNT; i++) accSendState(i);
}

// ---- Output perangkat ----
void accWriteRelay(bool on) {
  digitalWrite(ACC_PIN_RELAY_UTAMA, (on ^ ACC_RELAY_ACTIVE_LOW) ? HIGH : LOW);
}

void accApplyOutput(uint8_t id, bool open) {
  switch (id) {
    case ACC_GERBANG:   accServoTarget = open ? ACC_SERVO_OPEN_DEG : ACC_SERVO_CLOSED_DEG; break;
    case ACC_UTAMA:     accWriteRelay(open); break;
    case ACC_KAMAR:     digitalWrite(ACC_PIN_LED_KAMAR, open ? HIGH : LOW); break;
    case ACC_BELAKANG:  digitalWrite(ACC_PIN_LED_BELAKANG, open ? HIGH : LOW); break;
  }
}

void accSetDoor(uint8_t id, bool open, bool fromRfid) {
  if (id >= ACC_DOOR_COUNT) return;

  accDoorOpen[id] = open;
  accRelockAt[id] = (open && fromRfid) ? millis() + ACC_AUTO_RELOCK_MS[id] : 0;

  accApplyOutput(id, open);
  accSendState(id);

  Serial.print(ACC_DOOR_NAME[id]);
  Serial.println(open ? ": TERBUKA" : ": TERKUNCI");
}

// Gerakkan servo gerbang bertahap tanpa memblokir loop
void accUpdateServo() {
  if (accServoAngle == accServoTarget) return;
  if (millis() - accLastServoStep < ACC_SERVO_STEP_MS) return;

  accLastServoStep = millis();

  if (accServoAngle < accServoTarget) {
    accServoAngle = min(accServoAngle + ACC_SERVO_STEP_DEG, accServoTarget);
  } else {
    accServoAngle = max(accServoAngle - ACC_SERVO_STEP_DEG, accServoTarget);
  }

  accGateServo.write(accServoAngle);
}

void accUpdateAutoRelock() {
  for (uint8_t i = 0; i < ACC_DOOR_COUNT; i++) {
    if (accDoorOpen[i] && accRelockAt[i] != 0 && (long)(millis() - accRelockAt[i]) >= 0) {
      accSetDoor(i, false, false);
    }
  }
}

// ---- Perintah dari ESP (baris berawalan "K") ----
void accHandleLine(const char* line) {
  if (strncmp(line, "KD,", 3) == 0) {
    const char* comma = strchr(line + 3, ',');
    if (!comma) return;
    int id = atoi(line + 3);
    int val = atoi(comma + 1);
    if (id >= 0 && id < ACC_DOOR_COUNT) accSetDoor((uint8_t)id, val == 1, false);

  } else if (strncmp(line, "KM,", 3) == 0) {
    accRfidBlocked = (atoi(line + 3) == 1);
    Serial.println(accRfidBlocked ? "Mode kunci RFID: AKTIF (diblokir)" : "Mode kunci RFID: MATI (diizinkan)");

  } else if (strcmp(line, "KY") == 0) {
    accSendAllState();
  }
}

// ---- RFID ----
void accUidToString(char* out) {
  static const char HEX_CHARS[] = "0123456789ABCDEF";
  uint8_t n = accRfid.uid.size;
  for (uint8_t i = 0; i < n; i++) {
    out[i * 2]     = HEX_CHARS[accRfid.uid.uidByte[i] >> 4];
    out[i * 2 + 1] = HEX_CHARS[accRfid.uid.uidByte[i] & 0x0F];
  }
  out[n * 2] = '\0';
}

const AccCard* accFindCard(const char* uid) {
  for (uint8_t i = 0; i < ACC_CARD_COUNT; i++) {
    if (strcmp(ACC_CARDS[i].uid, uid) == 0) return &ACC_CARDS[i];
  }
  return nullptr;
}

void accSendEvent(const char* uid, const char* name, const char* door, const char* result) {
  ACC_LINK.print("KE,");
  ACC_LINK.print(uid);
  ACC_LINK.print(",");
  ACC_LINK.print(name);
  ACC_LINK.print(",");
  ACC_LINK.print(door);
  ACC_LINK.print(",");
  ACC_LINK.println(result);
}

// Susun label pintu dari mask, contoh: "Gerbang Depan+Pintu Utama"
void accBuildDoorLabel(uint8_t mask, char* out, size_t size) {
  if (mask == 0b1111) {
    strncpy(out, "Semua pintu", size);
    out[size - 1] = '\0';
    return;
  }

  out[0] = '\0';
  for (uint8_t i = 0; i < ACC_DOOR_COUNT; i++) {
    if (mask & (1 << i)) {
      if (out[0] != '\0') strncat(out, "+", size - strlen(out) - 1);
      strncat(out, ACC_DOOR_NAME[i], size - strlen(out) - 1);
    }
  }
}


// ---- Suara buzzer RFID ----

// RFID diterima: dua nada naik
void accBuzzerAccepted() {
  tone(ACC_PIN_BUZZER, 523); // C5
  delay(150);
  noTone(ACC_PIN_BUZZER);
  delay(70);

  tone(ACC_PIN_BUZZER, 659); // E5
  delay(250);
  noTone(ACC_PIN_BUZZER);
}

void accBuzzerRejected() {
  tone(ACC_PIN_BUZZER, 392); // G4
  delay(180);
  noTone(ACC_PIN_BUZZER);
  delay(70);

  tone(ACC_PIN_BUZZER, 330); // E4
  delay(180);
  noTone(ACC_PIN_BUZZER);
  delay(70);

  tone(ACC_PIN_BUZZER, 262); // C4
  delay(350);
  noTone(ACC_PIN_BUZZER);
}


void accHandleCard() {
  char uid[21];
  accUidToString(uid);

  Serial.print("Kartu terbaca, UID: ");
  Serial.println(uid);

  const AccCard* card = accFindCard(uid);

  // RFID diblokir oleh dashboard
  if (accRfidBlocked) {
    Serial.println("Ditolak: mode kunci RFID aktif");

    accBuzzerRejected();

    accSendEvent(
      uid,
      card ? card->name : "Tidak dikenal",
      "-",
      "MODE_KUNCI"
    );

    return;
  }

  // Kartu tidak terdaftar
  if (!card || card->mask == 0) {
    Serial.println("Ditolak: kartu tidak terdaftar");

    accBuzzerRejected();

    accSendEvent(
      uid,
      "Tidak dikenal",
      "-",
      "TIDAK_DIKENAL"
    );

    return;
  }

  // Kartu valid: buka pintu sesuai hak akses
  for (uint8_t i = 0; i < ACC_DOOR_COUNT; i++) {
    if (card->mask & (1 << i)) {
      accSetDoor(i, true, true);
    }
  }

  // Bunyi tanda akses diterima
  accBuzzerAccepted();

  char label[48];
  accBuildDoorLabel(card->mask, label, sizeof(label));

  Serial.print("Akses diberikan: ");
  Serial.print(card->name);
  Serial.print(" -> ");
  Serial.println(label);

  accSendEvent(uid, card->name, label, "DIBUKA");
}

void accPollRfid() {
  if (millis() - accLastScan < ACC_SCAN_COOLDOWN_MS) return;
  if (!accRfid.PICC_IsNewCardPresent()) return;
  if (!accRfid.PICC_ReadCardSerial()) return;

  accLastScan = millis();
  accHandleCard();

  accRfid.PICC_HaltA();
  accRfid.PCD_StopCrypto1();
}

// Jika modul RFID terlepas atau hang, coba inisialisasi ulang
void accCheckReader() {
  if (millis() - accLastReaderCheck < 5000) return;
  accLastReaderCheck = millis();

  byte v = accRfid.PCD_ReadRegister(MFRC522::VersionReg);
  if (v == 0x00 || v == 0xFF) {
    Serial.println("PERINGATAN: modul RFID tidak terdeteksi, cek kabel dan catu 3.3V");
    accRfid.PCD_Init();
  }
}

// ---- Dipanggil dari setup() dan loop() ----
void accSetup() {
  //buzzer
  pinMode(ACC_PIN_BUZZER, OUTPUT);
  noTone(ACC_PIN_BUZZER);

  // Relay: set level mati SEBELUM pin dijadikan output agar tidak berkedip saat boot
  accWriteRelay(false);
  pinMode(ACC_PIN_RELAY_UTAMA, OUTPUT);
  accWriteRelay(false);



  digitalWrite(ACC_PIN_LED_KAMAR, LOW);
  digitalWrite(ACC_PIN_LED_BELAKANG, LOW);
  pinMode(ACC_PIN_LED_KAMAR, OUTPUT);
  pinMode(ACC_PIN_LED_BELAKANG, OUTPUT);

  accGateServo.attach(ACC_PIN_SERVO_GERBANG);
  accGateServo.write(ACC_SERVO_CLOSED_DEG);

  SPI.begin();
  accRfid.PCD_Init();

  Serial.print("Versi modul RFID: 0x");
  Serial.println(accRfid.PCD_ReadRegister(MFRC522::VersionReg), HEX);
  Serial.println("Akses: semua pintu terkunci, mode kunci RFID AKTIF sampai dashboard mengizinkan.");

  ACC_LINK.println("KR");
  accSendAllState();
}

void accLoop() {
  accPollRfid();
  accUpdateAutoRelock();
  accUpdateServo();
  accCheckReader();

  if (millis() - accLastHeartbeat >= ACC_HEARTBEAT_MS) {
    accLastHeartbeat = millis();
    ACC_LINK.println("KH");
  }
}

// ==================================================================
// SENSOR KESELAMATAN: asap/gas (MQ) dan api (HL-01)
// Alarm diputuskan di sini, jadi buzzer tetap bunyi walau WiFi mati.
// ==================================================================
const uint8_t MQ_PIN = A0;
const uint8_t FLAME_PIN = 33;

// HL-01: umumnya DO = LOW saat api terdeteksi (LED di modul menyala).
// Kalau di modulmu kebalikannya, ubah jadi false.
const bool FLAME_ACTIVE_LOW = true;

// Nilai mentah MQ (0-1023). WAJIB dikalibrasi: lihat angka GAS di Serial Monitor
// saat udara bersih, lalu set ambang kira-kira 2x lipatnya.
const int GAS_ALARM_RAW = 400;   // alarm menyala di >= ini
const int GAS_CLEAR_RAW = 350;   // alarm mati di <= ini (histeresis)
const unsigned long MQ_WARMUP_MS = 30000UL;      // MQ butuh pemanasan, alarm asap ditahan dulu
const unsigned long SAFETY_SENSE_MS = 250;
const uint8_t FLAME_CONFIRM = 3;                 // 3 pembacaan berturut-turut (anti kedip)
const unsigned long FLAME_HOLD_MS = 5000;        // api berkedip, tahan status 5 detik
const unsigned long ALARM_BEEP_MS = 300;

int gasRaw = 0;
bool gasAlarm = false;
bool flameDetected = false;
bool alarmMuted = false;
bool alarmWasOn = false;
uint8_t flameCount = 0;
unsigned long flameLastSeen = 0;
unsigned long lastSafetySense = 0;
unsigned long lastAlarmBeep = 0;
bool alarmBeepState = false;

int alarmCode() {
  return (gasAlarm ? 1 : 0) | (flameDetected ? 2 : 0);
}

void safetySetup() {
  pinMode(FLAME_PIN, FLAME_ACTIVE_LOW ? INPUT_PULLUP : INPUT);  // kabel lepas = dianggap aman
}

void sendSafetyStatus() {
  Serial1.print("GAS,");
  Serial1.println(gasRaw);
  Serial1.print("FLAME,");
  Serial1.println(flameDetected ? 1 : 0);
  Serial1.print("ALARM,");
  Serial1.println(alarmCode());
  Serial1.print("MUTE,");
  Serial1.println(alarmMuted ? 1 : 0);
}

void updateSafety() {
  if (millis() - lastSafetySense < SAFETY_SENSE_MS) return;
  lastSafetySense = millis();

  // ---- MQ: rata-rata 8 sampel ----
  long sum = 0;
  for (uint8_t i = 0; i < 8; i++) sum += analogRead(MQ_PIN);
  gasRaw = (int)(sum / 8);

  if (millis() >= MQ_WARMUP_MS) {
    if (!gasAlarm && gasRaw >= GAS_ALARM_RAW) {
      gasAlarm = true;
      Serial.print("ALARM: asap/gas terdeteksi, nilai ");
      Serial.println(gasRaw);
    } else if (gasAlarm && gasRaw <= GAS_CLEAR_RAW) {
      gasAlarm = false;
      Serial.println("Asap/gas kembali normal");
    }
  }

  // ---- HL-01 ----
  bool raw = (digitalRead(FLAME_PIN) == (FLAME_ACTIVE_LOW ? LOW : HIGH));
  if (raw) {
    if (flameCount < FLAME_CONFIRM) flameCount++;
  } else {
    flameCount = 0;
  }
  if (flameCount >= FLAME_CONFIRM) flameLastSeen = millis();

  bool flameNow = (flameLastSeen != 0) && (millis() - flameLastSeen < FLAME_HOLD_MS);
  if (flameNow != flameDetected) {
    flameDetected = flameNow;
    Serial.println(flameDetected ? "ALARM: api terdeteksi" : "Api tidak terdeteksi lagi");
  }

  // ---- Perubahan status alarm ----
  bool alarmOn = (alarmCode() != 0);
  if (alarmOn != alarmWasOn) {
    alarmWasOn = alarmOn;
    if (!alarmOn) alarmMuted = false;   // alarm selesai: bungkam dilepas
    statusDirty = true;
  }

  static int lastCode = 0;
  if (alarmCode() != lastCode) {
    lastCode = alarmCode();
    statusDirty = true;
  }
}

// Bunyi putus-putus: nada lebih tinggi untuk api
void runAlarmBuzzer() {
  if (!alarmWasOn || alarmMuted) {
    if (alarmBeepState) {
      noTone(ACC_PIN_BUZZER);
      alarmBeepState = false;
    }
    return;
  }

  if (millis() - lastAlarmBeep >= ALARM_BEEP_MS) {
    lastAlarmBeep = millis();
    alarmBeepState = !alarmBeepState;
    if (alarmBeepState) tone(ACC_PIN_BUZZER, flameDetected ? 2000 : 1000);
    else noTone(ACC_PIN_BUZZER);
  }
}

// ------------------------------------------------------------------
// Perintah dari ESP32
// ------------------------------------------------------------------
void handleCommand(const char* cmd) {

  // Pesan akses RFID berawalan K ditangani modul akses
  if (cmd[0] == 'K') {
    accHandleLine(cmd);
    return;
  }

  if (strncmp(cmd, "MUTE,", 5) == 0) {
    alarmMuted = (atoi(cmd + 5) == 1) && alarmWasOn;
    statusDirty = true;
    Serial.println(alarmMuted ? "Buzzer alarm dibungkam" : "Buzzer alarm aktif");
    return;
  }

  Serial.print("COMMAND FROM ESP32: ");
  Serial.println(cmd);
  int a, b;

  if (sscanf(cmd, "L%d,%d", &a, &b) == 2) {
    setRelay(a, b != 0);

  } else if (sscanf(cmd, "SX,%d", &a) == 1) {
    targetX = constrain(180 - a, 0, 180);

  } else if (sscanf(cmd, "SY,%d", &a) == 1) {
    targetY = constrain(a, 0, 180);

  } else if (sscanf(cmd, "P,%d", &a) == 1) {
    setPump(a != 0, "manual");

  } else if (sscanf(cmd, "A,%d", &a) == 1) {
    setAuto(a != 0);

  } else if (sscanf(cmd, "T,%d,%d", &a, &b) == 2) {
    setLimits(a, b);

  } else {
    Serial.print("Perintah tidak dikenal: ");
    Serial.println(cmd);
  }
}

void readLink() {
  while (Serial1.available()) {
    char c = Serial1.read();

    if (c == '\r') continue;

    if (c == '\n') {
      buf[len] = '\0';
      if (len > 0) handleCommand(buf);
      len = 0;

    } else if (len < sizeof(buf) - 1) {
      buf[len++] = c;

    } else {
      len = 0;  // baris terlalu panjang, buang
    }
  }
}

void updateServos() {
  if (millis() - lastStep < SERVO_DELAY) return;
  lastStep = millis();

  if (currentX != targetX) {
    currentX += constrain(targetX - currentX, -SERVO_STEP, SERVO_STEP);
    servoX.write(currentX);
  }
  if (currentY != targetY) {
    currentY += constrain(targetY - currentY, -SERVO_STEP, SERVO_STEP);
    servoY.write(currentY);
  }
}

void updateTank() {
  if (millis() - lastSense >= SENSE_INTERVAL) {
    lastSense = millis();

    int level = readLevelPercent();
    if (level < 0) {
      if (sensorFails < SENSOR_FAIL_LIMIT) sensorFails++;
      if (sensorFails >= SENSOR_FAIL_LIMIT) tankLevel = -1;
    } else {
      sensorFails = 0;
      tankLevel = level;
    }

    runPumpSafety();
    runAutoLogic();
  }

  if (statusDirty || millis() - lastReport >= REPORT_INTERVAL) {
    lastReport = millis();
    statusDirty = false;
    sendStatus();
  }
}

// ------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  Serial1.begin(9600);
  loadLimits();

  // pompa mati SEBELUM jadi output
  digitalWrite(PUMP_PIN, LOW);
  pinMode(PUMP_PIN, OUTPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  for (uint8_t i = 0; i < 4; i++) {
    digitalWrite(RELAY_PINS[i], RELAY_ACTIVE_LOW ? HIGH : LOW);
    pinMode(RELAY_PINS[i], OUTPUT);
  }

  servoX.attach(SERVO_X_PIN);
  servoY.attach(SERVO_Y_PIN);
  servoX.write(currentX);
  servoY.write(currentY);

  safetySetup();  // sensor asap + api
  accSetup();   // AKSES RFID

  Serial.println("Mega siap.");
}

void loop() {
  readLink();
  updateServos();
  updateTank();
  runPumpSafety();  // dicek tiap putaran, bukan hanya tiap detik
  accLoop();        // AKSES RFID
  updateSafety();   // sensor asap + api
  runAlarmBuzzer();
}