// STM32 master: handshake with ESP-12E, receive CSV current data, 
// automatically isolate faults + allow manual override via Serial Monitor.

HardwareSerial Serial3(PC11, PC10);  // UART to ESP-12E
#define LED_PIN PB13

// UART settings
const unsigned long USB_BAUD  = 115200;
const unsigned long UART_BAUD = 9600;

// Handshake parameters
const int HANDSHAKE_ATTEMPTS = 5;
const unsigned long HANDSHAKE_TIMEOUT_MS = 2000;

// Fault detection threshold
// ADC counts. Keep it at or below the slave's limit1..limit3: the slave trips on its own, and a
// line this board does not count as faulty is never reclosed.
const float FAULT_THRESHOLD = 1860.0;
bool faultState[3] = {false, false, false};  // tracks faults

// Auto-reclose. A tripped line reads no current, which looks like a recovery, so closing at once
// would switch a real fault on and off every two seconds. Wait first, and give up after three tries.
const unsigned long RECLOSE_DELAY_MS = 10000;
const unsigned long STABLE_MS = 60000;   // fault-free time that clears the count
const int MAX_RECLOSES = 3;
unsigned long lastChange[3] = {0, 0, 0};
int recloses[3] = {0, 0, 0};

// --------------- INIT ----------------
void initializeHardware() {
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
}

// --------------- PARSE CSV ----------------
bool parseCSV(const String &line, float &i1, float &i2, float &i3, String &status) {
  int idx1 = line.indexOf(',');
  if (idx1 < 0) return false;
  int idx2 = line.indexOf(',', idx1 + 1);
  if (idx2 < 0) return false;
  int idx3 = line.indexOf(',', idx2 + 1);
  String s1 = line.substring(0, idx1);
  String s2 = line.substring(idx1 + 1, idx2);
  String s3;
  if (idx3 >= 0) {
    s3 = line.substring(idx2 + 1, idx3);
    status = line.substring(idx3 + 1);
  } else {
    s3 = line.substring(idx2 + 1);
    status = "";
  }
  s1.trim(); s2.trim(); s3.trim(); status.trim();
  i1 = s1.toFloat();
  i2 = s2.toFloat();
  i3 = s3.toFloat();
  return true;
}

// --------------- HANDSHAKE ----------------
bool handshakeWithESP() {
  for (int attempt = 0; attempt < HANDSHAKE_ATTEMPTS; ++attempt) {
    Serial.print("STM32: Sending HELLO_ESP (attempt ");
    Serial.print(attempt + 1);
    Serial.println(")");
    Serial3.println("HELLO_ESP");
    unsigned long t0 = millis();
    while (millis() - t0 < HANDSHAKE_TIMEOUT_MS) {
      if (Serial3.available()) {
        String r = Serial3.readStringUntil('\n');
        r.trim();
        if (r == "HELLO_STM") {
          Serial.println("Handshake OK ✅");
          digitalWrite(LED_PIN, HIGH);
          while (Serial3.available()) Serial3.read();
          return true;
        }
      }
    }
    digitalWrite(LED_PIN, LOW);
    delay(300);
  }
  Serial.println("Handshake FAILED ❌");
  return false;
}

// --------------- SEND COMMAND ----------------
void sendCommandToESP(const String &cmd) {
  Serial3.println(cmd);
  Serial.print("→ Sent to ESP: ");
  Serial.println(cmd);
}

// --------------- HANDLE DATA ----------------
void handleIncomingLine(const String &line) {
  float I1 = 0, I2 = 0, I3 = 0;
  String status;
  if (!parseCSV(line, I1, I2, I3, status)) {
    Serial.println("⚠️ Invalid CSV format");
    return;
  }

  Serial.print("I1="); Serial.print(I1, 2);
  Serial.print(" I2="); Serial.print(I2, 2);
  Serial.print(" I3="); Serial.print(I3, 2);
  Serial.print(" status="); Serial.println(status);

  float currents[3] = {I1, I2, I3};

  for (int i = 0; i < 3; i++) {
    if (currents[i] > FAULT_THRESHOLD && !faultState[i]) {
      faultState[i] = true;
      lastChange[i] = millis();
      sendCommandToESP("FAULT_" + String(i + 1) + "_OFF");
      Serial.printf("⚠️ Line %d fault! Relay OFF\n", i + 1);
    } 
    else if (currents[i] <= FAULT_THRESHOLD && faultState[i] &&
             recloses[i] < MAX_RECLOSES && millis() - lastChange[i] >= RECLOSE_DELAY_MS) {
      faultState[i] = false;
      lastChange[i] = millis();
      recloses[i]++;
      if (recloses[i] == MAX_RECLOSES) Serial.printf("Line %d: last automatic reclose\n", i + 1);
      sendCommandToESP("LOAD_" + String(i + 1) + "_ON");
      Serial.printf("✅ Line %d recovered! Relay ON\n", i + 1);
    }
  }

  for (int i = 0; i < 3; i++) {
    if (!faultState[i] && millis() - lastChange[i] >= STABLE_MS) recloses[i] = 0;
  }

  bool anyFault = faultState[0] || faultState[1] || faultState[2];
  digitalWrite(LED_PIN, anyFault ? (millis() / 200) % 2 : HIGH);
}

// --------------- MANUAL CONTROL ----------------
// Restoring a line by hand also clears its lockout.
void restoreLine(int line) {
  faultState[line - 1] = false;
  recloses[line - 1] = 0;
  lastChange[line - 1] = millis();
  sendCommandToESP("LOAD_" + String(line) + "_ON");
}

void handleUserInput() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    cmd.toUpperCase();

    if (cmd == "1") sendCommandToESP("FAULT_1_OFF");
    else if (cmd == "2") sendCommandToESP("FAULT_2_OFF");
    else if (cmd == "3") sendCommandToESP("FAULT_3_OFF");
    else if (cmd == "1R") restoreLine(1);
    else if (cmd == "2R") restoreLine(2);
    else if (cmd == "3R") restoreLine(3);
    else if (cmd == "4") {
      for (int i = 1; i <= 3; i++) sendCommandToESP("FAULT_" + String(i) + "_OFF");
    } 
    else if (cmd == "4R") {
      for (int i = 1; i <= 3; i++) restoreLine(i);
    } 
    else {
      Serial.println("Unknown command. Use 1,2,3,4 or add 'R' to restore (e.g. 2R).");
      return;
    }
    Serial.println("✅ Manual command sent.");
  }
}

// --------------- SETUP ----------------
void setup() {
  initializeHardware();
  Serial.begin(USB_BAUD);
  while (!Serial && millis() < 3000) {}  // do not wait for a PC forever

  Serial3.begin(UART_BAUD);
  delay(300);
  Serial.println("STM32: Booting and attempting handshake...");
  while (!handshakeWithESP()) {}  // the ESP needs a few seconds to join Wi-Fi, so keep trying
  Serial.println("STM32: Handshake successful — Listening for data...");
}

// --------------- LOOP ----------------
void loop() {
  // Handle automatic data from ESP
  if (Serial3.available()) {
    String line = Serial3.readStringUntil('\n');
    line.trim();
    if (line.length() > 0) handleIncomingLine(line);
  }

  // Manual input from user
  handleUserInput();
  delay(10);
}
