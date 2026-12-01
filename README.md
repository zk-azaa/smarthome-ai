# Smart Home Lokal — migrasi dari Blynk ke STB

Paket ini memindahkan jalur kontrol utama dari Blynk Cloud ke STB Armbian melalui MQTT. Dashboard, API, dan database berjalan di STB. ESP32 menjadi gateway MQTT/UART, sedangkan Arduino Mega tetap menjalankan logika sensor dan pengaman perangkat secara lokal.

## Isi folder

- `firmware/esp32/esp32_gateway/esp32_gateway.ino` — firmware ESP32 hasil migrasi MQTT, UART Mega, dan upload kamera ke STB melalui LAN.
- `firmware/esp32/esp32_gateway/secrets.h.example` — contoh konfigurasi Wi-Fi, MQTT, IP STB, dan kunci kamera. Salin sebagai `secrets.h` dan isi sendiri.
- `firmware/mega/arduino_mega/arduino_mega.ino` — firmware Mega dengan kalibrasi tangki kosong 45 cm dan penuh 20 cm.
- `server/` — API lokal, MQTT client, Afna AI agent hybrid, pemantau tangki, akses RFID, dan alert.
- `public/` — dashboard web lama yang dipertahankan dan diarahkan ke API lokal.
- `mosquitto.conf.example`, `mosquitto.acl.example` — contoh konfigurasi broker MQTT.
- `data/` — lokasi database SQLite `smarthome.sqlite` yang dibuat otomatis.

## Batasan yang harus diketahui sebelum upload

1. ZIP firmware sumber tidak menyertakan `Config.h` dan `JPEGEncoderWrapper.h` yang dipanggil sketch ESP32. Kedua file ini tetap diperlukan untuk kompilasi bagian kamera. Jangan mengganti dengan file kosong. Salin file aslinya dari proyek Arduino/camera library kamu ke folder sketch ESP32.
2. Firmware ESP32 memerlukan library Arduino `PubSubClient`, `OV7670`, `JPEGENC`, dan file header kamera khusus tadi. Mega memerlukan `MFRC522`; `Servo`, `EEPROM`, dan `SPI` tersedia dari paket Arduino.
3. Kode ini sudah diperiksa sintaks JavaScript-nya, tetapi belum dapat diuji langsung pada STB/perangkat fisik. Kompilasi firmware kamera juga belum bisa dinyatakan berhasil tanpa dua header kamera yang hilang dan board/versi library yang sama dengan perangkat kamu.
4. Jalur TX Arduino Mega (5V) ke RX ESP32 (3.3V) wajib memakai pembagi tegangan/level shifter. Jangan hubungkan 5V langsung ke GPIO ESP32.
5. Pengaman pompa tetap berada di Mega. Jangan menonaktifkan pengaman lokal. Uji pompa pertama kali tanpa air/relay aktif dan awasi langsung.
6. Afna AI hybrid memakai API Groq atau OpenAI. Percakapan memerlukan internet dan API key, tetapi kontrol perangkat dijalankan oleh server STB melalui MQTT lokal. Jika internet/API mati, dashboard dan kontrol manual lokal tetap tersedia; fitur percakapan Afna tidak tersedia sementara. Telegram tidak diaktifkan.

## 1. Persiapan STB Armbian

STB kamu ARM64 / Debian 13. Gunakan Node.js **22.5 atau lebih baru** karena proyek memakai modul SQLite bawaan Node (`node:sqlite`).

Pasang paket sistem:

```bash
sudo apt update
sudo apt install -y mosquitto mosquitto-clients sqlite3 git curl ca-certificates build-essential
```

Pastikan Node:

```bash
node -v
```

Jika versi lebih rendah dari 22.5 atau belum ada, pasang Node.js 22 LTS untuk ARM64 dari repositori resmi NodeSource atau paket Node.js ARM64 yang tepercaya, lalu cek lagi `node -v`.

Salin folder proyek ke STB, misalnya:

```bash
sudo mkdir -p /DATA/AppData/SmartHome-Local
sudo chown -R "$USER":"$USER" /DATA/AppData/SmartHome-Local
```

