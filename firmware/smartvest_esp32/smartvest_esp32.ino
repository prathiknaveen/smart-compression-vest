#include <Wire.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include "MAX30105.h"
#include "spo2_algorithm.h"
#include <math.h>

// =====================================================
// WIFI AND MQTT CONFIGURATION
// =====================================================

const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
const char* MQTT_HOST =
  "YOUR_MQTT_BROKER_HOST";
const int MQTT_PORT = 8883;
const char* MQTT_USER = "YOUR_MQTT_USERNAME";
const char* MQTT_PASSWORD = "YOUR_MQTT_PASSWORD";
const char* MQTT_CLIENT_ID = "YOUR_MQTT_CLIENT_ID";

WiFiClientSecure secureClient;
PubSubClient mqtt(secureClient);

unsigned long lastMQTTAttempt = 0;
unsigned long lastWiFiAttempt = 0;
unsigned long lastMQTTVitals = 0;
unsigned long lastMQTTECG = 0;

const unsigned long MQTT_VITALS_INTERVAL = 1000;
const unsigned long MQTT_ECG_INTERVAL = 40;

#define ECG_PLOTTER_MODE 1

// =====================================================
// ESP32 PIN CONFIGURATION
// =====================================================

#define MAX_SDA 21
#define MAX_SCL 22

#define SENSOR_SDA 18
#define SENSOR_SCL 19

#define ECG_SIGNAL_PIN 34
#define ECG_LO_PLUS_PIN 4
#define ECG_LO_MINUS_PIN 5

// =====================================================
// SENSOR ADDRESSES
// =====================================================

#define MPU_ADDR_1 0x68
#define MPU_ADDR_2 0x69

#define TMP_ADDR_1 0x48
#define TMP_ADDR_2 0x49
#define TMP_ADDR_3 0x4A
#define TMP_ADDR_4 0x4B

// =====================================================
// MAX30102 VARIABLES
// =====================================================

MAX30105 particleSensor;

bool max30102OK = false;

unsigned long lastMAXSampleAt = 0;
unsigned long lastMAXRecoveryAt = 0;

const unsigned long MAX_STALL_MS = 4000;
const unsigned long MAX_RETRY_MS = 8000;

#define BUFFER_SIZE 100

uint32_t irBuffer[BUFFER_SIZE];
uint32_t redBuffer[BUFFER_SIZE];

int sampleIndex = 0;

int32_t heartRate = 0;
int32_t spo2 = 0;

int8_t validHeartRate = 0;
int8_t validSpO2 = 0;

uint32_t lastIRValue = 0;

const uint32_t FINGER_THRESHOLD = 50000;

// =====================================================
// SIMULATED ECG VARIABLES
// =====================================================

const unsigned long ECG_PLOT_INTERVAL = 20;

unsigned long lastECGPlot = 0;
unsigned long lastValidHR = 0;

float ecgPhase = 0.0f;
float latestTrialECG = 500.0f;

bool latestTrialECGValid = false;

// =====================================================
// REAL ECG AD8232 VARIABLES
// =====================================================

const unsigned long REAL_ECG_SAMPLE_INTERVAL = 20;

unsigned long lastRealECGSample = 0;
unsigned long lastRealECGPublish = 0;

int realECGValue = 0;
bool realECGValid = false;

// =====================================================
// MPU6050 VARIABLES
// =====================================================

uint8_t mpuAddress = 0;
uint8_t mpuIdentity = 0;

bool mpuOK = false;

float ax = 0;
float ay = 0;
float az = 0;

float gx = 0;
float gy = 0;
float gz = 0;

// =====================================================
// FALL DETECTION VARIABLES
// =====================================================

float accelMagnitude = 0.0;
float gyroMagnitude = 0.0;
float tiltAngle = 0.0;

float baselineX = 0.0;
float baselineY = 0.0;
float baselineZ = 1.0;

bool fallCalibrationOK = false;
bool impactDetected = false;

const unsigned long FALL_SAMPLE_INTERVAL = 20;

const float FREEFALL_THRESHOLD = 0.55;
const float IMPACT_THRESHOLD = 2.20;
const float STILLNESS_GYRO_THRESHOLD = 30.0;
const float TILT_THRESHOLD = 40.0;

