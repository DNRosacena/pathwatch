#pragma once
#include <Wire.h>
#include <U8g2lib.h>
#include "config.h"
#include "detection.h"

/*
 * Optional 128x64 status display, driven through U8g2.
 *
 * Controller: the fitted module (VCC-GND-SCK-SDA, 1.3"-class) is an SH1106,
 * not an SSD1306. Evidence from the 0.3.2 photos: with the SSD1306 driver
 * the two leftmost pixel columns were cut ("FIX" read ":IX", "Buffered" read
 * "Suffered") and a column of garbage showed at the right edge — the SH1106
 * has 132 columns of RAM and shows 2..129, the classic mismatch. Set
 * OLED_SH1106 to 0 in config.h for a genuine SSD1306.
 *
 * Orientation: 'o' flips the picture 180 degrees and saves it, so the panel
 * can be mounted either way up in the case.
 *
 * Entirely optional and detected at runtime: if no OLED answers on the I2C
 * bus, every method becomes a no-op and the firmware runs exactly as before.
 * No build flag to remember.
 *
 * It shares the I2C bus with the MPU-6050. Do NOT add a second pair of
 * pull-up resistors — most breakouts already carry them, and doubling them
 * weakens the rise time for both devices.
 *
 * U8g2's hardware-I2C driver calls Wire.begin() with the default pins. On the
 * ESP32 those are SDA 21 / SCL 22 — the same pins this board uses — so it
 * does not disturb the bus the IMU is already on.
 *
 * ⚠️ Cost: "_F_" is the full-buffer variant, so every redraw pushes the whole
 * 1 KB framebuffer: roughly 23 ms at 400 kHz, during which no accelerometer
 * samples are taken (~5 lost at 200 Hz). Redraws are therefore capped at 2 Hz,
 * which keeps the loss near 1%. test/test_oled measures the real figure.
 *
 * Coordinates are top-left (setFontPosTop).
 */

// Font set, chosen for size on a moving vehicle AND for flash (we are at 99%):
//   6x10        status bar and small labels      979 B
//   7x14 bold   state word, bottom ticker       1093 B
//   10x20       severity on the detection flash 1396 B
//   logisoso28  digits only: speed, peak g       427 B
// Total ~3.9 KB, less than the 5x8 + 9x15 pair it replaces.
#define DISP_FONT_SMALL u8g2_font_6x10_tr
#define DISP_FONT_BOLD  u8g2_font_7x14B_tr
#define DISP_FONT_BIG   u8g2_font_10x20_tr
#define DISP_FONT_DIGIT u8g2_font_logisoso28_tn

#include <Preferences.h>

