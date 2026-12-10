# SmartVest — IoT-Enabled Smart Compression Vest

**Continuous physiological monitoring and fall detection on a wearable compression vest.**

SmartVest is an ESP32-based wearable prototype that reads heart rate, estimated SpO₂, body-area temperature, motion and a single-lead ECG from sensors built into a compression vest. Readings are streamed over Wi-Fi to an MQTT broker (EMQX Cloud) and shown live on a browser dashboard. When a fall is flagged, the dashboard opens a 10-second cancellation window; if nobody cancels, a Google Apps Script backend sends an emergency alert with the latest vitals and an ECG waveform image to Telegram.

> ⚠️ **Research prototype, not a medical device.** Readings have not been clinically validated, and fall detection was tested with simulated MQTT events rather than physical fall trials. Do not use it for emergency response or clinical decisions.

<p align="center">
  <img src="docs/images/prototype-vest.webp" alt="SmartVest prototype: compression vest with ESP32, MAX30102, TMP117, MPU6050 and AD8232 ECG electrodes" width="520">
  <br><em>The working prototype: sensors and ECG electrodes integrated into the compression vest</em>
</p>

---

## Architecture

<p align="center">
  <img src="docs/images/architecture.webp" alt="System architecture: vest sensors to ESP32, MQTT broker, web dashboard and Telegram alerts" width="720">
</p>

```
 ┌──────────────── Compression vest ────────────────┐
 │ MAX30102 (HR, SpO₂)  ─┐                           │
 │ TMP117   (temp)      ─┼─ I²C ─┐                   │
 │ MPU6050  (accel/gyro)─┘       ├─► ESP32 ──Wi-Fi──┼──► EMQX Cloud (MQTT/TLS :8883)
 │ AD8232   (ECG) ──── analog ───┘                   │            │
 └───────────────────────────────────────────────────┘            │ MQTT over WSS :8084
                                                                  ▼
                                                     SmartVest web dashboard
                                                                  │ HTTPS (fall confirmed)
                                                                  ▼
                                                  Google Apps Script ──► Telegram Bot API
```

## Features

- **Live vitals** — heart rate, SpO₂ and temperature (°F) with a high-fever warning above 100 °F
- **Fall detection** — free-fall → impact → orientation change → stillness logic on the MPU6050
- **10-second cancellation window** — "False alarm, cancel" sends a cancel command back to the ESP32 over MQTT
- **Telegram emergency alerts** — vitals, Google Maps location (if permitted) and an ECG waveform PNG
- **ECG capture** — 10-second preparation countdown, timed 15/30/60 s capture, live waveform plot
- **Export** — download or share the ECG and sensor data as CSV, and the waveform as PNG
- **Temperature trend** chart, activity log and browser notifications

## Screenshots

### Live dashboard

<p align="center">
  <img src="docs/images/dashboard.webp" alt="SmartVest dashboard showing heart rate, SpO2, temperature and fall status" width="720">
</p>

| Fall detected: 10-second cancel window | Fall confirmed: alert sent |
|---|---|
| <img src="docs/images/fall-countdown.webp" alt="Fall detected warning with countdown and cancel button" width="360"> | <img src="docs/images/fall-confirmed.webp" alt="Fall confirmed alert on the dashboard" width="360"> |

### ECG capture

<p align="center">
  <img src="docs/images/ecg-capture.webp" alt="ECG waveform capture with countdown and export buttons" width="620">
</p>

### Telegram notifications

| Health report with vitals | ECG waveform image sent to Telegram |
|---|---|
| <img src="docs/images/telegram-alert.webp" alt="Telegram health report showing heart rate, SpO2 and temperature (location redacted)" width="360"> | <img src="docs/images/telegram-ecg.webp" alt="ECG waveform image delivered through Telegram" width="360"> |

## Repository layout

| Path | Contents |
|---|---|
| `firmware/smartvest_esp32/smartvest_esp32.ino` | ESP32 Arduino firmware: sensor acquisition, fall detection, MQTT publishing |
| `dashboard/index.html` | Single-file web dashboard (MQTT.js over secure WebSocket) |
| `apps-script/Code.gs` | Google Apps Script web app that relays alerts to Telegram |
| `docs/images/` | Prototype photo, dashboard screenshots and Telegram notifications |

## Hardware

| Component | Role | Interface |
|---|---|---|
| ESP32 dev board | Processing and Wi-Fi | — |
| MAX30102 | Heart rate and SpO₂ (PPG) | I²C |
| TMP117 | Body-contact temperature (±0.1 °C) | I²C |
| MPU6050 | 6-axis IMU for fall detection | I²C |
| AD8232 | Single-lead ECG front end | Analog |
| 3.7 V 800 mAh Li-ion + TP4056 | Portable power and charging | — |

### Pin connections

| Sensor | Pin | ESP32 |
|---|---|---|
| MAX30102 | SDA / SCL | GPIO 21 / GPIO 22 (I²C bus 1) |
| MPU6050 | SDA / SCL | GPIO 18 / GPIO 19 (I²C bus 2) |
| TMP117 | SDA / SCL | GPIO 18 / GPIO 19 (I²C bus 2) |
| AD8232 | OUTPUT | GPIO 34 |
| AD8232 | LO+ / LO− | GPIO 4 / GPIO 5 |

