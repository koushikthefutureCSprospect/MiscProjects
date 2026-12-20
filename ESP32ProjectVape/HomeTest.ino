// Vape Detector - PMS5003 + BME680 combined  ** HOME TEST VERSION (always on) **
// - Reads both sensors without blocking each other
// - Learns a "normal air" baseline, then flags sudden changes that look like vaping
// - Prints a summary to Serial every 2 s
// - NEW: joins the school Wi-Fi and uploads every reading to a Google Sheet
//        (batched every 30 s, queued in memory if the network drops)
// - NEW: sleeps outside school hours (PMS5003 fan + laser off, ESP32 deep sleep)
// - Optional hotspot dashboard: join Wi-Fi "VapeDetector" and open http://192.168.4.1
//   The Mark buttons now also tag the rows that go to the spreadsheet.
//
// Libraries: Adafruit BME680 + Adafruit Unified Sensor (Library Manager)
// HTTPClient / WiFiClientSecure come with the ESP32 board package.

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
#include <esp_sleep.h>
#include <Adafruit_Sensor.h>
#include "Adafruit_BME680.h"

// ---------------- Pins (same as your working PMS test) ----------------
#define PMS_RX_PIN 18   // to PMS5003 TX (pin 5)
#define PMS_TX_PIN 17   // to PMS5003 RX (pin 4)  <- also used to send sleep/wake commands
#define PMS_SERIAL Serial1
// BME680 uses the board's default I2C pins, same as your BME test

// ---------------- Home Wi-Fi (2.4 GHz) for testing ----------------
const char* WIFI_SSID = "Exceed";
const char* WIFI_PASS = "EXadmiNthr33";

// ---------------- Google Sheets ----------------
// Paste the Web app URL you get when you deploy the Apps Script
const char* SHEETS_URL = "https://script.google.com/macros/s/AKfycbzVTaJCVWxkwYrToOOxXp3hWWqPYtvLx1EZ6V_3w67RjkSFWLPVpZsWIHZWTyyWRNsRlA/exec";
const char* SHEETS_KEY = "koushik-vape-project";   // must match KEY in the Apps Script
const char* DEVICE_ID  = "washroom-1";                       // one tab per detector in the sheet
const unsigned long UPLOAD_MS = 30000;                       // send a batch every 30 s

// ---------------- Optional phone hotspot ----------------
// Handy for live viewing and the Mark buttons during tests.
// IT may not want extra Wi-Fi networks in the building: set to false if asked.
const bool  KEEP_HOTSPOT = true;
const char* AP_NAME = "VapeDetector";
const char* AP_PASS = "change-this-password";   // 8+ characters, not guessable

// ---------------- School-hours schedule (Toronto time) ----------------
const char* TZ_INFO = "EST5EDT,M3.2.0,M11.1.0";
// TESTING: always on. For school, change back to 7, 30 / 17, 30 / true
const int  ON_HOUR  = 0,  ON_MIN  = 0;
const int  OFF_HOUR = 23, OFF_MIN = 59;
const bool WEEKDAYS_ONLY = false;

// ---------------- Detection tuning (adjust after real tests) ----------------
const float PM25_SPIKE    = 25.0;   // ug/m3 above baseline counts as a particle spike
const float GAS_DROP_PCT  = 15.0;   // % drop in gas resistance below baseline (VOCs)
const float HUM_RISE      = 3.0;    // %RH above baseline (vape aerosol is moist)
const unsigned long WARMUP_MS = 3UL * 60UL * 1000UL;  // BME680 gas heater settling time
const unsigned long REPORT_MS = 2000;                 // how often to print / log / update baseline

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
String pendingMark = "";            // set by the phone's Mark buttons, goes into the next row

// Upload queue (see "Upload queue" section)
struct Row { uint32_t ms; char text[180]; };
const int QUEUE_MAX = 300;
Row queueRows[QUEUE_MAX];
int qHead = 0, qCount = 0;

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

