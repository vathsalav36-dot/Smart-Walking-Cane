#include <WiFi.h>
#include <WebServer.h>

// ==================== PIN DEFINITIONS ====================
#define TRIG_PIN    5
#define ECHO_PIN    18

#define GPS_RX_PIN  16   // Connect to NEO-6M TX
#define GPS_TX_PIN  17   // Connect to NEO-6M RX

#define BUZZER_PIN  19   // Active Piezo Buzzer
#define VIB_PIN     21   // Coin Vibration Motor

#define LED_R_PIN   22   // Common-Cathode RGB LED (via 220 ohm)
#define LED_G_PIN   23   // Common-Cathode RGB LED (via 220 ohm)
#define LED_B_PIN   25   // Common-Cathode RGB LED (via 220 ohm)

// ==================== CONFIGURATION ====================
const char* AP_SSID = "SmartCane-NITK";
const float ALERT_THRESHOLD_CM = 50.0f;
const float MIN_VALID_CM = 2.0f;
const float MAX_VALID_CM = 400.0f;

IPAddress localIP(192, 168, 4, 1);
IPAddress gateway(192, 168, 4, 1);
IPAddress subnet(255, 255, 255, 0);

WebServer server(80);

// ==================== SYSTEM STATE ====================
float currentDistanceCm = -1.0f;
bool validEcho = false;
bool isAlert = false;
bool lastAlertState = false;

// GPS Telemetry State
String nmeaBuffer = "";
bool gpsHasFix = false;
int gpsSatellites = 0;
String gpsLat = "--";
String gpsLon = "--";
unsigned long lastGpsByteMs = 0;

// Rolling Event Log (last 8 transitions)
const int MAX_LOGS = 8;
String eventLogs[MAX_LOGS];
int logCount = 0;

// ==================== HELPER FUNCTIONS ====================
void setRGB(bool r, bool g, bool b) {
  // Common-Cathode RGB LED: HIGH = ON, LOW = OFF
  digitalWrite(LED_R_PIN, r ? HIGH : LOW);
  digitalWrite(LED_G_PIN, g ? HIGH : LOW);
  digitalWrite(LED_B_PIN, b ? HIGH : LOW);
}

void addLog(const String& entry) {
  for (int i = MAX_LOGS - 1; i > 0; i--) {
    eventLogs[i] = eventLogs[i - 1];
  }
  unsigned long sec = millis() / 1000;
  eventLogs[0] = "[" + String(sec) + "s] " + entry;
  if (logCount < MAX_LOGS) logCount++;
}

float measureDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // 30,000 us timeout (~515 cm max)
  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) return -1.0f;

  float dist = (duration * 0.0343f) / 2.0f;
  if (dist < MIN_VALID_CM || dist > MAX_VALID_CM) return -1.0f;
  return dist;
}

String nmeaToDecimal(const String& raw, const String& hemi) {
  if (raw.length() < 4) return "--";
  int dotIdx = raw.indexOf('.');
  if (dotIdx < 2) return "--";

  float deg = raw.substring(0, dotIdx - 2).toFloat();
  float mins = raw.substring(dotIdx - 2).toFloat();
  float dec = deg + (mins / 60.0f);
  if (hemi == "S" || hemi == "W") dec = -dec;
  return String(dec, 6);
}

void parseNMEA(const String& line) {
  if (!line.startsWith("$GPGGA") && !line.startsWith("$GNGGA")) return;

  // Split comma-separated fields
  String fields[15];
  int fieldIdx = 0;
  int start = 0;
  for (int i = 0; i < (int)line.length() && fieldIdx < 15; i++) {
    if (line[i] == ',' || line[i] == '*') {
      fields[fieldIdx++] = line.substring(start, i);
      start = i + 1;
    }
  }

  if (fieldIdx >= 8) {
    int fixQuality = fields[6].toInt();
    gpsSatellites = fields[7].toInt();
    gpsHasFix = (fixQuality > 0);
    if (gpsHasFix) {
      gpsLat = nmeaToDecimal(fields[2], fields[3]);
      gpsLon = nmeaToDecimal(fields[4], fields[5]);
    } else {
      gpsLat = "--";
      gpsLon = "--";
    }
  }
}

