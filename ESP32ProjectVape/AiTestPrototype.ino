// Vape Detector - PMS5003 + BME680 combined
// - Reads both sensors without blocking each other
// - Learns a "normal air" baseline, then flags sudden changes that look like vaping
// - Prints a summary to Serial every 2 s
// - Serves a live dashboard: join Wi-Fi "VapeDetector" and open http://192.168.4.1
//
// Libraries: Adafruit BME680 + Adafruit Unified Sensor (Library Manager)

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Adafruit_Sensor.h>
#include "Adafruit_BME680.h"

// ---------------- Pins (same as your working PMS test) ----------------
#define PMS_RX_PIN 18   // to PMS5003 TX (pin 5)
#define PMS_TX_PIN 17   // to PMS5003 RX (pin 4)
#define PMS_SERIAL Serial1
// BME680 uses the board's default I2C pins, same as your BME test

// ---------------- Wi-Fi hotspot ----------------
const char* AP_NAME = "VapeDetector";
const char* AP_PASS = "vape1234";   // 8+ characters

// ---------------- Detection tuning (adjust after real tests) ----------------
const float PM25_SPIKE    = 25.0;   // ug/m3 above baseline counts as a particle spike
const float GAS_DROP_PCT  = 15.0;   // % drop in gas resistance below baseline (VOCs)
const float HUM_RISE      = 3.0;    // %RH above baseline (vape aerosol is moist)
const unsigned long WARMUP_MS = 3UL * 60UL * 1000UL;  // BME680 gas heater settling time
const unsigned long REPORT_MS = 2000;                 // how often to print / update baseline

// ---------------- Readings ----------------
// PMS5003
uint16_t pm1 = 0, pm25 = 0, pm10 = 0;
uint16_t cnt03 = 0, cnt05 = 0, cnt10 = 0, cnt25 = 0;   // particles per 0.1 L
int aqi = 0;
bool pmsHasData = false;
unsigned long pmsChecksumErrors = 0;

// BME680
float tempC = 0, humidity = 0, pressureHpa = 0, gasKOhm = 0;
bool bmeOK = false, bmeHasData = false;

// Baselines + detection
bool  baselineReady = false;
float pm25Base = 0, gasBase = 0, humBase = 0;
float pm25Spike = 0, gasDropPct = 0, humRise = 0;
bool  vapeDetected = false;
String statusText = "Starting";

WebServer server(80);
Adafruit_BME680 bme;

// ======================================================================
// PMS5003
// ======================================================================
bool verifyChecksum(uint8_t* frame, uint16_t length) {
  uint16_t sum = 0;
  for (int i = 0; i < length - 2; i++) sum += frame[i];
  uint16_t received = (frame[length - 2] << 8) | frame[length - 1];
  return sum == received;
}

int calculateAQI(float v) {
  struct Bp { float lo, hi; int aLo, aHi; };
  static const Bp bp[] = {               // US EPA PM2.5 breakpoints (May 2024)
    {0.0, 9.0, 0, 50}, {9.0, 35.4, 51, 100}, {35.4, 55.4, 101, 150},
    {55.4, 125.4, 151, 200}, {125.4, 225.4, 201, 300}, {225.4, 325.4, 301, 500}
  };
  if (v <= 0) return 0;
  if (v >= 325.4) return 500;
  for (auto& b : bp) {
    if (v >= b.lo && v <= b.hi)
      return (int)((b.aHi - b.aLo) / (b.hi - b.lo) * (v - b.lo) + b.aLo + 0.5);
  }
  return 0;
}

const char* aqiLabel(int a) {
  if (a <= 50)  return "Good";
  if (a <= 100) return "Moderate";
  if (a <= 150) return "Unhealthy (sensitive)";
  if (a <= 200) return "Unhealthy";
  if (a <= 300) return "Very Unhealthy";
  return "Hazardous";
}

void parseFrame(uint8_t* f) {
  int total = ((f[2] << 8) | f[3]) + 4;
  if (!verifyChecksum(f, total)) { pmsChecksumErrors++; return; }

  pm1   = (f[10] << 8) | f[11];   // atmospheric values, ug/m3
  pm25  = (f[12] << 8) | f[13];
  pm10  = (f[14] << 8) | f[15];
  cnt03 = (f[16] << 8) | f[17];   // >0.3 um  <- vape aerosol shows up most here
  cnt05 = (f[18] << 8) | f[19];   // >0.5 um
  cnt10 = (f[20] << 8) | f[21];   // >1.0 um
  cnt25 = (f[22] << 8) | f[23];   // >2.5 um  <- dust shows up more here
  aqi = calculateAQI(pm25);
  pmsHasData = true;
}