Salin seluruh isi folder ini ke `/DATA/AppData/SmartHome-Local`.

## 2. Konfigurasi Mosquitto dengan autentikasi

Buat password broker. Gunakan password yang berbeda untuk server dan ESP32:

```bash
sudo mosquitto_passwd -c /etc/mosquitto/passwd iot_server
sudo mosquitto_passwd /etc/mosquitto/passwd iot_esp32
sudo cp mosquitto.conf.example /etc/mosquitto/conf.d/smarthome.conf
sudo cp mosquitto.acl.example /etc/mosquitto/acl
sudo chown root:mosquitto /etc/mosquitto/passwd /etc/mosquitto/acl
sudo chmod 640 /etc/mosquitto/passwd /etc/mosquitto/acl
sudo systemctl enable --now mosquitto
sudo systemctl restart mosquitto
sudo systemctl status mosquitto --no-pager
```

Broker MQTT hanya untuk LAN. Jangan port-forward 1883 ke internet. Jika firewall aktif, izinkan TCP 1883 hanya dari subnet LAN rumah.

## 3. Konfigurasi server

Di folder proyek STB:

```bash
cp .env.example .env
nano .env
```

Isi `LOCAL_ADMIN_PASSWORD`, `LOCAL_SESSION_SECRET`, `CAM_KEY`, dan `MQTT_PASSWORD`. `MQTT_PASSWORD` harus sama dengan password user `iot_server` yang dibuat dengan `mosquitto_passwd`.

Konfigurasi Afna AI hybrid pada bagian akhir `.env`:

```env
AI_PROVIDER=groq
GROQ_API_KEY=isi_api_key_groq
GROQ_MODEL=openai/gpt-oss-20b
OPENAI_API_KEY=
OPENAI_MODEL=gpt-4.1-mini
```

Secara default Afna memakai Groq. Untuk memakai OpenAI, ubah `AI_PROVIDER=openai` dan isi `OPENAI_API_KEY`. API key hanya disimpan di `.env` pada STB; jangan masukkan ke JavaScript browser, HTML, firmware ESP32, atau unggah ke Git. Endpoint `/api/agent` mewajibkan login dashboard. Afna memakai function calling untuk menjalankan fungsi lokal, bukan mengirim perintah langsung dari model ke perangkat. Membuka pintu/gerbang dan mengaktifkan kembali RFID wajib konfirmasi.

`GROQ_MODEL` dan `OPENAI_MODEL` dapat disesuaikan dengan model yang aktif pada akun provider. Default Groq menggunakan `openai/gpt-oss-20b`; default OpenAI menggunakan `gpt-4.1-mini`.

Buat secret acak, misalnya dengan:

```bash
openssl rand -hex 32
```

Install dan jalankan:

```bash
npm install
npm run check
npm start
```

Buka dashboard dari LAN: `http://IP-LAN-STB:3000`.

Akses Tailscale: `http://100.67.121.63:3000` dari perangkat yang tergabung ke tailnet. Tailscale hanya jalur akses jarak jauh; MQTT ESP32 tetap memakai IP LAN STB.

## 4. Konfigurasi ESP32

1. Buka `firmware/esp32/esp32_gateway/` sebagai sketch ESP32.
2. Salin `secrets.h.example` menjadi `secrets.h`.
3. Isi `WIFI_SSID`, `WIFI_PASS`, `MQTT_HOST` (IP LAN STB), `MQTT_USERNAME` = `iot_esp32`, `MQTT_PASSWORD` (password user ESP32), `STB_CAMERA_UPLOAD_URL`, dan `STB_CAM_KEY` (harus sama dengan `CAM_KEY` di `.env`).
4. Tambahkan library PubSubClient melalui Library Manager.
5. Pulihkan `Config.h` dan `JPEGEncoderWrapper.h` asli dari proyek kamera. File ini tidak ada dalam arsip sumber yang diterima.
6. Periksa board ESP32 dan versi library kamera yang sebelumnya berhasil dipakai. Compile dahulu, jangan langsung upload.
7. Setelah compile berhasil, upload dan buka Serial Monitor 115200 baud. Pastikan terlihat `MQTT connected`.

