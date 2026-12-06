#include <Arduino.h>
#include <HardwareSerial.h>

// PMS5003 UART pins (verified working with your wiring)
#define PMS_RX_PIN 18  // Connects to PMS5003 TX (Pin 5)
#define PMS_TX_PIN 17  // Connects to PMS5003 RX (Pin 4)
#define PMS_SERIAL Serial1

// Global sensor readings
uint16_t currentPM1 = 0;
uint16_t currentPM25 = 0;
uint16_t currentPM10 = 0;
int currentAQI = 0;

int calculateAQI(float pm25);
void parseFrame(uint8_t* frame);
void printAQIInfo(int aqi);
bool verifyChecksum(uint8_t* frame, uint16_t length);

void setup() {
  Serial.begin(115200);
  PMS_SERIAL.begin(9600, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);

  delay(2000);

  Serial.println("PMS5003 - Air Quality & Particle Monitor");
  Serial.println("========================================");
  Serial.println("Waiting for sensor data...\n");
}

void loop() {
  static uint8_t buffer[64];
  static int index = 0;

  while (PMS_SERIAL.available()) {
    uint8_t byteIn = PMS_SERIAL.read();

    // Sync to the 0x42 0x4D header bytes
    if (index == 0 && byteIn != 0x42) continue;
    if (index == 1 && byteIn != 0x4D) {
      index = (byteIn == 0x42) ? 1 : 0;
      continue;
    }

    buffer[index++] = byteIn;

    // Once we have the 4-byte header, check total expected length (standard PMS5003 = 32 bytes)
    if (index >= 4) {
      uint16_t frame_len = (buffer[2] << 8) | buffer[3];
      int total_len = frame_len + 4;

      if (total_len > 64) {
        index = 0;  // Invalid length, reset buffer
        continue;
      }

      if (index >= total_len) {
        parseFrame(buffer);
        index = 0;
      }
    }
  }
}

bool verifyChecksum(uint8_t* frame, uint16_t length) {
  uint16_t checksum = 0;
  for (int i = 0; i < length - 2; i++) {
    checksum += frame[i];
  }
  uint16_t received_checksum = (frame[length - 2] << 8) | frame[length - 1];
  return checksum == received_checksum;
}

int calculateAQI(float pm25) {
  struct Breakpoint {
    float lowPM25;
    float highPM25;
    int lowAQI;
    int highAQI;
  };

  // Updated US EPA PM2.5 breakpoints (effective May 2024)
  static const Breakpoint breakpoints[] = {
    {0.0,   9.0,   0,   50},
    {9.0,   35.4,  51,  100},
    {35.4,  55.4,  101, 150},
    {55.4,  125.4, 151, 200},
    {125.4, 225.4, 201, 300},
    {225.4, 325.4, 301, 500}
  };

  if (pm25 <= 0.0) return 0;
  if (pm25 >= 325.4) return 500;

  for (int i = 0; i < 6; i++) {
    if (pm25 >= breakpoints[i].lowPM25 && pm25 <= breakpoints[i].highPM25) {
      float aqi = ((float)(breakpoints[i].highAQI - breakpoints[i].lowAQI) /
                  (breakpoints[i].highPM25 - breakpoints[i].lowPM25)) *
                  (pm25 - breakpoints[i].lowPM25) + breakpoints[i].lowAQI;
      return (int)(aqi + 0.5);
    }
  }
  return 0;
}

void printAQIInfo(int aqi) {
  Serial.printf("AQI: %d - ", aqi);

  if (aqi <= 50) {
    Serial.println("Good");
  } else if (aqi <= 100) {
    Serial.println("Moderate");
  } else if (aqi <= 150) {
    Serial.println("Unhealthy for Sensitive Groups");
  } else if (aqi <= 200) {
    Serial.println("Unhealthy");
  } else if (aqi <= 300) {
    Serial.println("Very Unhealthy");
  } else {
    Serial.println("Hazardous");
  }
}

void parseFrame(uint8_t* frame) {
  uint16_t frame_len = (frame[2] << 8) | frame[3];
  int total_len = frame_len + 4;

  // Throttle Serial output to once every 2 seconds while keeping buffer drained
  static unsigned long lastPrint = 0;
  if (millis() - lastPrint < 2000) {
    return;
  }
  lastPrint = millis();

  if (!verifyChecksum(frame, total_len)) {
    Serial.println("⚠️ CHECKSUM ERROR!");
    return;
  }

  // Extract atmospheric (environmental) PM values in ug/m3
  currentPM1  = (frame[10] << 8) | frame[11];
  currentPM25 = (frame[12] << 8) | frame[13];
  currentPM10 = (frame[14] << 8) | frame[15];

  // Extract particle counts per 0.1L of air
  uint16_t particles_03um  = (frame[16] << 8) | frame[17];
  uint16_t particles_05um  = (frame[18] << 8) | frame[19];
  uint16_t particles_10um  = (frame[20] << 8) | frame[21];
  uint16_t particles_25um  = (frame[22] << 8) | frame[23];
  uint16_t particles_50um  = (frame[24] << 8) | frame[25];
  uint16_t particles_100um = (frame[26] << 8) | frame[27];

  currentAQI = calculateAQI(currentPM25);

  Serial.println("=== SENSOR READINGS ===");
  Serial.printf("PM1.0:  %u ug/m3\n", currentPM1);
  Serial.printf("PM2.5:  %u ug/m3\n", currentPM25);
  Serial.printf("PM10:   %u ug/m3\n\n", currentPM10);

  Serial.println("=== PARTICLE COUNTS (per 0.1L) ===");
  Serial.printf(">0.3um:  %u\n", particles_03um);
  Serial.printf(">0.5um:  %u\n", particles_05um);
  Serial.printf(">1.0um:  %u\n", particles_10um);
  Serial.printf(">2.5um:  %u\n", particles_25um);
  Serial.printf(">5.0um:  %u\n", particles_50um);
  Serial.printf(">10um:   %u\n\n", particles_100um);

  Serial.println("=== AIR QUALITY INDEX ===");
  printAQIInfo(currentAQI);
  Serial.println("==================================\n");
}