// Sleep / wake over UART, so no extra wire to the SET pin is needed.
// Frame: 42 4D CMD 00 DATA checksumHi checksumLo
void pmsCommand(uint8_t cmd, uint8_t data) {
  uint8_t f[7] = {0x42, 0x4D, cmd, 0x00, data, 0, 0};
  uint16_t sum = 0;
  for (int i = 0; i < 5; i++) sum += f[i];
  f[5] = sum >> 8;
  f[6] = sum & 0xFF;
  PMS_SERIAL.write(f, 7);
  PMS_SERIAL.flush();
}
void pmsSleep() { pmsCommand(0xE4, 0x00); }   // fan + laser off (~200 uA)
void pmsWake()  { pmsCommand(0xE4, 0x01); }   // needs ~30 s before readings are stable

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
  Serial.printf("STATUS: %s   Wi-Fi: %s   queued rows: %d\n", statusText.c_str(),
                WiFi.status() == WL_CONNECTED ? "connected" : "offline", qCount);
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
// Upload queue -> Google Sheets
// Rows wait here until uploaded. If Wi-Fi is down, up to QUEUE_MAX rows
// (10 minutes at one row per 2 s) are kept; after that the oldest are dropped.
// ======================================================================
void queueRow() {
  if (!pmsHasData) return;
  int tail = (qHead + qCount) % QUEUE_MAX;     // when full, this is the oldest row
  Row& r = queueRows[tail];
  r.ms = millis();
  snprintf(r.text, sizeof(r.text),
           "%u,%u,%u,%u,%u,%u,%u,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%s,%s",
           pm1, pm25, pm10, cnt03, cnt05, cnt10, cnt25,
           tempC, humidity, pressureHpa, gasKOhm,
           pm25Spike, gasDropPct, humRise,
           statusText.c_str(), pendingMark.c_str());
  pendingMark = "";
  if (qCount == QUEUE_MAX) qHead = (qHead + 1) % QUEUE_MAX;
  else qCount++;
}

// Sends up to 60 rows. Each row carries its age in seconds; the Apps Script
// turns that into a timestamp, so this works even if the school blocks NTP.
bool uploadRows() {
  if (qCount == 0) return true;
  if (WiFi.status() != WL_CONNECTED) return false;

  int n = min(qCount, 60);
  uint32_t now = millis();
  String body;
  body.reserve(n * 110);
  for (int i = 0; i < n; i++) {
    Row& r = queueRows[(qHead + i) % QUEUE_MAX];
    body += String((now - r.ms) / 1000.0, 1);
    body += ',';
    body += r.text;
    body += '\n';
  }

  WiFiClientSecure client;
  client.setInsecure();          // skips certificate checking: fine for this data
  HTTPClient http;
  String url = String(SHEETS_URL) + "?key=" + SHEETS_KEY + "&device=" + DEVICE_ID;
  if (!http.begin(client, url)) return false;
  http.setTimeout(10000);
  http.addHeader("Content-Type", "text/plain");
  int code = http.POST(body);
  http.end();

  // Apps Script saves the data, then answers with a 302 redirect: both mean success
  bool ok = (code == 200 || code == 302);
  if (ok) { qHead = (qHead + n) % QUEUE_MAX; qCount -= n; }
  Serial.printf("Upload %d rows -> HTTP %d (%d still queued)\n", n, code, qCount);
  return ok;
}

// One-time check at startup that the URL and key are right (prints to Serial)
void checkSheets() {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  String url = String(SHEETS_URL) + "?key=" + SHEETS_KEY;
  if (!http.begin(client, url)) { Serial.println("Sheets check: bad URL"); return; }
  int code = http.GET();
  if (code > 0) Serial.printf("Sheets check: HTTP %d, reply: %s\n", code, http.getString().c_str());
  else          Serial.printf("Sheets check failed: %s\n", http.errorToString(code).c_str());
  http.end();
}

// ======================================================================
// Wi-Fi, clock and school-hours schedule
// ======================================================================
bool connectWiFi(unsigned long timeoutMs) {
  WiFi.mode(WIFI_STA);
  if (strlen(WIFI_PASS) > 0) WiFi.begin(WIFI_SSID, WIFI_PASS);
  else                       WiFi.begin(WIFI_SSID);
  WiFi.setAutoReconnect(true);
  Serial.printf("Connecting to %s", WIFI_SSID);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < timeoutMs) {
    delay(250);
    Serial.print('.');
  }
  bool ok = WiFi.status() == WL_CONNECTED;
  Serial.println(ok ? " connected, IP " + WiFi.localIP().toString() : " failed (will keep retrying)");
  return ok;
}

bool timeValid() { return time(nullptr) > 1700000000; }   // i.e. after Nov 2023

bool inActiveHours(const tm& t) {
  if (WEEKDAYS_ONLY && (t.tm_wday == 0 || t.tm_wday == 6)) return false;
  int m = t.tm_hour * 60 + t.tm_min;
  return m >= ON_HOUR * 60 + ON_MIN && m < OFF_HOUR * 60 + OFF_MIN;
}