void readGPS() {
  while (Serial2.available()) {
    char c = (char)Serial2.read();
    lastGpsByteMs = millis();
    if (c == '\n') {
      nmeaBuffer.trim();
      if (nmeaBuffer.length() > 6) parseNMEA(nmeaBuffer);
      nmeaBuffer = "";
    } else if (c != '\r') {
      nmeaBuffer += c;
      if (nmeaBuffer.length() > 120) nmeaBuffer = "";
    }
  }
}

// ==================== WEB DASHBOARD ====================
void handleRoot() {
  String html = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>SmartCane-NITK Telemetry</title>
  <style>
    body { font-family: Arial, sans-serif; background: #0f172a; color: #f8fafc; margin: 0; padding: 16px; }
    .container { max-width: 540px; margin: auto; }
    .header { background: #1e293b; padding: 16px; border-radius: 10px; border-left: 5px solid #38bdf8; margin-bottom: 14px; }
    .header h2 { margin: 0 0 4px 0; font-size: 20px; }
    .header p { margin: 0; font-size: 13px; color: #94a3b8; }
    .card { background: #1e293b; padding: 16px; border-radius: 10px; margin-bottom: 14px; }
    .label { font-size: 12px; text-transform: uppercase; color: #94a3b8; letter-spacing: 0.5px; }
    .value { font-size: 32px; font-weight: bold; margin: 6px 0; }
    .badge { display: inline-block; padding: 6px 14px; border-radius: 20px; font-weight: bold; font-size: 14px; }
    .clear { background: #166534; color: #bbf7d0; }
    .alert { background: #991b1b; color: #fecaca; }
    .grid { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; margin-top: 8px; }
    .subbox { background: #0f172a; padding: 10px; border-radius: 8px; font-size: 14px; }
    ul { list-style: none; padding: 0; margin: 8px 0 0 0; font-size: 13px; color: #cbd5e1; }
    li { padding: 5px 0; border-bottom: 1px solid #334155; }
  </style>
</head>
<body>
  <div class="container">
    <div class="header">
      <h2>Smart Walking Cane — NITK</h2>
      <p>AP: SmartCane-NITK (192.168.4.1) &bull; ME305 Mechatronic Systems</p>
    </div>

    <div class="card">
      <div class="label">Forward Obstacle Distance (Threshold: 50 cm)</div>
      <div class="value" id="dist">--</div>
      <span class="badge clear" id="status">Clear</span>
    </div>

    <div class="card">
      <div class="label">NEO-6M GPS Telemetry (UART2 @ 9600 baud)</div>
      <div class="grid">
        <div class="subbox"><strong>Fix Status:</strong> <span id="gpsFix">No Fix</span></div>
        <div class="subbox"><strong>Satellites:</strong> <span id="gpsSats">0</span></div>
        <div class="subbox"><strong>Latitude:</strong> <span id="gpsLat">--</span></div>
        <div class="subbox"><strong>Longitude:</strong> <span id="gpsLon">--</span></div>
      </div>
      <p style="font-size:12px; color:#94a3b8; margin:8px 0 0 0;">UART2 Stream: <span id="uartStat">Waiting...</span></p>
    </div>

    <div class="card">
      <div class="label">Recent Activity Log</div>
      <ul id="logs"><li>System initialized</li></ul>
    </div>
  </div>

  <script>
    async function poll() {
      try {
        const res = await fetch('/data');
        const d = await res.json();
        document.getElementById('dist').textContent = d.distance;
        const st = document.getElementById('status');
        st.textContent = d.status;
        st.className = 'badge ' + (d.status === 'ALERT' ? 'alert' : 'clear');
        document.getElementById('gpsFix').textContent = d.gpsFix;
        document.getElementById('gpsSats').textContent = d.gpsSats;
        document.getElementById('gpsLat').textContent = d.gpsLat;
        document.getElementById('gpsLon').textContent = d.gpsLon;
        document.getElementById('uartStat').textContent = d.uartActive ? 'Active (NMEA receiving)' : 'No serial data';
        const ul = document.getElementById('logs');
        ul.innerHTML = d.logs.map(item => `<li>${item}</li>`).join('');
      } catch (e) {}
    }
    setInterval(poll, 500);
    poll();
  </script>
</body>
</html>
)rawliteral";
  server.send(200, "text/html", html);
}

void handleData() {
  String distStr = validEcho ? (String(currentDistanceCm, 1) + " cm") : "--";
  String statusStr = isAlert ? "ALERT" : "Clear";
  String fixStr = gpsHasFix ? "3D Fix" : "No Fix";
  bool uartActive = (millis() - lastGpsByteMs < 3000 && lastGpsByteMs > 0);

  String json = "{";
  json += "\"distance\":\"" + distStr + "\",";
  json += "\"status\":\"" + statusStr + "\",";
  json += "\"gpsFix\":\"" + fixStr + "\",";
  json += "\"gpsSats\":" + String(gpsSatellites) + ",";
  json += "\"gpsLat\":\"" + gpsLat + "\",";
  json += "\"gpsLon\":\"" + gpsLon + "\",";
  json += "\"uartActive\":" + String(uartActive ? "true" : "false") + ",";
  json += "\"logs\":[";
  for (int i = 0; i < logCount; i++) {
    json += "\"" + eventLogs[i] + "\"";
    if (i < logCount - 1) json += ",";
  }
  json += "]}";

  server.send(200, "application/json", json);
}

// ==================== SETUP & MAIN LOOP ====================
void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(VIB_PIN, OUTPUT);
  pinMode(LED_R_PIN, OUTPUT);
  pinMode(LED_G_PIN, OUTPUT);
  pinMode(LED_B_PIN, OUTPUT);

  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(VIB_PIN, LOW);

  // Brief Blue LED indication during boot
  setRGB(false, false, true);

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(localIP, gateway, subnet);
  WiFi.softAP(AP_SSID);

  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();

  delay(800);
  setRGB(false, true, false);  // Settle on Green (Path Clear)
  addLog("Boot complete — Path Clear");
}

void loop() {
  server.handleClient();
  readGPS();

  static unsigned long lastPingMs = 0;
  if (millis() - lastPingMs >= 150) {
    lastPingMs = millis();

    float d = measureDistanceCm();
    if (d > 0.0f) {
      validEcho = true;
      currentDistanceCm = d;
    } else {
      validEcho = false;
      currentDistanceCm = -1.0f;
    }

    isAlert = (validEcho && currentDistanceCm < ALERT_THRESHOLD_CM);

    if (isAlert) {
      setRGB(true, false, false);      // Red LED
      digitalWrite(BUZZER_PIN, HIGH);  // Active Buzzer ON
      digitalWrite(VIB_PIN, HIGH);     // Vibration Motor ON
    } else {
      setRGB(false, true, false);      // Green LED
      digitalWrite(BUZZER_PIN, LOW);   // Active Buzzer OFF
      digitalWrite(VIB_PIN, LOW);      // Vibration Motor OFF
    }

    if (isAlert != lastAlertState) {
      if (isAlert) {
        addLog("ALERT: Obstacle at " + String(currentDistanceCm, 1) + " cm");
      } else {
        addLog(validEcho ? ("Clear: " + String(currentDistanceCm, 1) + " cm") : "Clear: No valid echo (--)");
      }
      lastAlertState = isAlert;
    }
  }
}
