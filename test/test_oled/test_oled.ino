/*
 * PathWatch — test 3 of 6: SSD1306 OLED
 *
 * Libraries: "Adafruit SSD1306" and "Adafruit GFX Library" — Library Manager.
 *
 * Wiring — the OLED SHARES the I2C bus with the MPU-6050:
 *   OLED VCC -> 3V3
 *   OLED GND -> GND
 *   OLED SCL -> GPIO 22
 *   OLED SDA -> GPIO 21
 *
 * Do NOT add a second pair of pull-up resistors. Most MPU-6050 and OLED
 * breakouts already carry them; doubling them weakens the rise time and can
 * break BOTH devices in ways that look like random I2C failures.
 *
 * This sketch does four things worth doing before you trust the display:
 *   1. finds the panel and reports its address
 *   2. visual checks — dead pixels, both text sizes, the real status layout
 *   3. MEASURES how long a full framebuffer push takes, which is the number
 *      main/display.h's 2 Hz redraw cap is based on
 *   4. proves the OLED and the MPU-6050 can share the bus without errors
 *
 * Step 3 matters: main/display.h claims ~23 ms per push at 400 kHz and
 * budgets ~1% of lost accelerometer samples around it. Measure it on YOUR
 * panel rather than trusting that figure.
 *
 * Serial commands: p = patterns · b = benchmark · c = coexistence · s = status
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

static const int PIN_SDA = 21;
static const int PIN_SCL = 22;
static const uint8_t MPU_ADDR = 0x68;

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
uint8_t oledAddress = 0;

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
  oled.clearDisplay();
  oled.fillRect(0, 0, 128, 64, SSD1306_WHITE);
  oled.display();
  delay(2000);

  Serial.println(F("  1px border — confirms no rows/columns are cut off"));
  oled.clearDisplay();
  oled.drawRect(0, 0, 128, 64, SSD1306_WHITE);
  oled.display();
  delay(1500);

  Serial.println(F("  text sizes 1 and 2 — size 1 is 21x8 chars, size 2 is 10x4"));
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.println(F("size1 ABCDEFGHIJKLMNOPQ"));
  oled.println(F("0123456789012345678901"));
  oled.setTextSize(2);
  oled.setCursor(0, 24);
  oled.println(F("size2 ABC"));
  oled.setTextSize(1);
  oled.setCursor(0, 56);
  oled.print(F("bottom row visible?"));
  oled.display();
  delay(2500);
}

/// Draws exactly what main/display.h renders, so the layout can be judged
/// before flashing the real firmware.
static void statusPreview() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);

  oled.setCursor(0, 0);
  oled.print(F("PW-A1B2C3D4E5"));
  oled.setCursor(104, 0);
  oled.print(F("BLE"));
  oled.drawLine(0, 9, 127, 9, SSD1306_WHITE);

  oled.setCursor(0, 13);
  oled.printf("FIX %dsat hdop%.1f", 9, 1.2);
  oled.setCursor(0, 24);
  oled.setTextSize(2);
  oled.printf("%3.0f", 42.0);
  oled.setTextSize(1);
  oled.setCursor(40, 31);
  oled.print(F("km/h"));

  oled.drawLine(0, 42, 127, 42, SSD1306_WHITE);
  oled.setCursor(0, 46);
  oled.print(F("Buffered 17"));
  oled.setCursor(0, 56);
  oled.print(F("severe 1.34g"));
  oled.setCursor(92, 56);
  oled.printf("%3d%%", 87);
  oled.display();
}

static void benchmark() {
  Serial.println(F("\n[benchmark] timing a full 1KB framebuffer push"));

  for (uint32_t clock : {100000UL, 400000UL}) {
    Wire.setClock(clock);
    delay(50);

    const int N = 20;
    uint32_t start = micros();
    for (int i = 0; i < N; i++) {
      oled.clearDisplay();
      oled.setCursor(0, 0);
      oled.printf("frame %d", i);
      oled.display();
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

  Wire.setClock(400000);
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
  for (int i = 0; i < 100; i++) {
    oled.clearDisplay();
    oled.setCursor(0, 20);
    oled.printf("bus test %d/100", i + 1);
    oled.display();
    mpuReadOk() ? imuOk++ : imuFail++;
  }

  Serial.printf("  IMU reads during display traffic: %d ok, %d FAILED\n",
                imuOk, imuFail);
  if (imuFail == 0) {
    Serial.println(F("  Clean. The two devices share the bus without interference."));
  } else {
    Serial.println(F("  FAILURES. Likely doubled pull-ups, long wires, or a weak 3V3."));
    Serial.println(F("  Try Wire.setClock(100000) and re-run."));
  }
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);

  Serial.println();
  Serial.println(F("PathWatch OLED test — SSD1306 128x64"));

  for (uint8_t addr : {0x3C, 0x3D}) {
    if (i2cPresent(addr)) { oledAddress = addr; break; }
  }
  if (oledAddress == 0) {
    Serial.println(F("No OLED found at 0x3C or 0x3D."));
    Serial.println(F("Check 3V3, SDA->21, SCL->22, and a common ground."));
    Serial.println(F("(The main firmware runs fine without one — this is optional.)"));
    while (true) delay(1000);
  }
  Serial.printf("Found OLED at 0x%02X\n", oledAddress);

  if (!oled.begin(SSD1306_SWITCHCAPVCC, oledAddress)) {
    Serial.println(F("Panel answered on I2C but SSD1306 init FAILED."));
    Serial.println(F("Some clones are SH1106 — those need a different library."));
    while (true) delay(1000);
  }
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
