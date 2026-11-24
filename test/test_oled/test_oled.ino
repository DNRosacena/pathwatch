/*
 * PathWatch — test 3 of 6: SSD1306 OLED (U8g2)
 *
 * Library: "U8g2" (olikraus) — Library Manager.
 * Driver:  U8G2_SSD1306_128X64_NONAME_F_HW_I2C — the one that renders this
 *          0.96" module cleanly. The Adafruit SSD1306 library gave speckle and
 *          would not refresh on it.
 *
 * Wiring — the OLED SHARES the I2C bus with the MPU-6050:
 *   OLED VCC -> 3V3
 *   OLED GND -> GND
 *   OLED SCL -> GPIO 22
 *   OLED SDA -> GPIO 21
 * Check the PIN ORDER printed on your module: 0.96" modules come both as
 * GND-VCC-SCL-SDA and VCC-GND-SCL-SDA, and reversed power can kill the panel.
 *
 * Do NOT add a second pair of pull-up resistors. Most MPU-6050 and OLED
 * breakouts already carry them; doubling them weakens the rise time and can
 * break BOTH devices in ways that look like random I2C failures.
 *
 * This sketch does four things worth doing before you trust the display:
 *   1. finds the panel and reports its address
 *   2. visual checks — dead pixels, both fonts, the real status layout
 *   3. MEASURES how long a full framebuffer push takes, which is the number
 *      main/display.h's 2 Hz redraw cap is based on
 *   4. proves the OLED and the MPU-6050 can share the bus without errors
 *
 * Serial commands: p = patterns · b = benchmark · c = coexistence · s = status
 */

#include <Wire.h>
#include <U8g2lib.h>

static const int PIN_SDA = 21;
static const int PIN_SCL = 22;
static const uint8_t MPU_ADDR = 0x68;

U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);
uint8_t oledAddress = 0;

#define FONT_SMALL u8g2_font_5x8_tf
#define FONT_LARGE u8g2_font_9x15_tf

// ---------------------------------------------------------------- helpers --
static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool mpuReadOk() {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B);                       // ACCEL_XOUT_H
  if (Wire.endTransmission(false) != 0) return false;
  return Wire.requestFrom((int)MPU_ADDR, 6) == 6;
}

// ----------------------------------------------------------------- checks --
static void patterns() {
  Serial.println(F("\n[patterns]"));

  Serial.println(F("  all pixels ON for 2s — look for dead pixels or dim bands"));
  oled.clearBuffer();
  oled.drawBox(0, 0, 128, 64);
  oled.sendBuffer();
  delay(2000);

  Serial.println(F("  1px border — confirms no rows/columns are cut off"));
  oled.clearBuffer();
  oled.drawFrame(0, 0, 128, 64);
  oled.sendBuffer();
  delay(1500);

  Serial.println(F("  fonts — 5x8 body text (25 cols), 9x15 large readouts"));
  oled.clearBuffer();
  oled.setFont(FONT_SMALL);
  oled.drawStr(0, 0, "5x8 ABCDEFGHIJKLMNOPQRSTU");
  oled.drawStr(0, 9, "0123456789012345678901234");
  oled.setFont(FONT_LARGE);
  oled.drawStr(0, 24, "9x15 ABC 123");
  oled.setFont(FONT_SMALL);
  oled.drawStr(0, 56, "bottom row visible?");
  oled.sendBuffer();
  delay(2500);
}

/// Draws exactly what main/display.h renders, so the layout can be judged
/// before flashing the real firmware.
static void statusPreview() {
  oled.clearBuffer();
  oled.setFont(FONT_SMALL);

  oled.drawStr(0, 0, "PW-A1B2C3D4E5F6");
  oled.drawStr(113, 0, "BLE");
  oled.drawHLine(0, 9, 128);

  oled.setCursor(0, 12);
  oled.printf("FIX %dsat hdop %.1f", 9, 1.2);
  oled.setFont(FONT_LARGE);
  oled.setCursor(0, 23);
  oled.printf("%3.0f", 42.0);
  oled.setFont(FONT_SMALL);
  oled.drawStr(31, 30, "km/h");

  oled.drawHLine(0, 42, 128);
  oled.drawStr(0, 46, "Buffered 17");
  oled.drawStr(0, 56, "severe 1.34g");
  oled.drawStr(108, 56, "--%");
  oled.sendBuffer();
}

