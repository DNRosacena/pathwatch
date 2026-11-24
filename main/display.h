#pragma once
#include <Wire.h>
#include <U8g2lib.h>
#include "config.h"
#include "detection.h"

/*
 * Optional 128x64 status display — 0.96" SSD1306, driven through U8g2.
 *
 * Driver: U8G2_SSD1306_128X64_NONAME_F_HW_I2C. Found by testing on the real
 * panel. The Adafruit SSD1306 library produced speckle and would not refresh
 * on this module; U8g2's NONAME SSD1306 driver renders it cleanly.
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
 * Coordinates are top-left (setFontPosTop), matching the layout this replaced.
 */

// 5x8 for body text: 25 columns, 8 rows. 9x15 for the large readouts.
#define DISP_FONT_SMALL u8g2_font_5x8_tf
#define DISP_FONT_LARGE u8g2_font_9x15_tf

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

    oled_.setFontPosTop();
    oled_.clearBuffer();
    oled_.setFont(DISP_FONT_LARGE);
    oled_.drawStr(19, 18, "PathWatch");
    oled_.setFont(DISP_FONT_SMALL);
    oled_.setCursor(46, 40);
    oled_.print(FIRMWARE_VERSION);
    oled_.sendBuffer();
    return true;
  }

  bool present() const { return present_; }

  /// Call freely; it rate-limits itself.
  void showStatus(const String &uid, bool hasFix, int sats, float hdop,
                  float kph, uint32_t buffered, int batteryMv, bool bleConnected) {
    if (!present_) return;
    if ((int32_t)(millis() - lastDraw_) < 500) return;
    lastDraw_ = millis();

    oled_.clearBuffer();
    oled_.setFont(DISP_FONT_SMALL);

    // -- header: identity + link state ------------------------------------
    oled_.setCursor(0, 0);
    oled_.print(uid.substring(0, 15));
    if (activeMinSpeedKph <= 0) oled_.drawStr(82, 0, "BENCH");
    if (bleConnected) oled_.drawStr(113, 0, "BLE");
    oled_.drawHLine(0, 9, 128);

    // -- GPS ---------------------------------------------------------------
    oled_.setCursor(0, 12);
    if (hasFix) {
      oled_.printf("FIX %dsat hdop %.1f", sats, hdop);
      oled_.setFont(DISP_FONT_LARGE);
      oled_.setCursor(0, 23);
      oled_.printf("%3.0f", kph);
      oled_.setFont(DISP_FONT_SMALL);
      oled_.drawStr(31, 30, "km/h");
      // The speed gate is invisible otherwise — riders need to know why
      // nothing is being recorded.
      if (kph < activeMinSpeedKph) oled_.drawStr(72, 30, "too slow");
    } else {
      oled_.printf("NO FIX  %dsat", sats);
      oled_.drawStr(0, 26, "waiting for sky");
    }

    oled_.drawHLine(0, 42, 128);

    // -- buffer + last detection ------------------------------------------
    oled_.setCursor(0, 46);
    oled_.printf("Buffered %lu", (unsigned long)buffered);

    oled_.setCursor(0, 56);
    if (lastSeverity_[0]) oled_.printf("%s %.2fg", lastSeverity_, lastPeakG_);
    else                  oled_.print("no detections yet");

    // -- battery, right-aligned -------------------------------------------
    // 0 mV means there is no sense divider (this PCB revision has none), not
    // an empty battery — so show "--" rather than a misleading 0%.
    oled_.setCursor(108, 56);
    if (batteryMv <= 0) {
      oled_.print("--%");
    } else {
      int pct = constrain((batteryMv - 3300) * 100 / (4200 - 3300), 0, 100);
      oled_.printf("%3d%%", pct);
    }

    oled_.sendBuffer();
  }

  /// Flash a detection so it is visible on a moving vehicle, then fall back
  /// to the status screen on the next redraw.
  void flashDetection(const Detection &d) {
    strncpy(lastSeverity_, d.severity(), sizeof(lastSeverity_) - 1);
    lastPeakG_ = d.peakG;
    if (!present_) return;

    oled_.clearBuffer();
    oled_.setFont(DISP_FONT_LARGE);
    oled_.drawStr(0, 6, d.severity());
    oled_.setCursor(0, 28);
    oled_.printf("%.2f g", d.peakG);
    oled_.setFont(DISP_FONT_SMALL);
    oled_.setCursor(0, 54);
    oled_.printf("%.5f %.5f", d.lat, d.lon);
    oled_.sendBuffer();

    // Hold the flash on screen before the next status redraw.
    lastDraw_ = millis() + 400;
  }

  void showMessage(const char *line1, const char *line2 = nullptr) {
    if (!present_) return;
    oled_.clearBuffer();
    oled_.setFont(DISP_FONT_SMALL);
    oled_.drawStr(0, 20, line1);
    if (line2) oled_.drawStr(0, 34, line2);
    oled_.sendBuffer();
    lastDraw_ = millis();
  }

 private:
  U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled_{U8G2_R0, /* reset=*/ U8X8_PIN_NONE};
  uint8_t address_ = 0;
  bool present_ = false;
  uint32_t lastDraw_ = 0;
  char lastSeverity_[12] = {0};
  float lastPeakG_ = 0;
};