// Same header-sync logic as your test sketch, called every loop
void readPMS() {
  static uint8_t buf[64];
  static int idx = 0;

  while (PMS_SERIAL.available()) {
    uint8_t b = PMS_SERIAL.read();
    if (idx == 0 && b != 0x42) continue;
    if (idx == 1 && b != 0x4D) { idx = (b == 0x42) ? 1 : 0; continue; }
    buf[idx++] = b;

    if (idx >= 4) {
      int total = ((buf[2] << 8) | buf[3]) + 4;
      if (total > 64) { idx = 0; continue; }
      if (idx >= total) { parseFrame(buf); idx = 0; }
    }
  }
}

// ======================================================================
// BME680 (non-blocking, so the PMS serial buffer never overflows)
// ======================================================================
void readBME() {
  static bool busy = false;
  static unsigned long endTime = 0, lastStart = 0;
  if (!bmeOK) return;

  if (!busy && millis() - lastStart >= REPORT_MS) {
    endTime = bme.beginReading();
    if (endTime != 0) { busy = true; lastStart = millis(); }
  }
  if (busy && millis() >= endTime) {
    if (bme.endReading()) {
      tempC       = bme.temperature;
      humidity    = bme.humidity;
      pressureHpa = bme.pressure / 100.0;
      gasKOhm     = bme.gas_resistance / 1000.0;
      bmeHasData  = true;
    }
    busy = false;
  }
}

// ======================================================================
// Baseline + detection
// ======================================================================
void updateDetection() {
  if (!pmsHasData || !bmeHasData) { statusText = "Waiting for sensors"; return; }

  if (!baselineReady) {
    pm25Base = pm25; gasBase = gasKOhm; humBase = humidity;
    baselineReady = true;
  }

  bool warm = millis() > WARMUP_MS;

  pm25Spike  = pm25 - pm25Base;
  gasDropPct = gasBase > 0 ? (gasBase - gasKOhm) / gasBase * 100.0 : 0;
  humRise    = humidity - humBase;

  bool pmHit  = pm25Spike  >= PM25_SPIKE;
  bool gasHit = gasDropPct >= GAS_DROP_PCT;
  bool humHit = humRise    >= HUM_RISE;

  // Vaping = big particle spike PLUS a gas or humidity change
  vapeDetected = warm && pmHit && (gasHit || humHit);

  if (!warm)              statusText = "Warming up";
  else if (vapeDetected)  statusText = "VAPE LIKELY";
  else if (pmHit)         statusText = "Particle spike";
  else                    statusText = "Clear";

  // Baseline follows slow changes in the room, but freezes during an event.
  // Fast while warming up (gas sensor drifts a lot), slow afterwards (~3 min).
  float a = warm ? 0.01 : 0.2;
  if (!pmHit && !gasHit && !humHit) {
    pm25Base += a * (pm25 - pm25Base);
    gasBase  += a * (gasKOhm - gasBase);
    humBase  += a * (humidity - humBase);
  }
}

void printSummary() {
  Serial.println("=========== VAPE DETECTOR ===========");
  Serial.printf("STATUS: %s\n", statusText.c_str());
  Serial.printf("PM1 %u | PM2.5 %u | PM10 %u ug/m3   AQI %d (%s)\n",
                pm1, pm25, pm10, aqi, aqiLabel(aqi));
  Serial.printf("Counts/0.1L  >0.3um %u  >0.5um %u  >1.0um %u  >2.5um %u\n",
                cnt03, cnt05, cnt10, cnt25);
  Serial.printf("Temp %.1f C | Hum %.1f %% | Press %.1f hPa | Gas %.1f kOhm\n",
                tempC, humidity, pressureHpa, gasKOhm);
  Serial.printf("vs baseline: PM2.5 %+.1f | Gas %-.1f%% drop | Hum %+.1f %%RH\n",
                pm25Spike, gasDropPct, humRise);
  if (pmsChecksumErrors) Serial.printf("(PMS checksum errors: %lu)\n", pmsChecksumErrors);
  Serial.println();
}

