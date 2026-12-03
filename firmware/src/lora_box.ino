#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <WiFi.h>
#include <WebServer.h>
#include <LoRa.h>
#include <LiquidCrystal_I2C.h>
#include "pins.h"
#include "index_html.h"

#define NUM_ROOMS 6
#define LCD_COLS 20
#define LCD_ROWS 4
#define LCD_ADDR 0x27

#define AP_PASS "lecturer123"
#define SETUP_PIN "2580"

#define DEFAULT_ROLE 0

#define LORA_FREQ 433E6
#define LORA_SF 7
#define LORA_BW 125E3
#define LORA_CR 5
#define LORA_POWER 17

#define ROLE_LECTURER 0
#define ROLE_ROOM_BASE 1

enum Role { LECTURER = ROLE_LECTURER };
Role currentRole = (Role)DEFAULT_ROOM;
int currentRoomNumber = 0;

WebServer server(80);

LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS);

struct RoomState {
  uint8_t reactions[4] = {0};
  char reply[61] = "";
  uint32_t lastHeard = 0;
  int8_t rssi = 0;
  float snr = 0;
};
RoomState rooms[NUM_ROOMS + 1];

uint32_t lastTx = 0;
uint32_t lastScan = 0;
bool apMode = false;
String apSsid = "YABATECH_LoRa_TX";

void startAp() {
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apSsid.c_str(), AP_PASS);
  Serial.printf("AP: %s at %s\n", apSsid.c_str(), WiFi.softAPIP().toString().c_str());
  apMode = true;
}

void stopAp() {
  WiFi.mode(WIFI_OFF);
  apMode = false;
}

void setupLcd() {
  Wire.begin(Pins::LCD_SDA, Pins::LCD_SCL);
  lcd.init();
  lcd.backlight();
  lcd.clear();
}

void updateLcd() {
  lcd.clear();
  if (currentRole == LECTURER) {
    lcd.setCursor(0, 0);
    lcd.print("Lecturer Box");
    lcd.setCursor(0, 1);
    lcd.print(apSsid);
    lcd.setCursor(0, 2);
    lcd.print("IP: 192.168.4.1");
    lcd.setCursor(0, 3);
    lcd.print("Rooms: ");
    for (int i = 1; i <= NUM_ROOMS; i++) {
      if (rooms[i].lastHeard) lcd.print(String(i) + " ");
    }
  } else {
    lcd.setCursor(0, 0);
    lcd.print("Room " + String(currentRoomNumber));
    lcd.setCursor(0, 1);
    lcd.print(apSsid);
    lcd.setCursor(0, 2);
    lcd.print("Reactions: ");
    for (int i = 0; i < 4; i++) {
      lcd.print(String(rooms[currentRoomNumber].reactions[i]) + " ");
    }
    lcd.setCursor(0, 3);
    if (rooms[currentRoomNumber].reply[0]) {
      lcd.print(rooms[currentRoomNumber].reply);
    }
  }
}

void handleRoot() {
  server.send(200, "text/html", index_html);
}

void handleStatus() {
  String json = "{";
  json += "\"role\":" + String(currentRole) + ",";
  json += "\"room\":" + String(currentRoomNumber) + ",";
  json += "\"ssid\":\"" + apSsid + "\",";
  json += "\"rooms\":{";
  for (int i = 1; i <= NUM_ROOMS; i++) {
    if (i > 1) json += ",";
    json += "\"" + String(i) + "\":{";
    json += "\"reactions\":[";
    for (int r = 0; r < 4; r++) {
      if (r) json += ",";
      json += String(rooms[i].reactions[r]);
    }
    json += "],";
    json += "\"reply\":\"" + String(rooms[i].reply) + "\",";
    json += "\"rssi\":" + String(rooms[i].rssi) + ",";
    json += "\"snr\":" + String(rooms[i].snr) + ",";
    json += "\"lastHeard\":" + String(rooms[i].lastHeard);
    json += "}";
  }
  json += "}}";
  server.send(200, "application/json", json);
}

