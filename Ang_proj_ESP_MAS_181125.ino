/********************************************************************
 *  SMART GRID MONITORING SYSTEM — MASTER (ESP8266)
 *  ------------------------------------------------
 *  - Communicates with STM32 via UART
 *  - Communicates with ESP32/ESP8266 slave via ESP-NOW
 *  - Uploads data to ThingSpeak
 *  - Sends WhatsApp/SMS alerts (CallMeBot API)
 *  ------------------------------------------------
 *  Author: Angel Lalu, Shreyas S and ChatGPT
 *  Last Updated: Nov 2025
 ********************************************************************/

#include <ESP8266WiFi.h>
#include <espnow.h>
#include <SoftwareSerial.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

// ----------------------
// STM32 UART Communication
// ----------------------
SoftwareSerial STM32_UART(4, 5);  // RX=D2, TX=D1

// ----------------------
// ESP-NOW (Slave Link)
// ----------------------
uint8_t slaveMAC[] = {0x2C, 0xBC, 0xBB, 0x0A, 0xD1, 0xA0};

typedef struct struct_message {
  float I1;
  float I2;
  float I3;
  char status[10];
} struct_message;

struct_message incomingData;
volatile bool newData = false;  // set by the ESP-NOW callback, handled in loop()

// ----------------------
// LED Indicator
// ----------------------
#define LED_PIN LED_BUILTIN
bool slaveConnected = false;
bool stmConnected   = false;
unsigned long lastBlink = 0;
bool ledState = false;

// ----------------------
// Line State Tracking (1=ON, 0=OFF)
// ----------------------
bool lineState[3] = { true, true, true };

// ----------------------
// Wi-Fi / Cloud Config
// ----------------------
// Real values belong only on your own computer. Never commit them.
const char* ssid = "YOUR_WIFI_NAME";
const char* pass = "YOUR_WIFI_PASSWORD";

// ThingSpeak
const char* tsServer   = "api.thingspeak.com";
String tsWriteKey = "YOUR_THINGSPEAK_WRITE_KEY";

// =====================================================
// SMS / WhatsApp ALERT SETTINGS (CallMeBot API)
// =====================================================
unsigned long lastSMS = 0;
bool smsSent = false;
const unsigned long SMS_INTERVAL_MS = 20000;

String phone = "YOUR_PHONE_WITH_COUNTRY_CODE";
String apikey = "YOUR_CALLMEBOT_KEY";

// Percent-encodes everything except letters, digits and - _ . ~
String urlEncode(const String& s) {
  const char* hex = "0123456789ABCDEF";
  String out;
  for (unsigned int i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

// ----------------------
// Send WhatsApp/SMS Alert
// ----------------------
void sendSMSAlert(String msg) {
  if (smsSent && millis() - lastSMS < SMS_INTERVAL_MS) return;

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("⚠️ Wi-Fi not connected — cannot send SMS.");
    return;
  }

  smsSent = true;
  lastSMS = millis();

  // The certificate is not checked: the ESP8266 has no room for a CA store. Use a throwaway key.
  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  msg = urlEncode(msg);

  String url =
    "https://api.callmebot.com/whatsapp.php?phone=" + phone +
    "&text=" + msg + "&apikey=" + apikey;

  http.setTimeout(4000);
  if (!http.begin(client, url)) {
    Serial.println("❌ HTTP begin failed (SMS)");
    return;
  }
  int httpCode = http.GET();

  if (httpCode == 200) {
    Serial.println("✅ SMS alert sent successfully!");
    digitalWrite(LED_PIN, LOW); delay(100);
    digitalWrite(LED_PIN, HIGH);
  } else {
    Serial.printf("❌ SMS failed! HTTP code: %d\n", httpCode);
  }

  http.end();
}

// ----------------------
// Function Declarations
// ----------------------
void onDataRecv(uint8_t *mac, uint8_t *incoming, uint8_t len);
void onDataSent(uint8_t *mac_addr, uint8_t sendStatus);
void sendCommandToSlave(String cmd);
void sendToSTM32(struct_message data);
void updateLEDStatus();
void setLEDConnected(bool connected);
void flashLEDQuickly();
void handleHandshake(String msg);
void blinkFast();
void blinkSlow();
void sendToThingSpeak();
void handleSlaveData();
void trackCommand(const String& cmd);
String statusToCSV();

// =====================================================
// SETUP
// =====================================================
void setup() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);

  Serial.begin(115200);
  STM32_UART.begin(9600);
  Serial.println("\n🔌 ESP8266 MASTER Booting...");

  // Wi-Fi
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, pass);
  Serial.print("Connecting to "); Serial.print(ssid);
  while (WiFi.status() != WL_CONNECTED) { delay(200); Serial.print("."); }
  Serial.println("\n✅ Wi-Fi connected!");
  Serial.print("IP: "); Serial.println(WiFi.localIP());

  // ESP-NOW
  if (esp_now_init() != 0) {
    Serial.println("❌ ESP-NOW init failed!");
    return;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(onDataRecv);
  esp_now_register_send_cb(onDataSent);
  esp_now_add_peer(slaveMAC, ESP_NOW_ROLE_COMBO, WiFi.channel(), NULL, 0);

  Serial.println("🚀 Ready — waiting for STM32 handshake...");
}

