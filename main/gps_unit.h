#pragma once
#include <Adafruit_GPS.h>
#include "config.h"

/*
 * GPS, plus the unit's notion of wall-clock time.
 *
 * Those belong together: an ESP32 has no RTC, so without a fix it genuinely
 * does not know what time it is. Detections buffered before the first fix
 * would be stamped with seconds-since-boot, which the server rejects. The
 * phone can also set the clock over BLE (TIME:<epoch>), hence `setEpoch`.
 *
 * Uses Adafruit's library rather than a generic NMEA parser because the
 * Ultimate GPS is configurable and only this library exposes the PMTK
 * command set — which is how the update rate below gets set at all.
 */
class GpsUnit {
 public:
  GpsUnit() : gps_(&Serial2) {}

  void begin() {
    gps_.begin(9600);
    Serial2.begin(9600, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
    delay(300);

    if (GPS_UPDATE_HZ >= 5) {
      // Raise the link rate BEFORE the fix rate. RMC+GGA is ~150 bytes per
      // fix, so 5 Hz needs ~7.5 kbps — too close to 9600 to be reliable.
      gps_.sendCommand(PMTK_SET_BAUD_57600);
      delay(300);
      Serial2.begin(57600, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
      delay(300);
      gps_.sendCommand(PMTK_SET_NMEA_UPDATE_5HZ);
    } else {
      gps_.sendCommand(PMTK_SET_NMEA_UPDATE_1HZ);
    }
    delay(100);

    /*
     * RMC+GGA, deliberately not RMC-only.
     *
     * GGA is what carries HDOP, and this firmware gates on it (MAX_HDOP). It
     * is also why the rate stops at 5 Hz: the MTK3339 cannot emit GGA at
     * 10 Hz, so going faster would silently remove the field the gate reads.
     * See test/test_gps.ino — press '0' to watch that happen.
     */
    gps_.sendCommand(PMTK_SET_NMEA_OUTPUT_RMCGGA);
    delay(100);
    gps_.sendCommand(PGCMD_ANTENNA);
  }

  /// Must be called often. The library consumes one character per read(), so
  /// anything that blocks here loses sentences.
  void poll() {
    for (int i = 0; i < 64 && Serial2.available(); i++) {
      // Count raw characters. This is the diagnostic that separates "the GPS
      // is wired wrong" from "the GPS is fine but has no sky" — without it,
      // both look identical from the serial log.
      if (gps_.read()) chars_++;

      if (gps_.newNMEAreceived()) {
        char *raw = gps_.lastNMEA();   // library returns a mutable buffer

        // Echo the sentence BEFORE parsing. When the module's own FIX LED
        // says it has a lock but this code reports none, the disagreement is
        // only resolvable by reading what actually arrives on the wire —
        // specifically the RMC status field, 'A' for valid or 'V' for void.
        if (rawEcho && onRawLine != nullptr) {
          String line(raw);
          line.trim();
          if (line.length() > 0) onRawLine(line);
        }

        if (!gps_.parse(raw)) {
          badChecksum_++;
          continue;
        }
        sentences_++;
        if (gps_.fix) {
          lastFixMs_ = millis();
          if (gps_.year > 20) syncClockFromGps();
        }
      }
    }
  }

  /// Raw NMEA echo, toggled by the 'g' console command.
  bool rawEcho = false;
  void (*onRawLine)(const String &) = nullptr;

  /// Sentences that arrived but failed to parse — a bad baud rate shows up
  /// here as a high count alongside a healthy character count.
  unsigned long badSentences() const { return badChecksum_; }

  /// What the library currently believes, regardless of staleness.
  bool rawFixFlag() const { return gps_.fix != 0; }
  uint8_t rawFixQuality() const { return gps_.fixquality; }

  // Adafruit's library has no "age of fix", so staleness is tracked here.
  bool hasFix() const {
    return gps_.fix && lastFixMs_ != 0 && (millis() - lastFixMs_) < 5000;
  }

  // latitudeDegrees / longitudeDegrees are SIGNED DECIMAL degrees. The bare
  // `latitude` field is DDMM.MMMM — using it by mistake is a silent, and
  // very confusing, position error.
  double lat() const { return gps_.latitudeDegrees; }
  double lon() const { return gps_.longitudeDegrees; }

  // GPS.speed is in KNOTS. Without this conversion every reading is 1.85x
  // low, which would quietly disable the MIN_SPEED_KPH gate.
  float speedKph() const { return gps_.speed * 1.852f; }

  float hdop() const { return gps_.HDOP > 0 ? gps_.HDOP : 99.0f; }
  int   satellites() const { return gps_.satellites; }
  int   fixQuality() const { return gps_.fixquality; }
  /// Raw NMEA characters received. Zero means nothing is arriving on UART2
  /// at all — check TX/RX are not swapped, and the baud rate.
  unsigned long charsProcessed() const { return chars_; }

  /// Successfully parsed sentences. Climbing while charsProcessed() climbs
  /// means the link is healthy and you are simply waiting for a fix.
  unsigned long sentences() const { return sentences_; }

  long epoch() const {
    if (epochBase_ == 0) return 0;
    return epochBase_ + (long)((millis() - epochBaseMillis_) / 1000);
  }

  bool clockValid() const { return epochBase_ != 0; }

  void setEpoch(long seconds) {
    if (seconds < 1700000000L) return;   // obviously wrong; ignore
    epochBase_ = seconds;
    epochBaseMillis_ = millis();
  }

 private:
  Adafruit_GPS gps_;
  long epochBase_ = 0;
  unsigned long epochBaseMillis_ = 0;
  unsigned long lastFixMs_ = 0;
  unsigned long sentences_ = 0;
  unsigned long chars_ = 0;
  unsigned long badChecksum_ = 0;

  void syncClockFromGps() {
    // Days-from-civil (Howard Hinnant). Avoids a time library for one
    // conversion and is exact across the range we care about.
    int y = 2000 + gps_.year;          // the library reports two digits
    unsigned m = gps_.month;
    unsigned d = gps_.day;
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long days = (long)era * 146097 + (long)doe - 719468;

    epochBase_ = days * 86400L + gps_.hour * 3600L +
                 gps_.minute * 60L + gps_.seconds;
    epochBaseMillis_ = millis();
  }
};