void handleSetup() {
  if (!server.hasArg("pin") || server.arg("pin") != SETUP_PIN) {
    server.send(403, "text/plain", "Invalid PIN");
    return;
  }
  if (server.hasArg("role")) {
    int role = server.arg("role").toInt();
    if (role == 0) {
      currentRole = LECTURER;
      currentRoomNumber = 0;
      apSsid = "YABATECH_LoRa_TX";
    } else if (role >= 1 && role <= NUM_ROOMS) {
      currentRole = (Role)ROLE_ROOM_BASE;
      currentRoomNumber = role;
      apSsid = "YABATECH_LoRa_R" + String(role);
    }
    EEPROM.put(0, currentRole);
    EEPROM.put(1, currentRoomNumber);
    EEPROM.commit();
    ESP.restart();
  }
  server.send(200, "text/plain", "OK");
}

void setupServer() {
  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/setup", HTTP_POST, handleSetup);
  server.begin();
}

void sendLora(const char *msg) {
  LoRa.beginPacket();
  LoRa.print(msg);
  LoRa.endPacket();
  lastTx = millis();
}

void onReceive(int packetSize) {
  if (packetSize == 0) return;
  String msg = "";
  while (LoRa.available()) msg += (char)LoRa.read();
  
  if (currentRole == LECTURER) {
    int roomNum = msg.substring(0, 1).toInt();
    if (roomNum >= 1 && roomNum <= NUM_ROOMS) {
      int idx = 1;
      if (msg.length() > 2) {
        int reaction = msg.substring(2, 3).toInt();
        if (reaction >= 0 && reaction < 4) {
          rooms[roomNum].reactions[reaction]++;
        }
        if (msg.length() > 4) {
          strncpy(rooms[roomNum].reply, msg.substring(4).c_str(), 60);
          rooms[roomNum].reply[60] = 0;
        }
      }
      rooms[roomNum].rssi = LoRa.packetRssi();
      rooms[roomNum].snr = LoRa.packetSnr();
      rooms[roomNum].lastHeard = millis();
      updateLcd();
    }
  } else {
    if (msg.startsWith("MSG:")) {
      String displayMsg = msg.substring(4);
      lcd.clear();
      lcd.setCursor(0, 0);
      lcd.print("Room " + String(currentRoomNumber));
      lcd.setCursor(0, 1);
      lcd.print(displayMsg.substring(0, LCD_COLS));
      if (displayMsg.length() > LCD_COLS) {
        lcd.setCursor(0, 2);
        lcd.print(displayMsg.substring(LCD_COLS, LCD_COLS * 2));
      }
      rooms[currentRoomNumber].lastHeard = millis();
      rooms[currentRoomNumber].rssi = LoRa.packetRssi();
      rooms[currentRoomNumber].snr = LoRa.packetSnr();
      digitalWrite(Pins::BUZZER_EN, HIGH);
      delay(200);
      digitalWrite(Pins::BUZZER_EN, LOW);
      delay(200);
      digitalWrite(Pins::BUZZER_EN, HIGH);
      delay(200);
      digitalWrite(Pins::BUZZER_EN, LOW);
      updateLcd();
    }
  }
}

void checkButtons() {
  if (currentRole != LECTURER) {
    static bool lastState[4] = {false, false, false, false};
    for (int i = 0; i < 4; i++) {
      bool pressed = digitalRead(Pins::BUTTONS[i]) == LOW;
      if (pressed && !lastState[i]) {
        lastState[i] = true;
        char buf[32];
        snprintf(buf, sizeof(buf), "%d:%d:", currentRoomNumber, i);
        sendLora(buf);
        digitalWrite(Pins::BUZZER_EN, HIGH);
        delay(50);
        digitalWrite(Pins::BUZZER_EN, LOW);
        rooms[currentRoomNumber].reactions[i]++;
        updateLcd();
      } else if (!pressed) {
        lastState[i] = false;
      }
    }
  }
}