const unsigned long FREEFALL_TIMEOUT = 1200;
const unsigned long POST_IMPACT_WAIT = 1500;
const unsigned long STILLNESS_DURATION = 2500;
const unsigned long WARNING_DURATION = 10000;

enum FallState {
  FALL_NORMAL,
  FALL_POSSIBLE,
  FALL_POSTURE_CHECK,
  FALL_STILLNESS_CHECK,
  FALL_WARNING,
  FALL_CONFIRMED
};

FallState fallState = FALL_NORMAL;

unsigned long lastFallSample = 0;
unsigned long fallStateStart = 0;

bool fallPendingPublished = false;
bool fallCancelRequested = false;

// =====================================================
// TMP117 VARIABLES
// =====================================================

uint8_t tmpAddress = 0;

bool tmpOK = false;

float temperatureC = 0;
float temperatureF = 0;

// =====================================================
// TIMING VARIABLES
// =====================================================

unsigned long lastPrint = 0;

const unsigned long PRINT_INTERVAL = 1000;

// =====================================================
// GENERIC I2C FUNCTIONS
// =====================================================

bool devicePresent(TwoWire &bus, uint8_t address) {
  bus.beginTransmission(address);
  return bus.endTransmission() == 0;
}

bool readRegisters(
  TwoWire &bus,
  uint8_t address,
  uint8_t reg,
  uint8_t *data,
  uint8_t length
) {
  bus.beginTransmission(address);
  bus.write(reg);

  if (bus.endTransmission(false) != 0) {
    return false;
  }

  uint8_t received = bus.requestFrom(address, length);

  if (received != length) {
    while (bus.available()) {
      bus.read();
    }
    return false;
  }

  for (uint8_t i = 0; i < length; i++) {
    data[i] = bus.read();
  }

  return true;
}

bool writeRegister(
  TwoWire &bus,
  uint8_t address,
  uint8_t reg,
  uint8_t value
) {
  bus.beginTransmission(address);
  bus.write(reg);
  bus.write(value);
  return bus.endTransmission() == 0;
}

// =====================================================
// INITIALIZE MAX30102
// =====================================================

void initializeMAX30102() {
  Serial.println("Initializing MAX30102...");

  if (!particleSensor.begin(Wire, I2C_SPEED_FAST)) {
    Serial.println("MAX30102 not found");
    max30102OK = false;
    return;
  }

  particleSensor.setup(
    60,
    1,
    2,
    100,
    411,
    4096
  );

  particleSensor.setPulseAmplitudeRed(0x2A);
  particleSensor.setPulseAmplitudeIR(0x2A);
  particleSensor.setPulseAmplitudeGreen(0);

  max30102OK = true;
  lastMAXSampleAt = millis();

  Serial.println("MAX30102 READY");
}

// =====================================================
// READ MAX30102
// =====================================================

void processMAX30102() {
  if (!max30102OK) return;

  particleSensor.check();

  while (particleSensor.available()) {
    uint32_t irSample = particleSensor.getIR();
    uint32_t redSample = particleSensor.getRed();

    lastIRValue = irSample;
    lastMAXSampleAt = millis();

    particleSensor.nextSample();

    if (lastIRValue <= FINGER_THRESHOLD) {
      validHeartRate = 0;
      validSpO2 = 0;
      sampleIndex = 0;
      continue;
    }

    if (sampleIndex < BUFFER_SIZE) {
      irBuffer[sampleIndex] = irSample;
      redBuffer[sampleIndex] = redSample;
      sampleIndex++;
    }

    if (sampleIndex >= BUFFER_SIZE) {
      maxim_heart_rate_and_oxygen_saturation(
        irBuffer,
        BUFFER_SIZE,
        redBuffer,
        &spo2,
        &validSpO2,
        &heartRate,
        &validHeartRate
      );

      if (validHeartRate &&
          heartRate >= 40 &&
          heartRate <= 180) {
        lastValidHR = millis();
      }

      for (int i = 0; i < BUFFER_SIZE - 25; i++) {
        irBuffer[i] = irBuffer[i + 25];
        redBuffer[i] = redBuffer[i + 25];
      }

      sampleIndex = BUFFER_SIZE - 25;
    }
  }
}

// =====================================================
// MAX30102 RECOVERY
// =====================================================