bool isActiveNow() {
  time_t now = time(nullptr);
  tm t;
  localtime_r(&now, &t);
  return inActiveHours(t);
}

time_t nextOnTime(time_t now) {
  tm today;
  localtime_r(&now, &today);
  for (int d = 0; d < 8; d++) {
    tm c = today;
    c.tm_mday += d;
    c.tm_hour = ON_HOUR; c.tm_min = ON_MIN; c.tm_sec = 0; c.tm_isdst = -1;
    time_t cand = mktime(&c);
    tm chk;
    localtime_r(&cand, &chk);
    bool weekend = (chk.tm_wday == 0 || chk.tm_wday == 6);
    if (cand > now && !(WEEKDAYS_ONLY && weekend)) return cand;
  }
  return now + 3600;
}

void sleepUntilMorning() {
  for (int i = 0; i < 6 && qCount > 0; i++) {     // send whatever is still queued
    if (!uploadRows()) break;
  }
  pmsSleep();
  time_t now = time(nullptr);
  long secs = (long)(nextOnTime(now) - now);
  // The ESP32's sleep timer drifts by minutes over a night, so wake at least
  // hourly, re-check the real time over Wi-Fi, and go back to sleep if it's early.
  if (secs > 3600) secs = 3600;
  if (secs < 30) secs = 30;
  Serial.printf("Outside school hours: sleeping %ld s\n", secs);
  Serial.flush();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  esp_sleep_enable_timer_wakeup((uint64_t)secs * 1000000ULL);
  esp_deep_sleep_start();
}