// =====================================================
// LOOP
// =====================================================
void loop() {
  // begin() restarts the connection attempt, so give each one 15 s to finish
  static unsigned long lastWiFiTry = 0;
  if (WiFi.status() != WL_CONNECTED && millis() - lastWiFiTry > 15000) {
    lastWiFiTry = millis();
    WiFi.begin(ssid, pass);
    Serial.println("↻ Wi-Fi reconnecting...");
  }

  if (newData) {
    newData = false;
    handleSlaveData();
  }

  updateLEDStatus();

  if (STM32_UART.available()) {
    String msg = STM32_UART.readStringUntil('\n');
    msg.trim();
    if (msg.length() > 0) handleHandshake(msg);
  }

  // Manual ThingSpeak interval
  static unsigned long lastTS = 0;
  if (millis() - lastTS > 15000) {
    lastTS = millis();
    sendToThingSpeak();
  }
}

// =====================================================
// STM32 Handshake & Commands
// =====================================================
void handleHandshake(String msg) {
  Serial.print("STM32 → "); Serial.println(msg);

  if (msg.equalsIgnoreCase("HELLO_ESP")) {
    flashLEDQuickly();
    STM32_UART.println("HELLO_STM");
    stmConnected = true;
    Serial.println("🤝 Handshake complete with STM32.");
  } else {
    sendCommandToSlave(msg);
  }

  if (msg.startsWith("FAULT_")) {
    int line = msg.substring(6, 7).toInt();
    sendSMSAlert("[Grid] ⚡ Fault: Line " + String(line) + " tripped!");
  }
}

// =====================================================
// ESP-NOW Receive
// =====================================================
void onDataRecv(uint8_t *, uint8_t *incoming, uint8_t len) {
  // Runs in the Wi-Fi task: copy and return. Sending HTTP from here would reset the board.
  if (len != sizeof(incomingData)) return;
  memcpy(&incomingData, incoming, sizeof(incomingData));
  incomingData.status[sizeof(incomingData.status) - 1] = '\0';
  newData = true;
}

void handleSlaveData() {
  sendToSTM32(incomingData);
  setLEDConnected(true);

  if (String(incomingData.status).indexOf("FAULT") >= 0)
    sendSMSAlert("[Grid] ⚡ Slave Fault: " + String(incomingData.status));
}

void onDataSent(uint8_t *, uint8_t sendStatus) {
  setLEDConnected(sendStatus == 0);
}

// =====================================================
// Forward Data to STM32
// =====================================================
void sendToSTM32(struct_message data) {
  char buf[80];
  snprintf(buf, sizeof(buf), "%.2f,%.2f,%.2f,%s\n",
           data.I1, data.I2, data.I3, data.status);
  STM32_UART.print(buf);
  Serial.print("Forwarded → STM32: "); Serial.println(buf);
}

// =====================================================
// Send Command to Slave
// =====================================================
// Commands from the STM32 are LOAD_n_ON, LOAD_n_OFF, FAULT_n_OFF and RESET.
void trackCommand(const String& cmd) {
  if (cmd == "RESET") {
    lineState[0] = lineState[1] = lineState[2] = true;
    return;
  }
  int at = cmd.startsWith("LOAD_") ? 5 : cmd.startsWith("FAULT_") ? 6 : -1;
  if (at < 0) return;
  int line = cmd.substring(at, at + 1).toInt();
  if (line >= 1 && line <= 3) lineState[line - 1] = cmd.endsWith("_ON");
}

void sendCommandToSlave(String cmd) {
  trackCommand(cmd);

  uint8_t buf[50];
  cmd.toCharArray((char*)buf, sizeof(buf));
  esp_now_send(slaveMAC, buf, cmd.length());
  Serial.print("📤 Sent → Slave: "); Serial.println(cmd);
}

// =====================================================
// LED Logic
// =====================================================
void updateLEDStatus() {
  if (!stmConnected) blinkSlow();
  else if (!slaveConnected) blinkFast();
  else digitalWrite(LED_PIN, LOW);
}

void setLEDConnected(bool c) { slaveConnected = c; }

void flashLEDQuickly() {
  for (int i=0;i<5;i++){
    digitalWrite(LED_PIN,LOW); delay(100);
    digitalWrite(LED_PIN,HIGH); delay(100);
  }
}

void blinkFast() {
  if (millis() - lastBlink > 200) {
    lastBlink = millis(); ledState=!ledState;
    digitalWrite(LED_PIN, ledState?LOW:HIGH);
  }
}

void blinkSlow() {
  if (millis() - lastBlink > 700) {
    lastBlink = millis(); ledState=!ledState;
    digitalWrite(LED_PIN, ledState?LOW:HIGH);
  }
}

// =====================================================
// ThingSpeak Upload (every 15s)
// =====================================================
void sendToThingSpeak() {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClient client;
  HTTPClient http;

  String url = String("http://") + tsServer +
               "/update?api_key=" + tsWriteKey +
               "&field1=" + String(incomingData.I1, 2) +
               "&field2=" + String(incomingData.I2, 2) +
               "&field3=" + String(incomingData.I3, 2) +
               "&field4=" + statusToCSV();

  http.setTimeout(4000);
  if (!http.begin(client, url)) {
    Serial.println("❌ ThingSpeak http.begin failed");
    return;
  }
  int code = http.GET();

  Serial.print("📡 ThingSpeak update → HTTP ");
  Serial.println(code);

  http.end();
}

// =====================================================
// Helpers
// =====================================================
String statusToCSV() {
  return String(lineState[0] ? "1" : "0") + "," +
         String(lineState[1] ? "1" : "0") + "," +
         String(lineState[2] ? "1" : "0");
}