static void benchmark() {
  Serial.println(F("\n[benchmark] timing a full 1KB framebuffer push"));

  for (uint32_t clock : {100000UL, 400000UL}) {
    // U8g2 applies its own bus clock at the start of every transfer, so this
    // — not Wire.setClock() — is what actually changes the speed.
    oled.setBusClock(clock);
    delay(50);

    const int N = 20;
    uint32_t start = micros();
    for (int i = 0; i < N; i++) {
      oled.clearBuffer();
      oled.setFont(FONT_SMALL);
      oled.setCursor(0, 0);
      oled.printf("frame %d", i);
      oled.sendBuffer();
    }
    uint32_t perFrame = (micros() - start) / N;

    // The number that actually matters: how many 200 Hz accelerometer samples
    // are missed while the bus is busy pushing pixels.
    float lostSamples = perFrame / 5000.0f;
    float lossAt2Hz = (perFrame / 1000.0f) * 2 / 1000.0f * 100.0f;

    Serial.printf("  %lu kHz: %.1f ms/frame  -> %.1f samples lost per redraw"
                  "  (%.2f%% of sampling time at 2 Hz redraw)\n",
                  clock / 1000, perFrame / 1000.0f, lostSamples, lossAt2Hz);
  }

  oled.setBusClock(400000);
  Serial.println(F("  main/display.h assumes ~23 ms at 400 kHz. Compare above."));
  Serial.println(F("  Much slower? Lower the redraw rate or shrink what is drawn."));
}

static void coexistence() {
  Serial.println(F("\n[coexistence] hammering the OLED while reading the MPU-6050"));

  if (!i2cPresent(MPU_ADDR)) {
    Serial.println(F("  MPU-6050 not on the bus — skipping (run test_i2c_scan)"));
    return;
  }

  int imuOk = 0, imuFail = 0;
  oled.setFont(FONT_SMALL);
  for (int i = 0; i < 100; i++) {
    oled.clearBuffer();
    oled.setCursor(0, 20);
    oled.printf("bus test %d/100", i + 1);
    oled.sendBuffer();
    mpuReadOk() ? imuOk++ : imuFail++;
  }

  Serial.printf("  IMU reads during display traffic: %d ok, %d FAILED\n",
                imuOk, imuFail);
  if (imuFail == 0) {
    Serial.println(F("  Clean. The two devices share the bus without interference."));
  } else {
    Serial.println(F("  FAILURES. Likely doubled pull-ups, long wires, or a weak 3V3."));
    Serial.println(F("  Try oled.setBusClock(100000) and re-run."));
  }
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);

  Serial.println();
  Serial.println(F("PathWatch OLED test — SSD1306 128x64 via U8g2"));

  for (uint8_t addr : {0x3C, 0x3D}) {
    if (i2cPresent(addr)) { oledAddress = addr; break; }
  }
  if (oledAddress == 0) {
    Serial.println(F("No OLED found at 0x3C or 0x3D."));
    Serial.println(F("Check 3V3, SDA->21, SCL->22, a common ground, and the"));
    Serial.println(F("module's VCC/GND pin ORDER (it varies between modules)."));
    Serial.println(F("(The main firmware runs fine without one — this is optional.)"));
    while (true) delay(1000);
  }
  Serial.printf("Found OLED at 0x%02X\n", oledAddress);

  // U8g2's begin() reports success even with no panel, which is why presence
  // was established on the bus above rather than trusted from here.
  oled.setI2CAddress(oledAddress << 1);
  oled.setBusClock(400000);
  oled.begin();
  oled.setFontPosTop();
  Serial.printf("MPU-6050 on the bus: %s\n", i2cPresent(MPU_ADDR) ? "yes" : "no");

  patterns();
  benchmark();
  coexistence();

  Serial.println(F("\nShowing the live status layout."));
  Serial.println(F("Commands: p = patterns · b = benchmark · c = coexistence · s = status\n"));
  statusPreview();
}

void loop() {
  if (Serial.available()) {
    switch (Serial.read()) {
      case 'p': patterns();      statusPreview(); break;
      case 'b': benchmark();     statusPreview(); break;
      case 'c': coexistence();   statusPreview(); break;
      case 's': statusPreview(); break;
    }
  }
  delay(50);
}