void recoverMAX30102IfNeeded() {
  unsigned long now = millis();

  if (max30102OK &&
      now - lastMAXSampleAt < MAX_STALL_MS) {
    return;
  }

  if (now - lastMAXRecoveryAt < MAX_RETRY_MS) {
    return;
  }

  lastMAXRecoveryAt = now;

  max30102OK = false;
  validHeartRate = 0;
  validSpO2 = 0;
  lastIRValue = 0;
  sampleIndex = 0;

  Wire.end();
  delay(20);

  Wire.begin(MAX_SDA, MAX_SCL);
  Wire.setClock(100000);
  Wire.setTimeOut(50);

  initializeMAX30102();
}

// =====================================================
// SIMULATED ECG GENERATION
// =====================================================

float ecgGaussian(
  float x,
  float center,
  float width
) {
  float d = (x - center) / width;
  return expf(-0.5f * d * d);
}

void printSimulatedECG() {
  unsigned long now = millis();

  if (now - lastECGPlot < ECG_PLOT_INTERVAL) {
    return;
  }

  unsigned long elapsed = now - lastECGPlot;
  lastECGPlot = now;

  bool hasFinger =
    max30102OK && lastIRValue > FINGER_THRESHOLD;

  bool bpmReady =
    hasFinger &&
    validHeartRate &&
    heartRate >= 40 &&
    heartRate <= 180 &&
    now - lastValidHR < 3000;

  float ecg = 500.0f;

  if (bpmReady) {
    float periodMs = 60000.0f / (float)heartRate;

    ecgPhase += (float)elapsed / periodMs;
    ecgPhase -= floorf(ecgPhase);

    ecg += 35.0f *
      ecgGaussian(ecgPhase, 0.18f, 0.035f);

    ecg -= 65.0f *
      ecgGaussian(ecgPhase, 0.37f, 0.012f);

    ecg += 350.0f *
      ecgGaussian(ecgPhase, 0.40f, 0.009f);

    ecg -= 100.0f *
      ecgGaussian(ecgPhase, 0.43f, 0.015f);

    ecg += 95.0f *
      ecgGaussian(ecgPhase, 0.68f, 0.065f);
  } else {
    ecgPhase = 0.0f;
  }

  latestTrialECG = ecg;
  latestTrialECGValid = bpmReady;

#if ECG_PLOTTER_MODE
  Serial.print("ECG_Sim:");
  Serial.print(ecg, 1);

  Serial.print(",BPM:");
  Serial.print(bpmReady ? heartRate : 0);

  Serial.print(",SpO2:");
  Serial.print(
    hasFinger && validSpO2 &&
    spo2 >= 0 && spo2 <= 100 ? spo2 : 0
  );

  Serial.print(",TempC:");
  Serial.print(tmpOK ? temperatureC : 0, 2);

  Serial.print(",Accel_g:");
  Serial.print(accelMagnitude, 2);

  Serial.print(",Fall:");
  Serial.println(
    fallState == FALL_CONFIRMED ? 1 : 0
  );
#endif
}

// =====================================================
// REAL ECG - AD8232
// =====================================================

void readAD8232ECG() {
  unsigned long now = millis();

  if (now - lastRealECGSample <
      REAL_ECG_SAMPLE_INTERVAL) {
    return;
  }

  lastRealECGSample = now;

  bool leadOff =
    digitalRead(ECG_LO_PLUS_PIN) == HIGH ||
    digitalRead(ECG_LO_MINUS_PIN) == HIGH;

  if (leadOff) {
    realECGValid = false;
    realECGValue = 0;
    return;
  }

  realECGValue = analogRead(ECG_SIGNAL_PIN);
  realECGValid = true;
}

// =====================================================
// INITIALIZE MPU6050
// =====================================================

void initializeMPU() {
  if (devicePresent(Wire1, MPU_ADDR_1)) {
    mpuAddress = MPU_ADDR_1;
  } else if (devicePresent(Wire1, MPU_ADDR_2)) {
    mpuAddress = MPU_ADDR_2;
  } else {
    mpuOK = false;
    Serial.println("MPU not found");
    return;
  }

  uint8_t identity = 0;

  if (!readRegisters(
        Wire1, mpuAddress, 0x75,
        &identity, 1)) {
    mpuOK = false;
    return;
  }

  mpuIdentity = identity;

  if (identity != 0x68 && identity != 0x70) {
    mpuOK = false;
    return;
  }

  if (!writeRegister(
        Wire1, mpuAddress, 0x6B, 0x00)) {
    mpuOK = false;
    return;
  }

  delay(100);

  if (!writeRegister(
        Wire1, mpuAddress, 0x1C, 0x00)) {
    mpuOK = false;
    return;
  }

  if (!writeRegister(
        Wire1, mpuAddress, 0x1B, 0x00)) {
    mpuOK = false;
    return;
  }

  writeRegister(
    Wire1, mpuAddress, 0x1A, 0x03);

  mpuOK = true;
  Serial.println("MPU READY");
}