Alamat kamera harus memakai LAN STB, contoh:

```cpp
#define STB_CAMERA_UPLOAD_URL "http://192.168.1.100:3000/api/cam-upload/waterCannon"
```

Ganti `192.168.1.100` dengan IP LAN STB kamu.

## 5. Konfigurasi Arduino Mega

Buka `firmware/mega/arduino_mega/arduino_mega.ino` di Arduino IDE. Pastikan kalibrasi berikut sesuai pengukuran kamu:

```cpp
const float TANK_EMPTY_CM = 45.0;
const float TANK_FULL_CM = 20.0;
```

Library MFRC522 harus terpasang. Pilih Arduino Mega 2560 dan port yang benar, lalu compile. Backup sketch lama sebelum upload.

Protokol UART tetap 9600 baud:

- ESP32 TX GPIO17 → Mega RX1 pin 19.
- Mega TX1 pin 18 → pembagi tegangan → ESP32 RX GPIO16.
- GND ESP32 dan Mega harus tersambung bersama.

## 6. Topik MQTT

| Topik | Arah | Payload |
|---|---|---|
| `tank/status` | ESP32 → STB | JSON level, pump, auto, low, high, gas, flame, alarm, mute |
| `tank/command/pump` | STB → ESP32 | `0` / `1` |
| `tank/command/auto` | STB → ESP32 | `0` / `1` |
| `tank/command/limits` | STB → ESP32 | `low,high` |
| `home/command/lamp/0..3` | STB → ESP32 | `0` / `1` |
| `home/command/servo/x` | STB → ESP32 | derajat 0–180 |
| `home/command/servo/y` | STB → ESP32 | derajat 0–180 |
| `home/status/lamp/0..3` | ESP32 → STB | `0` / `1` |
| `home/status/mega` | ESP32 → STB | `online` / `offline` |
| `device/esp32/status` | ESP32 → STB | `online` / `offline` (LWT) |
| `access/command/door/0..3` | STB → ESP32 | `0` / `1` |
| `access/command/rfid-blocked` | STB → ESP32 | `0` / `1` |
| `access/status/door/0..3` | ESP32 → STB | `0` / `1` |
| `access/event` | ESP32 → STB | event RFID |
| `security/command/mute` | STB → ESP32 | `0` / `1` |
| `security/status/+` | ESP32 → STB | nilai sensor/status |

## 7. Pengujian bertahap

Jangan mengaktifkan pompa atau membuka kunci pintu saat pengujian pertama.

1. Pastikan `systemctl status mosquitto` aktif.
2. Jalankan server Node dan buka `/api/health`.
3. Nyalakan ESP32; periksa log server menerima `device/esp32/status=online`.
4. Nyalakan Mega; tunggu heartbeat dan `home/status/mega=online`.
5. Pastikan dashboard menampilkan level dan status tangki aktual.
6. Uji satu lampu dahulu.
7. Uji servo tanpa beban mekanis berbahaya.
8. Uji pompa dengan pengawasan langsung dan pastikan cut-off lokal Mega bekerja.
9. Uji RFID dan alarm.
10. Matikan internet tetapi biarkan router LAN menyala. Dashboard LAN dan kontrol MQTT lokal harus tetap bekerja.

## Catatan penting

- Jika API key Groq yang pernah berada di arsip proyek lama masih aktif, cabut/revoke key tersebut di dashboard Groq lalu buat key baru. Jangan gunakan ulang key yang pernah terunggah.

IP Tailscale STB yang diketahui: `100.67.121.63`. Namun alamat ini tidak dipakai oleh ESP32 untuk MQTT jika ESP32 berada pada Wi-Fi rumah yang sama. Gunakan alamat LAN STB. Sebelum konfigurasi final firmware, pastikan IP LAN STB diketahui dan stabil (DHCP reservation atau static IP).