// ======================================================================
// Web dashboard (hotspot)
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
 .btns{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin:8px 0}
 button{font-size:16px;padding:12px;border:0;border-radius:10px;background:#1565c0;color:#fff}
 button.mark{background:#6a1b9a}
 button.danger{background:#555}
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
<h2>Labels (also sent to the Google Sheet)</h2>
<div class="sub" id="cloud">-</div>
<div class="btns">
 <button class="mark" onclick="mark('vape')">Mark: vape</button>
 <button class="mark" onclick="mark('spray')">Mark: spray</button>
 <button class="mark" onclick="mark('other')">Mark: other</button>
 <button class="mark" onclick="mark('cleared')">Mark: cleared</button>
</div>
<div class="sub" id="loginfo">0 rows logged on this phone</div>
<div class="btns">
 <button onclick="downloadCSV()">Download CSV</button>
 <button class="danger" onclick="clearLog()">Clear log</button>
</div>
<script>
const $=id=>document.getElementById(id);
const colors={"VAPE LIKELY":"#c62828","Particle spike":"#ef6c00","Clear":"#2e7d32","Warming up":"#455a64"};

// ---- Phone-side backup log (same as before) ----
const HEADER='time,pm1,pm25,pm10,c03,c05,c10,c25,temp,hum,pres,gas,status,mark';
let rows=[], pendingMark='';
try{ rows=JSON.parse(localStorage.getItem('vapelog')||'[]'); }catch(e){}
function showCount(){ $('loginfo').textContent=rows.length+' rows logged on this phone'; }
function mark(m){
  pendingMark=m;
  fetch('/mark?m='+encodeURIComponent(m)).catch(()=>{});   // tag the spreadsheet row too
  $('loginfo').textContent='Marked "'+m+'" - '+rows.length+' rows logged on this phone';
}
function logRow(d){
  const t=new Date().toTimeString().slice(0,8);
  rows.push([t,d.pm1,d.pm25,d.pm10,d.c03,d.c05,d.c10,d.c25,
             d.temp.toFixed(2),d.hum.toFixed(2),d.pres.toFixed(2),d.gas.toFixed(2),
             d.status,pendingMark].join(','));
  pendingMark='';
  try{ localStorage.setItem('vapelog',JSON.stringify(rows)); }catch(e){}
  showCount();
}
function downloadCSV(){
  const blob=new Blob([HEADER+'\n'+rows.join('\n')+'\n'],{type:'text/csv'});
  const a=document.createElement('a');
  a.href=URL.createObjectURL(blob);
  a.download='vape_log_'+new Date().toISOString().slice(0,16).replace(/[:T]/g,'-')+'.csv';
  document.body.appendChild(a); a.click(); a.remove();
}
function clearLog(){
  if(confirm('Delete all logged data on this phone?')){
    rows=[]; try{ localStorage.removeItem('vapelog'); }catch(e){} showCount();
  }
}
showCount();

async function update(){
 try{
  const d=await (await fetch('/data')).json();
  logRow(d);
  $('banner').textContent=d.status; $('banner').style.background=colors[d.status]||'#333';
  $('pm25').textContent=d.pm25; $('pmspike').textContent=(d.pmSpike>=0?'+':'')+d.pmSpike.toFixed(1)+' vs normal';
  $('gas').textContent=d.gas.toFixed(1); $('gasdrop').textContent=d.gasDrop.toFixed(1)+'% below normal';
  $('hum').textContent=d.hum.toFixed(1); $('humrise').textContent=(d.humRise>=0?'+':'')+d.humRise.toFixed(1)+' vs normal';
  $('c03').textContent=d.c03; $('c25').textContent='>2.5um: '+d.c25;
  $('aqi').textContent=d.aqi; $('aqil').textContent=d.aqiLabel;
  $('pm110').textContent=d.pm1+' / '+d.pm10;
  $('temp').textContent=d.temp.toFixed(1); $('pres').textContent=d.pres.toFixed(1);
  $('cloud').textContent='School Wi-Fi: '+(d.wifi?'connected':'offline')+' | rows waiting to upload: '+d.queued;
 }catch(e){ $('banner').textContent='Lost connection'; $('banner').style.background='#333'; }
}
setInterval(update,2000); update();
</script></body></html>
)HTML";

void handleRoot() { server.send_P(200, "text/html", PAGE); }

void handleData() {
  char json[600];
  snprintf(json, sizeof(json),
    "{\"status\":\"%s\",\"pm1\":%u,\"pm25\":%u,\"pm10\":%u,\"aqi\":%d,\"aqiLabel\":\"%s\","
    "\"c03\":%u,\"c05\":%u,\"c10\":%u,\"c25\":%u,"
    "\"temp\":%.2f,\"hum\":%.2f,\"pres\":%.2f,\"gas\":%.2f,"
    "\"pmSpike\":%.2f,\"gasDrop\":%.2f,\"humRise\":%.2f,"
    "\"wifi\":%s,\"queued\":%d}",
    statusText.c_str(), pm1, pm25, pm10, aqi, aqiLabel(aqi),
    cnt03, cnt05, cnt10, cnt25,
    tempC, humidity, pressureHpa, gasKOhm,
    pm25Spike, gasDropPct, humRise,
    WiFi.status() == WL_CONNECTED ? "true" : "false", qCount);
  server.send(200, "application/json", json);
}

void handleMark() {
  String m = server.arg("m"), clean;
  for (size_t i = 0; i < m.length() && clean.length() < 20; i++)
    if (isalnum((unsigned char)m[i])) clean += m[i];   // keep it CSV-safe
  pendingMark = clean;
  server.send(200, "text/plain", "ok");
}

// ======================================================================
void setup() {
  Serial.begin(115200);
  PMS_SERIAL.setRxBufferSize(1024);    // room for ~30 frames while an upload is running
  PMS_SERIAL.begin(9600, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);
  delay(500);
  Serial.println("Vape Detector - PMS5003 + BME680 -> Google Sheets");

  // Clock first, so we know whether we should be awake at all
  bool online = connectWiFi(20000);
  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com");
  if (online) {
    tm t;
    getLocalTime(&t, 10000);
  }
  if (timeValid()) {
    if (!isActiveNow()) sleepUntilMorning();       // never returns
  } else {
    Serial.println("Clock not set (NTP blocked?) - running all the time until it syncs");
  }

  pmsWake();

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

  if (KEEP_HOTSPOT) {
    WiFi.softAP(AP_NAME, AP_PASS);           // runs alongside the school connection
    Serial.printf("Dashboard: join Wi-Fi \"%s\" and open http://%s\n",
                  AP_NAME, WiFi.softAPIP().toString().c_str());
  }
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.on("/mark", handleMark);
  server.begin();

  if (online) checkSheets();
  Serial.println();
}

void loop() {
  readPMS();
  readBME();
  server.handleClient();

  static unsigned long lastReport = 0, lastUpload = 0, lastSchedule = 0;
  if (millis() - lastReport >= REPORT_MS) {
    lastReport = millis();
    updateDetection();
    printSummary();
    queueRow();
  }
  if (millis() - lastUpload >= UPLOAD_MS) {
    lastUpload = millis();
    uploadRows();
  }
  if (millis() - lastSchedule >= 60000) {          // check the clock once a minute
    lastSchedule = millis();
    if (timeValid() && !isActiveNow()) sleepUntilMorning();
  }
}

