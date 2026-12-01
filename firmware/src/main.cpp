#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include "pins.h"

namespace {
// Standard PCF8574 backpack wiring: P0=RS, P1=RW (kept low), P2=E,
// P3=backlight (active high), P4..P7=D4..D7. Only use a compatible LCD.
constexpr uint8_t lcdCandidates[] = {0x27, 0x3F};
uint8_t lcdAddress = 0;
bool radioReady = false;
bool buzzerOn = false;
uint32_t buzzerOffAt = 0;
bool lastDio0 = false;
struct Button { bool raw; bool stable; uint32_t changedAt; };
Button buttons[sizeof(Pins::BUTTONS) / sizeof(Pins::BUTTONS[0])];
constexpr size_t buttonCount = sizeof(buttons) / sizeof(buttons[0]);

bool lcdPort(uint8_t value) {
  Wire.beginTransmission(lcdAddress);
  Wire.write(value);
  if (Wire.endTransmission() == 0) return true;
  Serial.println("LCD bus error; disabling LCD output");
  lcdAddress = 0;
  return false;
}

void lcdNibble(uint8_t nibble, bool rs = false) {
  if (!lcdAddress) return;
  const uint8_t out = (nibble & 0x0F) << 4 | 0x08 | (rs ? 0x01 : 0);
  if (!lcdPort(out) || !lcdPort(out | 0x04) || !lcdPort(out)) return;
  delayMicroseconds(50);
}

void lcdByte(uint8_t value, bool rs = false) {
  lcdNibble(value >> 4, rs);
  lcdNibble(value, rs);
}

void lcdLine(uint8_t row, const char *text) {
  constexpr uint8_t offsets[] = {0x00, 0x40, 0x14, 0x54};
  if (!lcdAddress || row >= 4) return;
  lcdByte(0x80 | offsets[row]);
  for (uint8_t i = 0; i < 20 && lcdAddress; ++i) {
    lcdByte(*text ? *text++ : ' ', true);
  }
}

void startLcd() {
  if (!Wire.begin(Pins::LCD_SDA, Pins::LCD_SCL, 100000)) {
    Serial.println("I2C: could not start");
    return;
  }
  Wire.setTimeOut(25);
  delay(50);
  uint8_t matches = 0;
  for (uint8_t address : lcdCandidates) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      ++matches;
      lcdAddress = address;
      Serial.printf("I2C: ACK at 0x%02X\n", unsigned(address));
    }
  }
  if (matches != 1) {
    lcdAddress = 0;
    Serial.println(matches ? "LCD: ambiguous address, not initialized" : "LCD: optional backpack not detected");
    return;
  }
  lcdNibble(3); delay(5);
  lcdNibble(3); delayMicroseconds(150);
  lcdNibble(3); delayMicroseconds(150);
  lcdNibble(2);
  lcdByte(0x28); // 4-bit bus, two controller lines (20x4 uses both)
  lcdByte(0x08); // Display off during initialization
  lcdByte(0x01); delay(2);
  lcdByte(0x06); // Increment cursor, no shift
  lcdByte(0x0C); // Display on, cursor off
  lcdLine(0, "LoRa Box bring-up");
  lcdLine(1, radioReady ? "Ra-02: standby" : "Ra-02: check wiring");
  lcdLine(2, "Press SW1-SW4");
  lcdLine(3, "No RF transmission");
}

uint8_t radioTransfer(uint8_t address, uint8_t value, bool write) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(Pins::LORA_NSS, LOW);
  SPI.transfer((address & 0x7F) | (write ? 0x80 : 0));
  const uint8_t received = SPI.transfer(value);
  digitalWrite(Pins::LORA_NSS, HIGH);
  SPI.endTransaction();
  return received;
}

bool startRadio() {
  constexpr uint8_t regOpMode = 0x01, regVersion = 0x42;
  constexpr uint8_t loraLfSleep = 0x88, loraLfStandby = 0x89;
  SPI.begin(Pins::LORA_SCK, Pins::LORA_MISO, Pins::LORA_MOSI, Pins::LORA_NSS);
  digitalWrite(Pins::LORA_RST, LOW);
  delay(2);
  // SX1278 reset is released (high impedance) after the low pulse.
  pinMode(Pins::LORA_RST, INPUT);
  delay(10);
  const uint8_t version = radioTransfer(regVersion, 0, false);
  Serial.printf("Ra-02: RegVersion=0x%02X\n", unsigned(version));
  if (version != 0x12) return false;
  radioTransfer(regOpMode, 0x00, true); // FSK sleep before changing modem
  delay(2);
  radioTransfer(regOpMode, loraLfSleep, true);
  // FRF = 433000000 * 2^19 / 32000000 = 0x6C4000.
  radioTransfer(0x06, 0x6C, true);
  radioTransfer(0x07, 0x40, true);
  radioTransfer(0x08, 0x00, true);
  radioTransfer(0x12, 0xFF, true); // Clear pending LoRa IRQ flags
  radioTransfer(regOpMode, loraLfStandby, true);
  delay(2);
  return (radioTransfer(regOpMode, 0, false) & 0x8F) == loraLfStandby &&
         radioTransfer(0x06, 0, false) == 0x6C &&
         radioTransfer(0x07, 0, false) == 0x40 &&
         radioTransfer(0x08, 0, false) == 0x00;
}

void beep() {
  digitalWrite(Pins::BUZZER_EN, HIGH);
  buzzerOn = true;
  buzzerOffAt = millis() + 75;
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
  for (size_t i = 0; i < buttonCount; ++i) {
    pinMode(Pins::BUTTONS[i], INPUT_PULLUP);
    buttons[i] = {false, false, millis()};
  }

  Serial.begin(115200);
  Serial.println("LoRa Box: carrier bring-up");
  radioReady = startRadio();
  Serial.println(radioReady ? "Ra-02: 433 MHz LoRa standby, TX disabled" :
                              "Ra-02: probe/config failed; check module, power and SPI");
  lastDio0 = digitalRead(Pins::LORA_DIO0);
  Serial.printf("Ra-02: DIO0=%u (idle sample)\n", unsigned(lastDio0));
  startLcd();
  beep();
}

void loop() {
  const uint32_t now = millis();
  if (buzzerOn && static_cast<int32_t>(now - buzzerOffAt) >= 0) {
    digitalWrite(Pins::BUZZER_EN, LOW);
    buzzerOn = false;
  }
  for (size_t i = 0; i < buttonCount; ++i) {
    Button &button = buttons[i];
    const bool pressed = digitalRead(Pins::BUTTONS[i]) == LOW;
    if (pressed != button.raw) {
      button.raw = pressed;
      button.changedAt = now;
    }
    if (pressed == button.stable || now - button.changedAt < 25) continue;
    button.stable = pressed;
    Serial.printf("SW%u GPIO%u %s\n", unsigned(i + 1), unsigned(Pins::BUTTONS[i]),
                  pressed ? "pressed" : "released");
    if (pressed) {
      char text[21];
      snprintf(text, sizeof(text), "SW%u (GPIO%u)", unsigned(i + 1), unsigned(Pins::BUTTONS[i]));
      lcdLine(2, text);
      beep();
    }
  }
  if (radioReady) {
    const bool dio0 = digitalRead(Pins::LORA_DIO0);
    if (dio0 != lastDio0) {
      lastDio0 = dio0;
      Serial.printf("Ra-02: DIO0=%u\n", unsigned(dio0));
    }
  }
  delay(2);
}