// =====================================================
// READ MPU6050
// =====================================================

bool readMPU() {
  if (!mpuOK) return false;

  uint8_t data[14];

  if (!readRegisters(
        Wire1, mpuAddress,
        0x3B, data, 14)) {
    return false;
  }

  int16_t rawAX =
    (int16_t)((data[0] << 8) | data[1]);
  int16_t rawAY =
    (int16_t)((data[2] << 8) | data[3]);
  int16_t rawAZ =
    (int16_t)((data[4] << 8) | data[5]);

  int16_t rawGX =
    (int16_t)((data[8] << 8) | data[9]);
  int16_t rawGY =
    (int16_t)((data[10] << 8) | data[11]);
  int16_t rawGZ =
    (int16_t)((data[12] << 8) | data[13]);

  ax = rawAX / 16384.0f;
  ay = rawAY / 16384.0f;
  az = rawAZ / 16384.0f;

  gx = rawGX / 131.0f;
  gy = rawGY / 131.0f;
  gz = rawGZ / 131.0f;

  return true;
}

// =====================================================
// FALL POSTURE CALIBRATION
// =====================================================

void calibrateFallPosture() {
  if (!mpuOK) {
    fallCalibrationOK = false;
    return;
  }

  Serial.println("Keep MPU still for calibration");
  delay(2000);

  float sumX = 0;
  float sumY = 0;
  float sumZ = 0;

  int validSamples = 0;

  for (int i = 0; i < 200; i++) {
    if (readMPU()) {
      sumX += ax;
      sumY += ay;
      sumZ += az;
      validSamples++;
    }
    delay(10);
  }

  if (validSamples < 150) {
    fallCalibrationOK = false;
    return;
  }

  baselineX = sumX / validSamples;
  baselineY = sumY / validSamples;
  baselineZ = sumZ / validSamples;

  float amplitude = sqrtf(
    baselineX * baselineX +
    baselineY * baselineY +
    baselineZ * baselineZ
  );

  if (amplitude < 0.1f) {
    fallCalibrationOK = false;
    return;
  }

  baselineX /= amplitude;
  baselineY /= amplitude;
  baselineZ /= amplitude;

  fallCalibrationOK = true;
  fallState = FALL_NORMAL;
  impactDetected = false;

  Serial.println("Fall calibration complete");
}

// =====================================================
// FALL MQTT FUNCTIONS
// =====================================================

void publishFallPending() {
  if (mqtt.connected()) {
    mqtt.publish(
      "smartvest/fall/pending", "1", false);
    fallPendingPublished = true;
  }
}

void onMQTTMessage(
  char* topic,
  byte* payload,
  unsigned int length
) {
  if (strcmp(
        topic, "smartvest/fall/cancel") != 0) {
    return;
  }

  if (length != 1 || payload[0] != '1') {
    return;
  }

  if (fallState == FALL_WARNING) {
    fallCancelRequested = true;
  }
}

// =====================================================
// FALL DETECTION ALGORITHM
// =====================================================