void checkSerial() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    if (cmd == "scan") {
      Serial.println("Scanning I2C...");
      Wire.begin(Pins::LCD_SDA, Pins::LCD_SCL);
      for (byte addr = 1; addr < 127; addr++) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
          Serial.printf("Found 0x%02X\n", addr);
        }
      }
    } else if (cmd.startsWith("role ")) {
      int r = cmd.substring(5).toInt();
      if (r >= 0 && r <= NUM_ROOMS) {
        currentRole = (Role)(r == 0 ? ROLE_LECTURER : ROLE_ROOM_BASE);
        currentRoomNumber = r;
        apSsid = (r == 0) ? "YABATECH_LoRa_TX" : "YABATECH_LoRa_R" + String(r);
        EEPROM.put(0, currentRole);
        EEPROM.put(1, currentRoomNumber);
        EEPROM.commit();
        ESP.restart();
      }
    }
  }
}

void setup() {
  pinMode(Pins::BUZZER_EN, OUTPUT);
  digitalWrite(Pins::BUZZER_EN, LOW);
  pinMode(Pins::LORA_NSS, OUTPUT);
  digitalWrite(Pins::LORA_NSS, HIGH);
  pinMode(Pins::LORA_RST, OUTPUT);
  digitalWrite(Pins::LORA_RST, LOW);
  pinMode(Pins::LORA_DIO0, INPUT);
  for (int i = 0; i < 4; i++) {
    pinMode(Pins::BUTTONS[i], INPUT_PULLUP);
  }

  Serial.begin(115200);
  Serial.println("\nLoRa Box: YABATECH Communication System");
  
  EEPROM.begin(2);
  currentRole = (Role)EEPROM.read(0);
  currentRoomNumber = EEPROM.read(1);
  if (currentRole == LECTURER) currentRoomNumber = 0;
  if (currentRole >= ROLE_ROOM_BASE && currentRoomNumber == 0) currentRoomNumber = 1;
  apSsid = (currentRole == LECTURER) ? "YABATECH_LoRa_TX" : "YABATECH_LoRa_R" + String(currentRoomNumber);

  LoRa.setPins(Pins::LORA_NSS, Pins::LORA_RST, Pins::LORA_DIO0);
  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("LoRa init failed. Check wiring.");
  } else {
    LoRa.setSpreadingFactor(LORA_SF);
    LoRa.setSignalBandwidth(LORA_BW);
    LoRa.setCodingRate4(LORA_CR);
    LoRa.setTxPower(LORA_POWER);
    LoRa.onReceive(onReceive);
    LoRa.receive();
    Serial.println("LoRa ready: 433 MHz, SF7, 125 kHz, CR 4/5");
  }

  setupLcd();
  updateLcd();

  startAp();
  setupServer();

  Serial.printf("Role %d (%s), hotspot %s at 192.168.4.1\n", 
                currentRole, currentRole == LECTURER ? "lecturer" : "room", apSsid.c_str());
  
  digitalWrite(Pins::BUZZER_EN, HIGH);
  delay(100);
  digitalWrite(Pins::BUZZER_EN, LOW);
}

void loop() {
  server.handleClient();
  checkButtons();
  checkSerial();
  
  if (currentRole == LECTURER && millis() - lastTx > 30000) {
    sendLora("PING");
  }
  
  if (millis() - lastScan > 60000) {
    lastScan = millis();
    for (int i = 1; i <= NUM_ROOMS; i++) {
      if (rooms[i].lastHeard && millis() - rooms[i].lastHeard > 120000) {
        rooms[i].lastHeard = 0;
        if (currentRole == LECTURER) updateLcd();
      }
    }
  }
  
  delay(10);
}