class Display {
 public:
  bool begin() {
    // Probe first. U8g2's begin() reports success even with nothing attached,
    // so presence has to be established on the bus directly.
    for (uint8_t addr : {0x3C, 0x3D}) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) { address_ = addr; break; }
    }
    if (address_ == 0) return false;

    oled_.setI2CAddress(address_ << 1);   // U8g2 takes the 8-bit form
    oled_.setBusClock(400000);            // same clock the IMU runs at
    if (!oled_.begin()) return false;
    present_ = true;

    Preferences p;
    p.begin("pathwatch", true);
    flipped_ = p.getBool("oled_flip", false);
    p.end();
    oled_.setDisplayRotation(flipped_ ? U8G2_R2 : U8G2_R0);

    oled_.setFontPosTop();
    oled_.clearBuffer();
    oled_.setFont(DISP_FONT_BIG);
    centre("PathWatch", 14);
    oled_.setFont(DISP_FONT_SMALL);
    centre(FIRMWARE_VERSION, 40);
    oled_.sendBuffer();
    return true;
  }

  bool present() const { return present_; }
  bool flipped() const { return flipped_; }

  /// Rotate 180 degrees and remember it across power cycles.
  void setFlipped(bool on) {
    flipped_ = on;
    Preferences p;
    p.begin("pathwatch", false);
    p.putBool("oled_flip", on);
    p.end();
    if (!present_) return;
    oled_.setDisplayRotation(on ? U8G2_R2 : U8G2_R0);
    lastDraw_ = 0;                        // redraw now, the right way up
  }

  /*
   * Layout, 128x64:
   *
   *   [GPS 8 h1.2      BENCH BLE]   inverted bar: what the unit can see
   *    37 km/h            READY      speed (big) | will it record? (bold)
   *                    12 unsent     waiting for the phone / WiFi
   *   ---------------------------
   *    critical 3.60g 2m            ticker: last detection <-> UID, 4 s each
   *
   * Paging rather than a smooth horizontal scroll: every redraw pushes the
   * full framebuffer (~23 ms with no accelerometer samples taken), so a
   * scroll at a readable 10+ fps would drop a quarter of the samples the
   * detector needs. A page that changes every 4 s costs nothing extra.
   */
  void showStatus(const String &uid, bool hasFix, int sats, float hdop,
                  float kph, uint32_t buffered, int batteryMv, bool bleConnected) {
    if (!present_) return;
    if ((int32_t)(millis() - lastDraw_) < 500) return;
    lastDraw_ = millis();
    char buf[24];

    oled_.clearBuffer();

    // -- status bar, inverted ----------------------------------------------
    oled_.setDrawColor(1);
    oled_.drawBox(0, 0, 128, 11);
    oled_.setDrawColor(0);
    oled_.setFont(DISP_FONT_SMALL);
    if (hasFix) {
      if (hdop < 10) snprintf(buf, sizeof(buf), "GPS %d h%.1f", sats, hdop);
      else           snprintf(buf, sizeof(buf), "GPS %d h>9", sats);
    } else {
      snprintf(buf, sizeof(buf), "NO GPS %d", sats);
    }
    oled_.drawStr(1, 1, buf);
    buf[0] = 0;
    if (activeMinSpeedKph <= 0) strcat(buf, "BENCH ");
    if (bleConnected)           strcat(buf, "BLE ");
    const size_t n = strlen(buf);
    if (n) {
      buf[n - 1] = 0;                     // drop the trailing space
      oled_.drawStr(127 - oled_.getStrWidth(buf), 1, buf);
    }
    oled_.setDrawColor(1);

    // -- speed, big, left ---------------------------------------------------
    int x = 0;
    oled_.setFont(DISP_FONT_DIGIT);
    if (hasFix) {
      snprintf(buf, sizeof(buf), "%.0f", kph);
      oled_.drawStr(0, 13, buf);
      x = oled_.getStrWidth(buf) + 3;
    } else {
      oled_.drawStr(0, 13, "-");
      x = oled_.getStrWidth("-") + 3;
    }
    oled_.setFont(DISP_FONT_SMALL);
    oled_.drawStr(x, 31, "km/h");

    // -- will it record? right ---------------------------------------------
    // The gates are invisible otherwise; a rider needs to know why nothing
    // is being recorded without opening a terminal.
    const char *state = !hasFix                  ? "NO FIX"
                      : kph < activeMinSpeedKph  ? "SLOW"
                                                 : "READY";
    oled_.setFont(DISP_FONT_BOLD);
    oled_.drawStr(127 - oled_.getStrWidth(state), 13, state);
    oled_.setFont(DISP_FONT_SMALL);
    snprintf(buf, sizeof(buf), "%lu unsent", (unsigned long)buffered);
    oled_.drawStr(127 - oled_.getStrWidth(buf), 30, buf);

    oled_.drawHLine(0, 44, 128);

    // -- ticker -------------------------------------------------------------
    // Pages: last detection, UID, and battery once a sense divider exists.
    // 0 mV means no divider (this board has none), not an empty battery.
    const uint8_t pages = batteryMv > 0 ? 3 : 2;
    const uint8_t page = (millis() / 4000) % pages;
    oled_.setFont(DISP_FONT_BOLD);
    if (page == 0) {
      if (lastSeverity_[0]) {
        const uint32_t s = (millis() - lastAtMs_) / 1000;
        char age[8];
        if      (s < 60)   snprintf(age, sizeof(age), "%lus", (unsigned long)s);
        else if (s < 3600) snprintf(age, sizeof(age), "%lum", (unsigned long)(s / 60));
        else               snprintf(age, sizeof(age), "%luh", (unsigned long)(s / 3600));
        snprintf(buf, sizeof(buf), "%s %.2fg %s", lastSeverity_, lastPeakG_, age);
      } else {
        snprintf(buf, sizeof(buf), "no detections");
      }
    } else if (page == 1) {
      snprintf(buf, sizeof(buf), "%s", uid.c_str());
    } else {
      int pct = constrain((batteryMv - 3300) * 100 / (4200 - 3300), 0, 100);
      snprintf(buf, sizeof(buf), "battery %d%%", pct);
    }
    oled_.drawStr(0, 48, buf);

    oled_.sendBuffer();
  }

  /// Full-screen, inverted, so it is visible on a moving vehicle; then fall
  /// back to the status screen.
  void flashDetection(const Detection &d) {
    strncpy(lastSeverity_, d.severity(), sizeof(lastSeverity_) - 1);
    lastPeakG_ = d.peakG;
    lastAtMs_ = millis();
    if (!present_) return;

    char buf[24];
    oled_.clearBuffer();
    oled_.setDrawColor(1);
    oled_.drawBox(0, 0, 128, 64);
    oled_.setDrawColor(0);

    oled_.setFont(DISP_FONT_BIG);
    strncpy(buf, d.severity(), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    for (char *c = buf; *c; c++) *c = toupper(*c);
    centre(buf, 1);

    oled_.setFont(DISP_FONT_DIGIT);
    snprintf(buf, sizeof(buf), "%.2f", d.peakG);
    const int w = oled_.getStrWidth(buf);
    oled_.setFont(DISP_FONT_BIG);
    const int gx = (128 - (w + 3 + oled_.getStrWidth("g"))) / 2;
    oled_.setFont(DISP_FONT_DIGIT);
    oled_.drawStr(gx, 22, buf);
    oled_.setFont(DISP_FONT_BIG);
    oled_.drawStr(gx + w + 3, 30, "g");

    oled_.setFont(DISP_FONT_SMALL);
    snprintf(buf, sizeof(buf), "%.5f %.5f", d.lat, d.lon);
    centre(buf, 54);
    oled_.sendBuffer();
    oled_.setDrawColor(1);

    // Hold ~1.5 s before the next status redraw.
    lastDraw_ = millis() + 1000;
  }

  void showMessage(const char *line1, const char *line2 = nullptr) {
    if (!present_) return;
    oled_.clearBuffer();
    oled_.setDrawColor(1);
    oled_.setFont(DISP_FONT_BOLD);
    centre(line1, line2 ? 14 : 24);
    if (line2) {
      oled_.setFont(DISP_FONT_SMALL);
      centre(line2, 36);
    }
    oled_.sendBuffer();
    lastDraw_ = millis();
  }

 private:
#if OLED_SH1106
  U8G2_SH1106_128X64_NONAME_F_HW_I2C oled_{U8G2_R0, /* reset=*/ U8X8_PIN_NONE};
#else
  U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled_{U8G2_R0, /* reset=*/ U8X8_PIN_NONE};
#endif
  uint8_t address_ = 0;
  bool present_ = false;
  bool flipped_ = false;
  uint32_t lastDraw_ = 0;
  uint32_t lastAtMs_ = 0;
  char lastSeverity_[12] = {0};
  float lastPeakG_ = 0;

  /// Horizontally centred in the current font; clipped text stays left-aligned.
  void centre(const char *s, int y) {
    const int w = oled_.getStrWidth(s);
    oled_.drawStr(w >= 128 ? 0 : (128 - w) / 2, y, s);
  }
};