void updateFallDetection() {
  if (!mpuOK || !fallCalibrationOK) return;
  if (!readMPU()) return;

  accelMagnitude = sqrtf(
    ax * ax + ay * ay + az * az
  );

  gyroMagnitude = sqrtf(
    gx * gx + gy * gy + gz * gz
  );

  float dotProduct =
    ax * baselineX +
    ay * baselineY +
    az * baselineZ;

  if (accelMagnitude > 0.1f) {
    dotProduct /= accelMagnitude;
  }

  dotProduct = constrain(
    dotProduct, -1.0f, 1.0f);

  tiltAngle = acosf(dotProduct) * 180.0f / PI;

  unsigned long now = millis();

  switch (fallState) {
    case FALL_NORMAL:
      impactDetected = false;

      if (accelMagnitude < FREEFALL_THRESHOLD) {
        fallState = FALL_POSSIBLE;
        fallStateStart = now;
      } else if (accelMagnitude >
                 IMPACT_THRESHOLD) {
        impactDetected = true;
        fallState = FALL_POSTURE_CHECK;
        fallStateStart = now;
      }
      break;

    case FALL_POSSIBLE:
      if (accelMagnitude > IMPACT_THRESHOLD) {
        impactDetected = true;
        fallState = FALL_POSTURE_CHECK;
        fallStateStart = now;
      } else if (now - fallStateStart >=
                 FREEFALL_TIMEOUT) {
        fallState = FALL_NORMAL;
      }
      break;

    case FALL_POSTURE_CHECK:
      if (now - fallStateStart >=
          POST_IMPACT_WAIT) {
        if (tiltAngle >= TILT_THRESHOLD) {
          fallState = FALL_STILLNESS_CHECK;
          fallStateStart = now;
        } else {
          fallState = FALL_NORMAL;
          impactDetected = false;
        }
      }
      break;

    case FALL_STILLNESS_CHECK:
      if (gyroMagnitude >=
          STILLNESS_GYRO_THRESHOLD) {
        fallState = FALL_POSTURE_CHECK;
        fallStateStart = now;
      } else if (now - fallStateStart >=
                 STILLNESS_DURATION) {
        fallState = FALL_WARNING;
        fallStateStart = now;
        fallPendingPublished = false;
        fallCancelRequested = false;
        publishFallPending();
      }
      break;

    case FALL_WARNING:
      if (fallCancelRequested) {
        fallState = FALL_NORMAL;
        fallStateStart = now;
        fallCancelRequested = false;
        fallPendingPublished = false;
        impactDetected = false;

        if (mqtt.connected()) {
          mqtt.publish(
            "smartvest/fall/cancel_ack",
            "1", false);
          mqtt.publish(
            "smartvest/fall/pending",
            "0", false);
        }
      } else if (now - fallStateStart >=
                 WARNING_DURATION) {
        fallState = FALL_CONFIRMED;

        if (mqtt.connected()) {
          mqtt.publish(
            "smartvest/fall/pending",
            "0", false);
        }
      }
      break;

    case FALL_CONFIRMED:
      break;
  }
}

const char* getFallStateText() {
  switch (fallState) {
    case FALL_NORMAL:
      return "NORMAL";
    case FALL_POSSIBLE:
      return "POSSIBLE_FALL";
    case FALL_POSTURE_CHECK:
      return "POSTURE_CHECK";
    case FALL_STILLNESS_CHECK:
      return "STILLNESS_CHECK";
    case FALL_WARNING:
      return "WARNING";
    case FALL_CONFIRMED:
      return "FALL_CONFIRMED";
    default:
      return "UNKNOWN";
  }
}

// =====================================================
// INITIALIZE TMP117
// =====================================================

void initializeTMP117() {
  uint8_t addresses[] = {
    TMP_ADDR_1,
    TMP_ADDR_2,
    TMP_ADDR_3,
    TMP_ADDR_4
  };

  tmpAddress = 0;

  for (uint8_t i = 0; i < 4; i++) {
    if (devicePresent(Wire1, addresses[i])) {
      tmpAddress = addresses[i];
      break;
    }
  }

  if (tmpAddress == 0) {
    tmpOK = false;
    Serial.println("TMP117 not found");
    return;
  }

  tmpOK = true;
  Serial.println("TMP117 READY");
}

// =====================================================
// READ TMP117
// =====================================================

bool readTMP117() {
  if (!tmpOK) return false;

  uint8_t data[2];

  if (!readRegisters(
        Wire1, tmpAddress,
        0x00, data, 2)) {
    return false;
  }

  int16_t rawTemperature =
    (int16_t)((data[0] << 8) | data[1]);

  temperatureC =
    rawTemperature * 0.0078125f;

  temperatureF =
    temperatureC * 1.8f + 32.0f;

  return true;
}

// =====================================================
// SERIAL MONITOR FUNCTIONS
// =====================================================

