/*
 * PathWatch — test 4 of 6: Adafruit Ultimate GPS
 *
 * Library required: "Adafruit GPS Library" (Adafruit) — Library Manager.
 * It will offer to pull in Adafruit BusIO; accept.
 *
 * Why this library rather than a generic NMEA parser: the Ultimate GPS is a
 * configurable module, and this library exposes the PMTK command set. That
 * matters here — see the update-rate note below, which directly limits how
 * precisely a defect can be placed.
 *
 * Wiring (ESP32-WROOM-32, UART2):
 *   GPS VIN -> 3V3 or 5V depending on your breakout's regulator
 *   GPS GND -> GND
 *   GPS TX  -> GPIO 16   (GPS transmits -> ESP32 receives)
 *   GPS RX  -> GPIO 17   (needed here: this sketch SENDS configuration)
 *   GPS PPS -> GPIO 18   (optional)
 *
 * Unlike the TinyGPSPlus version, the RX wire is no longer optional — PMTK
 * configuration is sent to the module.
 *
 * ⚠️ First fix outdoors takes 30–60 s from cold, and indoors may never come.
 * "Sentences parsed" climbing with "Fix: NO" means the wiring is fine and you
 * simply have no sky. Take it outside before suspecting the hardware.
 *
 * Serial commands: r = raw NMEA echo · 1 = 1 Hz · 5 = 5 Hz · 0 = 10 Hz
 */

#include <Adafruit_GPS.h>

static const int PIN_GPS_RX = 16;  // ESP32 receives here
static const int PIN_GPS_TX = 17;

#define GPSSerial Serial2
Adafruit_GPS GPS(&GPSSerial);

/*
 * Update rate. This is a real engineering decision, not a default to leave
 * alone.
 *
 * At 1 Hz and 60 km/h the vehicle travels ~16.7 m between fixes, so a pothole
 * can only ever be placed to within about that distance — far coarser than the
 * ~5 m the precision-9 geohash in the dedupe key implies. At 5 Hz it is ~3.3 m.
 *
 * The catch is bandwidth: RMC+GGA is roughly 150 bytes per fix, so 5 Hz needs
 * ~7.5 kbps against a 9600 baud link. That is too close to the ceiling, which
 * is why switching to 5 Hz here also raises the module to 57600 baud.
 *
 * Why not 10 Hz? Bandwidth is not the problem at 57600 — it fits. Two other
 * things are:
 *
 *   1. The MTK3339 cannot emit RMC+GGA at 10 Hz; it needs RMC-only. That
 *      drops altitude, satellite count and HDOP. This project GATES on HDOP
 *      (MAX_HDOP in main/config.h) and stores it on every anomaly as evidence
 *      of how trustworthy the position is, so losing it costs more than the
 *      extra samples are worth.
 *   2. The module's position error is ~3 m CEP whatever the rate. At 60 km/h
 *      5 Hz already puts a fix every 3.3 m — at the accuracy floor. 10 Hz
 *      samples every 1.67 m, finer than the hardware can resolve. More
 *      points, not more precision.
 *
 * Press '0' to try it anyway and watch HDOP go to zero. Measure on YOUR
 * module rather than trusting either of us.
 */
static const bool USE_5HZ = true;

bool echoRaw = false;
uint32_t lastReport = 0;
int currentHz = 1;
uint32_t fixCount = 0;      // measures the rate ACTUALLY achieved
uint32_t rateWindowStart = 0;

