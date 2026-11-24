/*
 * PathWatch — OLED identification
 *
 * RESOLVED for the 0.96" module in this project: the panel that showed
 * speckle under the Adafruit library is an SSD1306 128x64, and it renders
 * cleanly with U8G2_SSD1306_128X64_NONAME_F_HW_I2C — now used by main/ and
 * test_oled. Keep this sketch for the next module you buy: sellers routinely
 * ship SH1106s and 128x32 panels under the same "SSD1306" listing.
 *
 * Run this when test_oled shows speckled "dead" pixels, fails to refresh, or
 * only renders a readable band at the top. Those are not symptoms of a broken
 * panel — they are what a CONTROLLER or GEOMETRY mismatch looks like.
 *
 * Library: "U8g2" (olikraus) — Library Manager.
 * U8g2 is used here, and only here, because it supports both the SSD1306 and
 * the SH1106 behind one interface, so all four likely combinations can be
 * tried without reflashing.
 *
 * Why this happens: 1.3" modules are routinely sold as "SSD1306 128x64" but
 * actually carry an SH1106, which has 132 columns of internal RAM against the
 * SSD1306's 128 and needs a 2-pixel offset. Driving one with the other's
 * library produces speckle plus a partly-legible strip. A 0.91" panel is
 * usually 128x32, where a 128x64 driver writes twice the pages the panel has
 * and the surplus wraps as garbage.
 *
 * HOW TO USE
 *   Flash, open Serial at 115200, and watch the PANEL, not the console.
 *   Each configuration is shown for 6 seconds with a big number and its name.
 *   Exactly one will look correct: crisp text, a clean border touching all
 *   four edges, no speckle. Note that number.
 *
 * Physical size is a strong clue before you even start:
 *   0.96"  -> almost always SSD1306 128x64
 *   0.91"  -> almost always SSD1306 128x32
 *   1.30"  -> very often SH1106 128x64
 */

#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>

static const int PIN_SDA = 21;
static const int PIN_SCL = 22;

struct Candidate {
  const char *name;
  const char *hint;
  U8G2 *driver;
};

// Full-buffer ("_F_") variants so a whole frame is pushed at once, matching
// how the real firmware draws.
U8G2_SSD1306_128X64_NONAME_F_HW_I2C   ssd1306_64(U8G2_R0, U8X8_PIN_NONE);
U8G2_SSD1306_128X32_UNIVISION_F_HW_I2C ssd1306_32(U8G2_R0, U8X8_PIN_NONE);
U8G2_SH1106_128X64_NONAME_F_HW_I2C    sh1106_64(U8G2_R0, U8X8_PIN_NONE);
U8G2_SSD1309_128X64_NONAME0_F_HW_I2C  ssd1309_64(U8G2_R0, U8X8_PIN_NONE);

Candidate candidates[] = {
  {"SSD1306 128x64", "0.96 inch, the common case", &ssd1306_64},
  {"SSD1306 128x32", "0.91 inch, half height",     &ssd1306_32},
  {"SH1106  128x64", "1.3 inch, sold as SSD1306",  &sh1106_64},
  {"SSD1309 128x64", "2.4 inch, rarer",            &ssd1309_64},
};
static const int COUNT = sizeof(candidates) / sizeof(candidates[0]);

static void draw(Candidate &c, int index, int height) {
  U8G2 *u = c.driver;
  u->clearBuffer();

  // A border touching all four edges is the geometry test: if the panel is
  // shorter than the driver thinks, the bottom edge will be missing or wrapped.
  u->drawFrame(0, 0, 128, height);

  u->setFont(u8g2_font_logisoso16_tr);
  u->setCursor(6, height > 40 ? 26 : 20);
  u->print(index + 1);

  u->setFont(u8g2_font_6x10_tf);
  u->setCursor(28, height > 40 ? 20 : 14);
  u->print(c.name);
  u->setCursor(28, height > 40 ? 32 : 26);
  u->print(c.hint);

  if (height > 40) {
    // Bottom-edge marker: only visible if the panel really is 64 rows tall.
    u->setCursor(4, 60);
    u->print("bottom row visible?");
  }
  u->sendBuffer();
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Wire.begin(PIN_SDA, PIN_SCL);

  Serial.println();
  Serial.println(F("PathWatch OLED identification"));
  Serial.println(F("WATCH THE PANEL. Each option shows for 6 seconds."));
  Serial.println(F("Correct = crisp text, clean border on all four edges, no speckle."));
  Serial.println();

  for (uint8_t addr : {0x3C, 0x3D}) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) Serial.printf("Panel answers at 0x%02X\n", addr);
  }
  Serial.println();
}

void loop() {
  for (int i = 0; i < COUNT; i++) {
    Candidate &c = candidates[i];
    int height = strstr(c.name, "128x32") ? 32 : 64;

    Serial.printf("[%d] %s — %s\n", i + 1, c.name, c.hint);
    c.driver->begin();
    c.driver->setBusClock(400000);
    draw(c, i, height);
    delay(6000);
  }

  Serial.println(F("\n--- cycle complete, repeating ---"));
  Serial.println(F("Note which number looked right, then tell Claude.\n"));
}
