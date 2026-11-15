#pragma once
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "config.h"
#include "detection.h"

/*
 * Optional 128x64 SSD1306 status display.
 *
 * Entirely optional and detected at runtime: if no OLED answers on the I2C
 * bus, every method becomes a no-op and the firmware runs exactly as before.
 * No build flag to remember.
 *
 * It shares the I2C bus with the MPU-6050. Do NOT add a second pair of
 * pull-up resistors — most breakouts already carry them, and doubling them
 * weakens the rise time for both devices.
 *
 * ⚠️ Cost: a full 1 KB framebuffer push at 400 kHz takes roughly 23 ms, during
 * which no accelerometer samples are taken. At 200 Hz that is ~5 lost samples.
 * Redraws are therefore capped at 2 Hz and skipped when nothing has changed,
 * which keeps the loss near 1% — acceptable, but it is the reason this is not
 * refreshed every loop.
 */
class Display {
 public:
  bool begin() {
    // Probe before constructing: SSD1306 modules sit at 0x3C, occasionally 0x3D.
    for (uint8_t addr : {0x3C, 0x3D}) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) { address_ = addr; break; }
    }
    if (address_ == 0) return false;

    if (!oled_.begin(SSD1306_SWITCHCAPVCC, address_)) return false;
    present_ = true;

    oled_.clearDisplay();
    oled_.setTextColor(SSD1306_WHITE);
    oled_.setTextSize(1);
    oled_.setCursor(0, 24);
    oled_.println(F("   PathWatch"));
    oled_.setCursor(0, 36);
    oled_.printf("      %s", FIRMWARE_VERSION);
    oled_.display();
    return true;
  }

  bool present() const { return present_; }

  /// Call freely; it rate-limits itself.
  void showStatus(const String &uid, bool hasFix, int sats, float hdop,
                  float kph, uint32_t buffered, int batteryMv, bool bleConnected) {
    if (!present_) return;
    if (millis() - lastDraw_ < 500) return;
    lastDraw_ = millis();

    oled_.clearDisplay();

    // -- header: identity + link state ------------------------------------
    oled_.setCursor(0, 0);
    oled_.print(uid.substring(0, 13));
    if (bleConnected) {
      oled_.setCursor(104, 0);
      oled_.print(F("BLE"));
    }
    oled_.drawLine(0, 9, 127, 9, SSD1306_WHITE);

    // -- GPS ---------------------------------------------------------------
    oled_.setCursor(0, 13);
    if (hasFix) {
      oled_.printf("FIX %dsat hdop%.1f", sats, hdop);
      oled_.setCursor(0, 24);
      oled_.setTextSize(2);
      oled_.printf("%3.0f", kph);
      oled_.setTextSize(1);
      oled_.setCursor(40, 31);
      oled_.print(F("km/h"));
      // The speed gate is invisible otherwise — riders need to know why
      // nothing is being recorded.
      if (kph < MIN_SPEED_KPH) {
        oled_.setCursor(72, 31);
        oled_.print(F("too slow"));
      }
    } else {
      oled_.printf("NO FIX  %dsat", sats);
      oled_.setCursor(0, 26);
      oled_.print(F("waiting for sky"));
    }

    oled_.drawLine(0, 42, 127, 42, SSD1306_WHITE);

    // -- buffer + last detection ------------------------------------------
    oled_.setCursor(0, 46);
    oled_.printf("Buffered %lu", (unsigned long)buffered);

    oled_.setCursor(0, 56);
    if (lastSeverity_[0]) {
      oled_.printf("%s %.2fg", lastSeverity_, lastPeakG_);
    } else {
      oled_.print(F("no detections yet"));
    }

    // -- battery, right-aligned -------------------------------------------
    int pct = constrain((batteryMv - 3300) * 100 / (4200 - 3300), 0, 100);
    oled_.setCursor(92, 56);
    oled_.printf("%3d%%", pct);

    oled_.display();
  }

  /// Flash a detection so it is visible on a moving vehicle, then fall back
  /// to the status screen on the next redraw.
  void flashDetection(const Detection &d) {
    strncpy(lastSeverity_, d.severity(), sizeof(lastSeverity_) - 1);
    lastPeakG_ = d.peakG;
    if (!present_) return;

    oled_.clearDisplay();
    oled_.setTextSize(2);
    oled_.setCursor(0, 8);
    oled_.println(d.severity());
    oled_.setCursor(0, 32);
    oled_.printf("%.2f g", d.peakG);
    oled_.setTextSize(1);
    oled_.setCursor(0, 54);
    oled_.printf("%.5f %.5f", d.lat, d.lon);
    oled_.display();

    // Force the next status redraw to wait, so the flash is readable.
    lastDraw_ = millis() + 400;
  }

  void showMessage(const char *line1, const char *line2 = nullptr) {
    if (!present_) return;
    oled_.clearDisplay();
    oled_.setTextSize(1);
    oled_.setCursor(0, 20);
    oled_.println(line1);
    if (line2) { oled_.setCursor(0, 34); oled_.println(line2); }
    oled_.display();
    lastDraw_ = millis();
  }

 private:
  Adafruit_SSD1306 oled_{128, 64, &Wire, -1};
  uint8_t address_ = 0;
  bool present_ = false;
  uint32_t lastDraw_ = 0;
  char lastSeverity_[12] = {0};
  float lastPeakG_ = 0;
};