// 1, 5 or 10 Hz.
static void configure(int hz) {
  if (hz >= 5) {
    // Raise the link rate BEFORE the fix rate, or the sentences will not fit.
    GPS.sendCommand(PMTK_SET_BAUD_57600);
    delay(300);
    GPSSerial.begin(57600, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
    delay(300);
  }

  if (hz == 10) {
    GPS.sendCommand(PMTK_SET_NMEA_UPDATE_10HZ);
    delay(100);
    // Forced, not chosen: the module will not keep up with GGA at 10 Hz.
    // HDOP, altitude and satellite count all disappear with it.
    GPS.sendCommand(PMTK_SET_NMEA_OUTPUT_RMCONLY);
    Serial.println(F("  !! RMC-only: HDOP, altitude and sats are now UNAVAILABLE"));
    Serial.println(F("  !! main/config.h gates on HDOP — 10 Hz would break that gate"));
  } else {
    GPS.sendCommand(hz == 5 ? PMTK_SET_NMEA_UPDATE_5HZ : PMTK_SET_NMEA_UPDATE_1HZ);
    delay(100);
    // RMC gives speed and course; GGA gives altitude, satellites and HDOP.
    GPS.sendCommand(PMTK_SET_NMEA_OUTPUT_RMCGGA);
  }
  delay(100);
  GPS.sendCommand(PGCMD_ANTENNA);   // report external-antenna status

  currentHz = hz;
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}

  Serial.println();
  Serial.println(F("PathWatch GPS test — Adafruit Ultimate GPS on UART2"));

  GPS.begin(9600);
  GPSSerial.begin(9600, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
  delay(500);

  configure(USE_5HZ ? 5 : 1);

  Serial.printf("Configured: %d Hz, %s baud\n", currentHz, currentHz >= 5 ? "57600" : "9600");
  Serial.println(F("Commands: r = raw NMEA · 1 = 1 Hz · 5 = 5 Hz · 0 = 10 Hz"));
  Serial.println(F("Go outside. Indoors this will likely never get a fix."));
  Serial.println();
}

static float kphNow() { return GPS.speed * 1.852f; }

void loop() {
  // Must be called constantly — the library buffers one character per call,
  // so anything that blocks here loses sentences.
  char c = GPS.read();
  if (echoRaw && c) Serial.write(c);

  if (GPS.newNMEAreceived()) {
    // parse() must be called before the fields are valid. It also clears the
    // flag, so skipping it means never seeing the next sentence.
    if (!GPS.parse(GPS.lastNMEA())) return;
    fixCount++;   // count parsed sentences to measure the real rate
  }

  if (Serial.available()) {
    char k = Serial.read();
    if (k == 'r') { echoRaw = !echoRaw; Serial.printf("\nraw echo %s\n", echoRaw ? "ON" : "OFF"); }
    else if (k == '1') { Serial.println(F("\n-> 1 Hz"));  configure(1); }
    else if (k == '5') { Serial.println(F("\n-> 5 Hz"));  configure(5); }
    else if (k == '0') { Serial.println(F("\n-> 10 Hz")); configure(10); }
    fixCount = 0; rateWindowStart = millis();
  }

  if (echoRaw) return;
  if (millis() - lastReport < 1000) return;
  lastReport = millis();

  if (GPS.fix) {
    // latitudeDegrees / longitudeDegrees are signed decimal degrees.
    // The bare `latitude` field is DDMM.MMMM — using it by mistake puts you
    // in the wrong hemisphere-ish and is a classic source of silent error.
    // Measured, not assumed — this is the rate the module is really managing.
    float achieved = rateWindowStart ? (fixCount * 1000.0f / (millis() - rateWindowStart)) : 0;
    Serial.printf("FIX q%d  %.6f, %.6f   sats:%d  hdop:%.2f  alt:%.1fm   [%.1f sentences/s, set %d Hz]\n",
                  GPS.fixquality, GPS.latitudeDegrees, GPS.longitudeDegrees,
                  GPS.satellites, GPS.HDOP, GPS.altitude, achieved, currentHz);

    if (currentHz == 10 && GPS.HDOP == 0) {
      Serial.println(F("  ^ HDOP reads 0 because GGA is gone. This is the 10 Hz trade."));
    }

    // Distance between fixes is what actually limits how precisely a defect
    // can be placed. Compare it against the module's ~3 m accuracy floor.
    if (currentHz > 0) {
      float metresPerFix = (kphNow() / 3.6f) / currentHz;
      Serial.printf("  at this speed: one fix every %.1f m (module accuracy ~3 m)\n",
                    metresPerFix);
    }

    // GPS.speed is in KNOTS. Forgetting this conversion makes every speed
    // reading 1.85x too low, which would silently disable the project's
    // minimum-speed gate.
    float kph = GPS.speed * 1.852f;
    Serial.printf("  speed: %.1f km/h (%.2f knots)  course: %.0f deg\n",
                  kph, GPS.speed, GPS.angle);

    // The library reports a two-digit year.
    Serial.printf("  UTC: 20%02d-%02d-%02d %02d:%02d:%02d\n",
                  GPS.year, GPS.month, GPS.day,
                  GPS.hour, GPS.minute, GPS.seconds);

    if (kph < 10.0f) {
      Serial.println(F("  (below the 10 km/h gate — detections would be skipped)"));
    }
    if (GPS.HDOP > 3.0f) {
      Serial.println(F("  (HDOP above 3.0 — too loose to pin a defect to a lane)"));
    }
  } else {
    Serial.printf("Fix: NO   sats in view: %d   quality: %d\n",
                  GPS.satellites, GPS.fixquality);
    static uint32_t waiting = 0;
    if (++waiting % 10 == 0) {
      Serial.println(F("  Still nothing. If sats stays 0 outdoors for minutes,"));
      Serial.println(F("  check TX/RX are not swapped and the module LED blinks."));
    }
  }
  Serial.println();
}