// ======================================================================
// Web dashboard
// ======================================================================
const char PAGE[] PROGMEM = R"HTML(
<!DOCTYPE html><html><head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Vape Detector</title>
<style>
 body{font-family:sans-serif;background:#111;color:#eee;margin:0;padding:16px}
 #banner{border-radius:12px;padding:16px;font-size:24px;font-weight:bold;text-align:center;margin-bottom:12px;background:#333}
 .grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
 .card{background:#222;border-radius:10px;padding:12px}
 .label{font-size:13px;color:#999}
 .val{font-size:26px;font-weight:bold}
 .sub{font-size:13px;color:#aaa;margin-top:4px}
 h2{font-size:15px;color:#999;margin:16px 0 8px}
</style></head><body>
<div id="banner">Connecting...</div>
<h2>Detection signals</h2>
<div class="grid">
 <div class="card"><div class="label">PM2.5</div><div class="val" id="pm25">-</div><div class="sub" id="pmspike"></div></div>
 <div class="card"><div class="label">Gas resistance (kOhm)</div><div class="val" id="gas">-</div><div class="sub" id="gasdrop"></div></div>
 <div class="card"><div class="label">Humidity (%)</div><div class="val" id="hum">-</div><div class="sub" id="humrise"></div></div>
 <div class="card"><div class="label">Particles &gt;0.3um /0.1L</div><div class="val" id="c03">-</div><div class="sub" id="c25"></div></div>
</div>
<h2>Air quality</h2>
<div class="grid">
 <div class="card"><div class="label">AQI (instant)</div><div class="val" id="aqi">-</div><div class="sub" id="aqil"></div></div>
 <div class="card"><div class="label">PM1 / PM10</div><div class="val" id="pm110">-</div></div>
 <div class="card"><div class="label">Temperature (C)</div><div class="val" id="temp">-</div></div>
 <div class="card"><div class="label">Pressure (hPa)</div><div class="val" id="pres">-</div></div>
</div>
<script>
const $=id=>document.getElementById(id);
const colors={"VAPE LIKELY":"#c62828","Particle spike":"#ef6c00","Clear":"#2e7d32","Warming up":"#455a64"};
async function update(){
 try{
  const d=await (await fetch('/data')).json();
  $('banner').textContent=d.status; $('banner').style.background=colors[d.status]||'#333';
  $('pm25').textContent=d.pm25; $('pmspike').textContent=(d.pmSpike>=0?'+':'')+d.pmSpike.toFixed(1)+' vs normal';
  $('gas').textContent=d.gas.toFixed(1); $('gasdrop').textContent=d.gasDrop.toFixed(1)+'% below normal';
  $('hum').textContent=d.hum.toFixed(1); $('humrise').textContent=(d.humRise>=0?'+':'')+d.humRise.toFixed(1)+' vs normal';
  $('c03').textContent=d.c03; $('c25').textContent='>2.5um: '+d.c25;
  $('aqi').textContent=d.aqi; $('aqil').textContent=d.aqiLabel;
  $('pm110').textContent=d.pm1+' / '+d.pm10;
  $('temp').textContent=d.temp.toFixed(1); $('pres').textContent=d.pres.toFixed(1);
 }catch(e){ $('banner').textContent='Lost connection'; $('banner').style.background='#333'; }
}
setInterval(update,2000); update();
</script></body></html>
)HTML";

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleData() {
  char json[512];
  snprintf(json, sizeof(json),
    "{\"status\":\"%s\",\"pm1\":%u,\"pm25\":%u,\"pm10\":%u,\"aqi\":%d,\"aqiLabel\":\"%s\","
    "\"c03\":%u,\"c05\":%u,\"c10\":%u,\"c25\":%u,"
    "\"temp\":%.2f,\"hum\":%.2f,\"pres\":%.2f,\"gas\":%.2f,"
    "\"pmSpike\":%.2f,\"gasDrop\":%.2f,\"humRise\":%.2f}",
    statusText.c_str(), pm1, pm25, pm10, aqi, aqiLabel(aqi),
    cnt03, cnt05, cnt10, cnt25,
    tempC, humidity, pressureHpa, gasKOhm,
    pm25Spike, gasDropPct, humRise);
  server.send(200, "application/json", json);
}

// ======================================================================
void setup() {
  Serial.begin(115200);
  PMS_SERIAL.begin(9600, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);
  delay(1000);
  Serial.println("Vape Detector - PMS5003 + BME680");

  bmeOK = bme.begin() || bme.begin(0x76);   // 0x77 default, 0x76 on some boards
  if (bmeOK) {
    bme.setTemperatureOversampling(BME680_OS_8X);
    bme.setHumidityOversampling(BME680_OS_2X);
    bme.setPressureOversampling(BME680_OS_4X);
    bme.setIIRFilterSize(BME680_FILTER_SIZE_3);
    bme.setGasHeater(320, 150);
  } else {
    Serial.println("BME680 not found - check wiring (continuing with PMS only)");
  }

  WiFi.softAP(AP_NAME, AP_PASS);
  Serial.printf("Dashboard: join Wi-Fi \"%s\" and open http://%s\n\n",
                AP_NAME, WiFi.softAPIP().toString().c_str());
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
}

void loop() {
  readPMS();
  readBME();
  server.handleClient();

  static unsigned long lastReport = 0;
  if (millis() - lastReport >= REPORT_MS) {
    lastReport = millis();
    updateDetection();
    printSummary();
  }
}
