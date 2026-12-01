#pragma once
#include <Arduino.h>

// U1: DOIT ESP32 DevKit V1. Pad numbers are carrier header positions,
// not the ESP32 chip's package pin numbers. NC means no carrier connection.
// Pad  DevKit   GPIO  Carrier net / destination
//  1   VIN        -   NC; power enters through the DevKit USB port
//  2   GND        -   GND; carrier common return
//  3   D13       13   NC
//  4   D12       12   NC; boot strap, leave alone
//  5   D14       14   LORA_RST -> Ra-02 RESET (J1.4)
//  6   D27       27   BUTTON_2 <- SW2 to GND
//  7   D26       26   BUTTON_1 <- SW1 to GND
//  8   D25       25   BUZZER_EN -> R3/Q1 -> BZ1 (active high)
//  9   D33       33   BUTTON_4 <- SW4 to GND
// 10   D32       32   BUTTON_3 <- SW3 to GND
// 11   D35       35   NC; input only
// 12   D34       34   NC; input only
// 13   VN        39   NC; input only
// 14   VP        36   NC; input only
// 15   EN         -   NC on carrier; DevKit handles reset
// 16   3V3        -   3V3 -> Ra-02, J3, buzzer driver supply and I2C pull-ups
// 17   GND        -   GND; carrier common return
// 18   D15       15   NC; boot strap, leave alone
// 19   D2         2   LORA_DIO0 <- Ra-02 DIO0 (J1.5); boot strap
// 20   D4         4   NC
// 21   RX2       16   NC
// 22   TX2       17   NC
// 23   D5         5   LORA_NSS -> Ra-02 NSS (J2.7); boot strap
// 24   D18       18   LORA_SCK -> Ra-02 SCK (J2.4)
// 25   D19       19   LORA_MISO <- Ra-02 MISO (J2.5)
// 26   D21       21   SDA <-> J3.3 (3.3 V I2C)
// 27   RX0        3   NC on carrier; onboard DevKit USB-UART RX
// 28   TX0        1   NC on carrier; onboard DevKit USB-UART TX
// 29   D22       22   SCL -> J3.4 (3.3 V I2C)
// 30   D23       23   LORA_MOSI -> Ra-02 MOSI (J2.6)
// J3.1 GND, J3.2 3V3. Ra-02 DIO1-DIO5 are intentionally NC.
namespace Pins {
constexpr uint8_t LORA_RST = 14, LORA_DIO0 = 2, LORA_NSS = 5;
constexpr uint8_t LORA_SCK = 18, LORA_MISO = 19, LORA_MOSI = 23;
constexpr uint8_t BUZZER_EN = 25;
constexpr uint8_t LCD_SDA = 21, LCD_SCL = 22;
constexpr uint8_t BUTTONS[] = {26, 27, 32, 33};
}
