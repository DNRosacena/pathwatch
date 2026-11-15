/*
 * PathWatch — test 1 of 6: I2C bus scan
 *
 * Run this FIRST. It answers one question: is the MPU-6050 electrically
 * present? Every later test assumes it is, and debugging a detection
 * algorithm when the real fault is a loose SDA wire wastes an evening.
 *
 * Wiring (ESP32-WROOM-32):
 *   MPU-6050 VCC -> 3V3      (not 5V)
 *   MPU-6050 GND -> GND
 *   MPU-6050 SCL -> GPIO 22
 *   MPU-6050 SDA -> GPIO 21
 *   MPU-6050 AD0 -> GND      (sets address 0x68; to 3V3 gives 0x69)
 *
 * Expected output: "0x68  <- MPU-6050". Anything else is a wiring fault.
 */

#include <Wire.h>

static const int PIN_SDA = 21;
static const int PIN_SCL = 22;

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  Serial.println();
  Serial.println(F("PathWatch I2C scan — SDA=21 SCL=22"));
}

void loop() {
  int found = 0;

  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  0x%02X", addr);
      if (addr == 0x68 || addr == 0x69) Serial.print(F("  <- MPU-6050"));
      if (addr == 0x3C || addr == 0x3D) Serial.print(F("  <- OLED"));
      Serial.println();
      found++;
    }
  }

  if (found == 0) {
    Serial.println(F("  nothing found."));
    Serial.println(F("  Check: 3V3 not 5V · SDA/SCL not swapped · common ground"));
    Serial.println(F("  · AD0 tied to GND · board actually powered"));
  } else {
    Serial.printf("  %d device(s)\n", found);
  }

  Serial.println();
  delay(3000);
}