void printMAX30102() {
  Serial.println("--- MAX30102 ---");

  if (!max30102OK) {
    Serial.println("Sensor unavailable");
    return;
  }

  Serial.print("IR: ");
  Serial.println(lastIRValue);

  if (lastIRValue <= FINGER_THRESHOLD) {
    Serial.println("Place finger on sensor");
    return;
  }

  if (validHeartRate &&
      heartRate > 0 && heartRate < 220) {
    Serial.print("Heart Rate: ");
    Serial.print(heartRate);
    Serial.println(" BPM");
  } else {
    Serial.println("Heart Rate: Waiting");
  }

  if (validSpO2 &&
      spo2 >= 0 && spo2 <= 100) {
    Serial.print("SpO2: ");
    Serial.print(spo2);
    Serial.println(" %");
  } else {
    Serial.println("SpO2: Waiting");
  }
}

void printTMP117() {
  Serial.println("--- TMP117 ---");

  if (tmpOK && readTMP117()) {
    Serial.print("Temperature C: ");
    Serial.println(temperatureC, 2);

    Serial.print("Temperature F: ");
    Serial.println(temperatureF, 2);
  } else {
    Serial.println("Temperature unavailable");
  }
}

void printMPU() {
  Serial.println("--- MPU6050 ---");

  if (!mpuOK || !readMPU()) {
    Serial.println("MPU unavailable");
    return;
  }

  Serial.print("AX: "); Serial.println(ax, 3);
  Serial.print("AY: "); Serial.println(ay, 3);
  Serial.print("AZ: "); Serial.println(az, 3);

  Serial.print("GX: "); Serial.println(gx, 2);
  Serial.print("GY: "); Serial.println(gy, 2);
  Serial.print("GZ: "); Serial.println(gz, 2);

  Serial.print("Acceleration: ");
  Serial.println(accelMagnitude, 2);

  Serial.print("Tilt: ");
  Serial.println(tiltAngle, 1);

  Serial.print("Fall State: ");
  Serial.println(getFallStateText());
}

// =====================================================
// WIFI CONNECTION
// =====================================================

void connectWiFiNonBlocking() {
  if (WiFi.status() == WL_CONNECTED) return;

  if (lastWiFiAttempt != 0 &&
      millis() - lastWiFiAttempt < 10000) {
    return;
  }

  lastWiFiAttempt = millis();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

// =====================================================
// MQTT CONNECTION
// =====================================================

void maintainMQTT() {
  connectWiFiNonBlocking();

  if (WiFi.status() != WL_CONNECTED) return;

  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }

  if (lastMQTTAttempt != 0 &&
      millis() - lastMQTTAttempt < 5000) {
    return;
  }

  lastMQTTAttempt = millis();

  // Prototype only - certificate not validated
  secureClient.setInsecure();

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMQTTMessage);
  mqtt.setKeepAlive(30);
  mqtt.setSocketTimeout(2);

  if (mqtt.connect(
        MQTT_CLIENT_ID,
        MQTT_USER,
        MQTT_PASSWORD)) {

    mqtt.publish(
      "smartvest/status", "online", true);

    mqtt.subscribe(
      "smartvest/fall/cancel", 1);

    if (fallState == FALL_WARNING) {
      publishFallPending();
    }
  }
}

// =====================================================
// MQTT SENSOR DATA PUBLISHING
// =====================================================