Both I²C buses run at 100 kHz.

### Sensor placement in the vest

| Component | Placement |
|---|---|
| MAX30102, AD8232 electrodes | Chest region |
| TMP117 | Underarm region |
| ESP32, MPU6050 | Electronics compartment |
| Battery / TP4056 | Protected battery and charging compartments |

### Power budget (estimated)

Total draw is about 110–202 mA (ESP32 with Wi-Fi dominates), giving roughly **4–7 hours** on the 800 mAh cell. The final demo ran from a USB power bank.

### Bill of materials

| Item | Cost (₹) |
|---|---|
| ESP32 development board | 430 |
| MAX30102 | 155 |
| TMP117 | 447 |
| MPU6050 | 154 |
| AD8232 ECG module | 1,032 |
| Compression vest | 1,300 |
| 3.7 V 800 mAh Li-ion battery | 121 |
| TP4056 charging module | 16 |
| Jumper wires and accessories | 180 |
| **Total** | **₹3,835** |

## MQTT topics

| Topic | Direction | Payload |
|---|---|---|
| `smartvest/heart_rate` | ESP32 → dashboard | BPM |
| `smartvest/spo2` | ESP32 → dashboard | % |
| `smartvest/temperature` | ESP32 → dashboard | `{"temperature_c": …}` |
| `smartvest/fall` | ESP32 → dashboard | `0` / `1` confirmed fall |
| `smartvest/fall/pending` | ESP32 → dashboard | `1` starts the 10 s window |
| `smartvest/fall/cancel` | dashboard → ESP32 | `1` cancels a false alarm |
| `smartvest/fall/cancel_ack` | ESP32 → dashboard | `1` cancellation acknowledged |
| `smartvest/ecg_trial` | ESP32 → dashboard | ECG waveform sample shown on the dashboard |
| `smartvest/ecg_real` | ESP32 → broker | Raw AD8232 sample with `valid` (lead-off) flag |
| `smartvest/status` | ESP32 (retained) | `online` |

## Setup

### 1. Firmware

1. Install the Arduino IDE with the ESP32 board package.
2. Install the libraries: SparkFun MAX3010x (`MAX30105.h`, `spo2_algorithm.h`) and PubSubClient.
3. Open `firmware/smartvest_esp32/smartvest_esp32.ino` and fill in `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST`, `MQTT_USER` and `MQTT_PASSWORD`.
4. Flash it to the ESP32. Set `ECG_PLOTTER_MODE` to `0` to see the full sensor printout in the Serial Monitor.

### 2. MQTT broker

Create an EMQX Cloud (Serverless) deployment, add a username and password for the device and the dashboard, and note the TLS (8883) and WSS (8084) endpoints. MQTTX is handy for watching topics and for simulating a fall by publishing to `smartvest/fall/pending`.

### 3. Telegram backend

1. Create a bot with **@BotFather** and get each recipient's chat ID.
2. Create a Google Apps Script project and paste in `apps-script/Code.gs`.
3. Under **Project Settings → Script properties**, add:
   - `TELEGRAM_BOT_TOKEN` — your bot token
   - `TELEGRAM_CHAT_IDS` — a JSON array, e.g. `["123456789"]`
   - `EMERGENCY_API_KEY` — a long random string shared with the dashboard
4. Deploy as a **Web app** and copy the `/exec` URL.

### 4. Dashboard

1. In `dashboard/index.html`, set `BROKER` to your deployment's WSS URL.
2. Host the file over HTTPS (GitHub Pages works) so location access is available, or open it locally.
3. In **Settings**, enter the EMQX credentials, paste the Apps Script URL and the emergency API key, and add an emergency contact.

Credentials are never stored in the code: the MQTT password and emergency key are entered at runtime and kept only in page memory.

## Results

- All four sensor modules initialised and reported readings to the Serial Monitor.
- The ESP32 published to EMQX Cloud and MQTTX received the messages.
- The dashboard displayed live vitals, the fever warning and the ECG panel.
- A simulated fall triggered the warning and 10-second countdown; cancelling stopped it, and letting it run out sent a Telegram alert with vitals and a waveform image.

## Limitations and future work

- Physical fall trials across directions and daily activities to measure detection and false-alarm rates
- Validation of HR, SpO₂, temperature and ECG against reference instruments
- A regulated battery supply targeting about 12 hours of operation
- Conductive textiles, flexible interconnects and a compact custom PCB
- Delivery confirmation and offline handling for emergency messages

## Tech stack

ESP32 · Arduino (C/C++) · MQTT (EMQX Cloud, PubSubClient, MQTT.js) · HTML/CSS/JavaScript · Google Apps Script · Telegram Bot API

## Author

**Prathik N** — B.Tech Electronics & Communication Engineering, VIT-AP University

## License

Released under the [MIT License](LICENSE).