void publishMQTTData() {
  if (!mqtt.connected()) return;

  unsigned long now = millis();

  if (fallState == FALL_WARNING &&
      !fallPendingPublished) {
    publishFallPending();
  }

  if (now - lastMQTTVitals >=
      MQTT_VITALS_INTERVAL) {

    lastMQTTVitals = now;

    bool finger =
      max30102OK &&
      lastIRValue > FINGER_THRESHOLD;

    bool hrOK =
      finger &&
      validHeartRate &&
      heartRate >= 40 &&
      heartRate <= 180 &&
      now - lastValidHR < 3000;

    bool oxOK =
      finger &&
      validSpO2 &&
      spo2 >= 0 &&
      spo2 <= 100;

    char payload[64];

    // Heart rate
    if (hrOK) {
      snprintf(
        payload, sizeof(payload),
        "{\"heart_rate\":%ld}",
        (long)heartRate);
    } else {
      snprintf(
        payload, sizeof(payload),
        "{\"heart_rate\":null}");
    }

    mqtt.publish(
      "smartvest/heart_rate", payload);

    // Oxygen saturation
    if (oxOK) {
      snprintf(
        payload, sizeof(payload),
        "{\"spo2\":%ld}",
        (long)spo2);
    } else {
      snprintf(
        payload, sizeof(payload),
        "{\"spo2\":null}");
    }

    mqtt.publish(
      "smartvest/spo2", payload);

    // Temperature
    if (tmpOK) {
      snprintf(
        payload, sizeof(payload),
        "{\"temperature_c\":%.2f}",
        temperatureC);
    } else {
      snprintf(
        payload, sizeof(payload),
        "{\"temperature_c\":null}");
    }

    mqtt.publish(
      "smartvest/temperature", payload);

    // Fall detection
    char fallPayload[128];

    snprintf(
      fallPayload,
      sizeof(fallPayload),
      "{\"fall\":%d,\"state\":\"%s\"}",
      fallState == FALL_CONFIRMED ? 1 : 0,
      getFallStateText()
    );

    mqtt.publish(
      "smartvest/fall", fallPayload);
  }

  // ===================================================
  // SIMULATED ECG MQTT
  // ===================================================

  if (now - lastMQTTECG >= MQTT_ECG_INTERVAL) {
    lastMQTTECG = now;

    char payload[96];

    snprintf(
      payload,
      sizeof(payload),
      "{\"sample\":%.1f,\"valid\":%s,"
      "\"trial\":true,\"ms\":%lu}",
      latestTrialECG,
      latestTrialECGValid ? "true" : "false",
      now
    );

    mqtt.publish(
      "smartvest/ecg_trial", payload);
  }

  // ===================================================
  // REAL AD8232 ECG MQTT
  // ===================================================

  if (now - lastRealECGPublish >=
      MQTT_ECG_INTERVAL) {

    lastRealECGPublish = now;

    char payload[96];

    snprintf(
      payload,
      sizeof(payload),
      "{\"sample\":%d,\"valid\":%s,"
      "\"ms\":%lu}",
      realECGValue,
      realECGValid ? "true" : "false",
      now
    );

    mqtt.publish(
      "smartvest/ecg_real", payload);
  }
}

// =====================================================
// ESP32 SETUP
// =====================================================

void setup() {
  Serial.begin(115200);

  // AD8232 pins
  pinMode(ECG_SIGNAL_PIN, INPUT);
  pinMode(ECG_LO_PLUS_PIN, INPUT);
  pinMode(ECG_LO_MINUS_PIN, INPUT);

  analogReadResolution(12);

  connectWiFiNonBlocking();

  delay(1000);

  Serial.println("SMART COMPRESSION VEST");

  // MAX30102 I2C
  Wire.begin(MAX_SDA, MAX_SCL);
  Wire.setClock(100000);
  Wire.setTimeOut(50);

  // MPU6050 and TMP117 I2C
  Wire1.begin(SENSOR_SDA, SENSOR_SCL);
  Wire1.setClock(100000);

  delay(500);

  // Sensor initialization
  initializeMAX30102();
  initializeMPU();

  // Optimize upright posture
  calibrateFallPosture();

  initializeTMP117();

  Serial.println("AD8232 ECG INITIALIZED");
  Serial.println("ALL INITIALIZATION COMPLETE");
}

// =====================================================
// MAIN LOOP
// =====================================================

void loop() {
  // MAX30102
  processMAX30102();
  recoverMAX30102IfNeeded();

  // MPU6050 fall detection
  if (millis() - lastFallSample >=
      FALL_SAMPLE_INTERVAL) {

    lastFallSample = millis();
    updateFallDetection();
  }

  // TMP117
  static unsigned long lastTMPRead = 0;

  if (tmpOK &&
      millis() - lastTMPRead >= 250) {

    lastTMPRead = millis();
    readTMP117();
  }

  // Both ECG modes
  printSimulatedECG();
  readAD8232ECG();

  // Wireless communication
  maintainMQTT();
  publishMQTTData();

#if !ECG_PLOTTER_MODE
  if (millis() - lastPrint >= PRINT_INTERVAL) {
    lastPrint = millis();

    Serial.println("SENSOR READINGS");

    printMAX30102();
    printTMP117();
    printMPU();

    Serial.print("AD8232 ECG: ");
    Serial.println(realECGValue);

    Serial.print("ECG Leads Connected: ");
    Serial.println(realECGValid ? "YES" : "NO");
  }
#endif
}
