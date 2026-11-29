/*
 * PathWatch — ESP32 road-surface anomaly detector
 *
 * "PathWatch: Development of a Low-Cost IoT-Based Road Surface Anomaly
 *  Detection and GPS Mapping System Using an ESP32 and Accelerometer"
 *
 * Detects road defects from vertical acceleration, tags them with GPS, buffers
 * them to flash, and hands them off by either route:
 *
 *   (a) BLE -> phone -> Supabase     always available, phone is the gateway
 *   (b) WiFi -> Edge Function        optional, no phone needed
 *
 * A detection that reaches the server by both routes collapses into one map
 * pin, because the dedupe key is <device_uid>:<epoch_seconds>. That is also
 * why DETECTION_COOLDOWN_MS must stay above one second.
 *
 * ── Wiring (ESP32-WROOM-32) ─────────────────────────────────────────────
 *   MPU-6050   VCC->3V3  GND->GND  SCL->22  SDA->21  (AD0 either way: 0x68 or 0x69)
 *   GPS        VIN->3V3  GND->GND  TX->16   RX->17
 *   Battery    LiPo+ ──[100k]──┬──[100k]── GND, junction -> GPIO 34
 *   LED        on-board GPIO 2
 *
 * Mount RIGIDLY to the vehicle frame. Anything compliant — a seat, a bag, a
 * phone cradle — filters out the exact transient you are trying to measure.
 *
 * ── OLED ────────────────────────────────────────────────────────────────
 *   Optional 0.96" SSD1306 status display, driven through U8g2
 *   (U8G2_SSD1306_128X64_NONAME_F_HW_I2C). Detected at runtime: with no
 *   panel on the bus the firmware runs headless, unchanged. See display.h.
 *
 * ── Libraries ───────────────────────────────────────────────────────────
 *   Adafruit GPS Library          — Library Manager
 *   U8g2 (olikraus)               — Library Manager, for the OLED
 *   everything else ships with the ESP32 Arduino core
 *
 * ── Before first run ────────────────────────────────────────────────────
 *   1. Work through test/ in order; do not skip to this sketch
 *   2. cp secrets_example.h secrets.h   (only if WIFI_UPLOAD_ENABLED)
 *   3. Flash, open Serial at 115200, send 'c' to calibrate while holding still
 */

#include "config.h"
#include "imu.h"
#include "gps_unit.h"
#include "detection.h"
#include "buffer_store.h"
#include "ble_link.h"
#include "ble_console.h"
#include "display.h"
#include "ota_update.h"
#include "buzzer.h"

#ifdef WIFI_UPLOAD_ENABLED
// secrets.h is now a FALLBACK, not a requirement: credentials normally come
// from the setup portal and live in NVS. Compile-time secrets remain useful
// for a bench unit you reflash constantly.
#if __has_include("secrets.h")
#include "secrets.h"
#define HAVE_SECRETS 1
#endif
#include "provisioning.h"
#include "uploader.h"
Uploader     uploader;
Provisioning prov;
#endif

Imu         imu;
GpsUnit     gps;
Display     oled;
Detector    detector;
BufferStore buffer;
BleLink     ble;
BleConsole  console;
OtaPortal   ota;
Buzzer      buzzer;

String deviceUid;
uint32_t lastSampleUs = 0;
uint32_t redUntilMs = 0;     // non-blocking end of the red detection flash
const char *faultMsg = nullptr;   // set once setup() hits a fatal fault
uint32_t restartAtMs = 0;         // deferred reboot after BLE provisioning
uint32_t lastReportMs = 0;
uint32_t detectionsThisSession = 0;
// GPS fix beeps are debounced: a fix that flickers under a bridge or a tree
// should not chirp every second.
bool     fixRaw = false, fixAnnounced = false;
uint32_t fixChangedMs = 0;

/// Stable identity derived from the factory-programmed MAC. The server
/// de-duplicates against this, so it must never change for a given unit.
static String chipUid() {
  uint64_t mac = ESP.getEfuseMac();
  char buf[20];
  snprintf(buf, sizeof(buf), "PW-%04X%08X",
           (uint16_t)(mac >> 32), (uint32_t)mac);
  return String(buf);
}

/// Millivolts at the cell, or 0 when the divider is not wired.
static int readBatteryMv() {
  uint32_t total = 0;
  for (int i = 0; i < 32; i++) { total += analogRead(PIN_BATTERY); delayMicroseconds(100); }
  float raw = total / 32.0f;
  // 2:1 divider, 12-bit ADC, 3.3V reference.
  int mv = (int)((raw / 4095.0f) * 3.3f * 2.0f * 1000.0f);
  // Anything this low is a floating pin, not a discharged cell — a LiPo that
  // actually read 500 mV would be destroyed.
  return mv < BATTERY_MIN_VALID_MV ? 0 : mv;
}

static void runCalibration() {
  LOGF("\nHold the unit STILL for 3 seconds...\n");
  oled.showMessage("Calibrating...", "hold still");
  digitalWrite(PIN_LED, HIGH);
  bool ok = imu.calibrate(3000);
  digitalWrite(PIN_LED, LOW);

  if (ok) {
    LOGF("Calibrated. Baseline %.4f g (saved to flash)\n\n", imu.baseline());
    oled.showMessage("Calibrated", "ready");
  } else {
    // Report the measurement, not a list of guesses. "Moving, or
    // misconfigured" named two causes and distinguished neither.
    LOGF("Calibration FAILED: %s\n",
         imu.lastError() ? imu.lastError() : "unknown");
    LOGF("  measured %.4f g over %d samples (expected ~1.0000 g)\n",
         imu.lastMeasured(), imu.lastSamples());
    Serial.printf("  ACCEL_CONFIG reads 0x%02X (expected 0x08 for +/-4g)\n",
                  imu.accelConfig());
    Serial.println(F("  Keeping the previous baseline.\n"));
    oled.showMessage("Calibration FAILED", "unit was moving?");
  }
  ble.refreshStatus();
}

/// One place both the USB console and the BLE terminal land.
static void handleCommand(char c);

/// Fatal-fault indicator: red LED (and the on-board one) blinking forever.
static void faultBlink(uint32_t ms) {
  const bool on = !digitalRead(PIN_LED_RED);
  digitalWrite(PIN_LED, on);
  digitalWrite(PIN_LED_RED, on);
  delay(ms);
}

/*
 * True if the BOOT button is pressed in the first few seconds after power-up.
 *
 * Note the timing: GPIO0 held LOW *during* reset puts the ESP32 into flash
 * download mode before our code ever runs, so "hold BOOT while powering on"
 * cannot work. Press it just after the unit starts instead.
 */
static bool setupRequested() {
  pinMode(PIN_SETUP, INPUT_PULLUP);
  const uint32_t until = millis() + SETUP_HOLD_WINDOW_MS;
  while ((int32_t)(until - millis()) > 0) {
    if (digitalRead(PIN_SETUP) == LOW) {
      delay(50);                                   // debounce
      if (digitalRead(PIN_SETUP) == LOW) {
        Serial.println(F("BOOT pressed."));
        return true;
      }
    }
    digitalWrite(PIN_LED, (millis() / 500) % 2);
    delay(10);
  }
  digitalWrite(PIN_LED, LOW);
  return false;
}

/// Firmware update mode. Blocks; reboots on success, returns on timeout.
static void enterUpdateMode() {
  oled.showMessage("UPDATE MODE", ("WiFi PathWatch-" +
                   deviceUid.substring(deviceUid.length() - 6)).c_str());
  buzzer.update();
  buzzer.block();      // ota.run() blocks; loop() will not finish the beep
  ota.run(deviceUid, FIRMWARE_VERSION, UPDATE_IDLE_TIMEOUT_MS);
}

/// BLE data link + terminal. Idempotent: a fault can bring it up early.
static void startBle() {
  static bool started = false;
  if (started) return;
  started = true;
  ble.begin(&buffer, deviceUid,
            [](long epoch) { gps.setEpoch(epoch); },
            []() { return readBatteryMv(); },
            []() { return gps.hasFix(); },
            []() { return imu.baseline(); });
  console.begin(ble.server(), handleCommand);
  // Only now that BOTH services exist is it safe to advertise.
  ble.startAdvertising();
  Serial.println(F("BLE advertising (PathWatch + Nordic UART console)."));
}

/*
 * A fault setup() cannot get past. Never returns.
 *
 * It used to be a bare blink loop, which left the unit invisible over BLE —
 * so with no laptop there was no way to learn WHAT failed or to push a fix.
 * Now BLE comes up anyway, the fault is repeated to any connected terminal,
 * and 's' and 'u' keep working (handleCommand refuses the rest while
 * faultMsg is set, since they would touch hardware that is not there).
 */
static void fatal(const char *msg, const char *oledLine2, uint32_t blinkMs) {
  faultMsg = msg;
  Serial.printf("FATAL: %s\n", msg);
  buzzer.fault();      // once, not on every blink
  buzzer.block();
  oled.showMessage(oledLine2, "see BLE terminal");
  startBle();
  uint32_t lastSay = 0;
  while (true) {
    faultBlink(blinkMs);
    if (Serial.available()) handleCommand(Serial.read());
    console.service();
    if (millis() - lastSay > 5000) {
      lastSay = millis();
      LOGF("FATAL: %s. Only s and u work.\n", msg);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);

  // Lamp test: all three status LEDs on for 0.3 s, so a dead or reversed LED
  // is obvious the moment the unit powers up.
  for (int p : {PIN_LED_RED, PIN_LED_YELLOW, PIN_LED_GREEN}) {
    pinMode(p, OUTPUT);
    digitalWrite(p, HIGH);
  }
  delay(300);
  for (int p : {PIN_LED_RED, PIN_LED_YELLOW, PIN_LED_GREEN}) digitalWrite(p, LOW);

  // Buzzer held LOW rather than left floating. GPIO14 puts out PWM while the
  // chip boots, so a faint chirp at power-on is the ESP32, not this code.
  buzzer.begin();

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_BATTERY, ADC_11db);
  while (!Serial && millis() < 3000) {}

  deviceUid = chipUid();
  Serial.println();
  Serial.println(F("=========================================="));
  Serial.printf ("  PathWatch %s (built %s %s)\n", FIRMWARE_VERSION, __DATE__, __TIME__);
  Serial.printf ("  Device UID: %s\n", deviceUid.c_str());
  Serial.println(F("=========================================="));

#ifdef WIFI_UPLOAD_ENABLED
  // Deliberately before the IMU and GPS init, both of which trap forever on
  // failure. A unit with nothing wired to it must still be provisionable.
  // The update page rides on the setup portal, so BOOT stays a recovery path.
  prov.extraRoutes = [](WebServer &s) { ota.attach(s, deviceUid, FIRMWARE_VERSION); };
  prov.load();
  if (!prov.complete()) {
    Serial.println(F("No network credentials stored — opening setup portal for 60 s."));
    prov.runPortal(deviceUid, PORTAL_AUTO_TIMEOUT_MS);
  } else if (setupRequested()) {
    prov.runPortal(deviceUid, PORTAL_TIMEOUT_MS);
  }
#else
  // Recovery path for over-the-air updates. Deliberately this early: it runs
  // before the IMU and GPS init, so a build that hangs or crashes later in
  // setup() can still be replaced from a tablet with no USB.
  Serial.println(F("Press BOOT now for firmware update mode..."));
  if (setupRequested()) enterUpdateMode();
#endif

  if (!buffer.begin()) {
    fatal("LittleFS would not mount", "STORAGE FAULT", 150);
  }
  Serial.printf("Buffer: %lu detection(s) carried over\n",
                (unsigned long)buffer.pending());

  // Bring up I2C explicitly. Imu::begin() also calls Wire.begin(), which is
  // harmless to repeat; this stays so the bus is up before anything probes it.
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);

  if (oled.begin()) {
    Serial.println(F("OLED found — status display active."));
  } else {
    Serial.println(F("No OLED on the I2C bus — running headless (fine)."));
  }

  if (!imu.begin()) {
    fatal("no MPU-6050 - check SDA 21, SCL 22, power", "NO IMU FOUND", 400);
  }
  Serial.printf("IMU at 0x%02X. ", imu.address());
  Serial.printf("IMU ready. Baseline %.4f g, range +/-%dg (%.0f LSB/g)\n",
                imu.baseline(), imu.rangeG(), imu.lsbPerG());
  if (imu.rangeG() != 4) {
    Serial.println(F("NOTE: chip ignored the +/-4g request. Using its actual"));
    Serial.println(F("range instead — readings stay correct, but a very hard"));
    Serial.println(F("impact may clip at +/-2g."));
  }

  gps.begin();
  Serial.printf("GPS on UART2 at %d Hz. First outdoor fix takes 30-60s.\n",
                GPS_UPDATE_HZ);
  oled.showMessage("Waiting for GPS", "go outside");

  startBle();
#ifdef WIFI_UPLOAD_ENABLED
  // Provisioning over BLE: the app sends SSID, password, project ref and the
  // ingest token it just issued. Same NVS keys as the portal form.
  ble.onProvision = [](const String &ssid, const String &pass,
                       const String &ref, const String &token) -> String {
    prov.save(ssid, pass, ref, token);
    LOGF("WiFi credentials received over BLE; testing \"%s\"...\n", ssid.c_str());
    WiFi.mode(WIFI_STA);
    const bool ok = Provisioning::testJoin(ssid, pass, 15000);
    String reply;
    if (ok) {
      reply = "{\"prov\":\"ok\",\"ip\":\"" + WiFi.localIP().toString() + "\"}";
      LOGF("Joined, %s. Restarting in 2 s to start uploading.\n",
           WiFi.localIP().toString().c_str());
    } else {
      reply = "{\"prov\":\"saved\",\"msg\":\"Saved, but could not join the network. "
              "Check the password and that it is 2.4 GHz.\"}";
      LOGF("Saved, but could not join. Restarting in 2 s anyway.\n");
    }
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    restartAtMs = millis() + 2000;   // let the reply reach the phone first
    return reply;
  };
#endif

#ifdef WIFI_UPLOAD_ENABLED
  if (prov.complete()) {
    uploader.begin(&buffer, prov.ssid().c_str(), prov.pass().c_str(),
                   prov.ref().c_str(), prov.token().c_str());
    uploader.deviceUid_ = deviceUid;
    Serial.printf("WiFi upload enabled — network \"%s\" (from setup portal).\n",
                  prov.ssid().c_str());
#ifdef HAVE_SECRETS
  } else {
    uploader.begin(&buffer, WIFI_SSID, WIFI_PASSWORD, SUPABASE_REF, DEVICE_TOKEN);
    uploader.deviceUid_ = deviceUid;
    Serial.println(F("WiFi upload enabled — credentials from secrets.h."));
#endif
  }
  if (!prov.complete()) {
#ifndef HAVE_SECRETS
    Serial.println(F("WiFi upload compiled in but NOT configured. Run 'w' to"));
    Serial.println(F("open the setup portal. BLE sync is unaffected."));
#endif
  }
#else
  Serial.println(F("WiFi upload disabled (BLE only)."));
#endif

  detector.reset();
  buzzer.ready();   // one short beep: setup finished, unit is sampling
  Serial.println(F("\nCommands:  c = calibrate  s = status  x = clear buffer  g = raw NMEA"));
  Serial.println(F("           u = firmware update over WiFi  b = bench mode (speed gate off)"));
#ifdef WIFI_UPLOAD_ENABLED
  Serial.println(F("           w = setup portal  f = forget network credentials"));
#endif
  Serial.println(F("           o = flip the OLED 180 degrees (saved)  m = mute/unmute buzzer (saved)"));
  Serial.println(F("Also available wirelessly: connect a BLE terminal app to"));
  Serial.printf ("PathWatch-%s and use the Nordic UART service.\n\n",
                 deviceUid.c_str());
}

/*
 * 'b' speed prompt. 'b' asks for the speed gate on the next line: 0 = bench
 * mode (gate off), any other number = gate in km/h. Never saved, so a power
 * cycle always restores MIN_SPEED_KPH. A number ends at CR/LF, or 1.5 s after
 * its last digit for terminals set to send no line end. Any letter cancels
 * the prompt and runs as a normal command.
 */
static bool     speedPrompt  = false;
static char     speedBuf[7];
static uint8_t  speedLen     = 0;
static uint32_t speedLastMs  = 0;

static void finishSpeedEntry() {
  speedPrompt = false;
  speedBuf[speedLen] = '\0';
  char *end = nullptr;
  const float v = strtof(speedBuf, &end);
  const bool ok = speedLen > 0 && end && *end == '\0' &&
                  v >= 0.0f && v <= SPEED_GATE_MAX_KPH;
  speedLen = 0;
  if (!ok) {
    LOGF("\"%s\" is not a speed (0-%.0f). Gate stays %.1f km/h.\n",
         speedBuf, SPEED_GATE_MAX_KPH, activeMinSpeedKph);
    return;
  }
  activeMinSpeedKph = v;
  if (v <= 0.0f)
    LOGF("BENCH MODE: speed gate OFF, detections record while stationary.\n"
         "  Never ride like this. Send b then %.0f, or power-cycle, to restore.\n",
         MIN_SPEED_KPH);
  else
    LOGF("Speed gate %.1f km/h until power-cycle (default %.0f).\n",
         v, MIN_SPEED_KPH);
}

static void serviceSpeedPrompt() {
  if (!speedPrompt) return;
  const uint32_t idle = millis() - speedLastMs;
  if (speedLen > 0 && idle > 1500) {
    finishSpeedEntry();
  } else if (speedLen == 0 && idle > 30000) {
    speedPrompt = false;
    LOGF("No speed entered. Gate stays %.1f km/h.\n", activeMinSpeedKph);
  }
}

void loop() {
  // Commands arrive from USB serial or the BLE terminal; both land in the
  // same handler so behaviour cannot drift between them.
  if (Serial.available()) handleCommand(Serial.read());
  console.service();   // commands queued by the BLE write callback
  serviceSpeedPrompt();
  gps.poll();
  buzzer.service();
  ble.service();
  if (restartAtMs && (int32_t)(millis() - restartAtMs) >= 0) ESP.restart();

  // -- status LEDs ----------------------------------------------------------
  digitalWrite(PIN_LED_GREEN,  gps.hasFix());

  // -- GPS fix beeps (debounced 3 s) ---------------------------------------
  if (gps.hasFix() != fixRaw) {
    fixRaw = gps.hasFix();
    fixChangedMs = millis();
  } else if (fixRaw != fixAnnounced && millis() - fixChangedMs > 3000) {
    fixAnnounced = fixRaw;
    if (fixRaw) buzzer.gpsFix(); else buzzer.gpsLost();
  }
  digitalWrite(PIN_LED_YELLOW, ble.connected());
  if (redUntilMs && (int32_t)(millis() - redUntilMs) >= 0) {
    digitalWrite(PIN_LED_RED, LOW);
    digitalWrite(PIN_LED, LOW);
    redUntilMs = 0;
  }

#ifdef WIFI_UPLOAD_ENABLED
  // Only when the phone is not attached — a BLE sync mid-upload fights for
  // the same radio and both get slower.
  if (!ble.connected()) uploader.service();
#endif

  // -- sampling -------------------------------------------------------------
  uint32_t now = micros();
  if (now - lastSampleUs < SAMPLE_INTERVAL_US) return;
  lastSampleUs = now;

  float verticalG = imu.readVerticalG();

  Detection d;
  if (detector.feed(verticalG, gps.hasFix(), gps.lat(), gps.lon(),
                    gps.speedKph(), gps.hdop(), gps.epoch(), d)) {
    if (buffer.append(d)) {
      detectionsThisSession++;
      LOGF("[%s] %.3f g  %.6f,%.6f  %.0f km/h  conf %.2f  (buffered %lu)\n",
           d.severity(), d.peakG, d.lat, d.lon, d.speedKph,
           d.confidence(), (unsigned long)buffer.pending());
      ble.refreshStatus();
      // Live mode: notify the phone immediately. A no-op unless a phone is
      // connected and has sent LIVE:1. The record is already in flash, so a
      // dropped live packet costs nothing — the next SYNC offers it again and
      // the server's dedupe key collapses the two into one row.
      ble.pushLive(d);

      // One blink per detection — on a moving bike the LED is often the only
      // feedback you get. The OLED, if fitted, shows what was recorded.
      // Non-blocking: the old delay(40) stalled the 200 Hz sampler for 8
      // samples after every detection.
      digitalWrite(PIN_LED, HIGH);
      digitalWrite(PIN_LED_RED, HIGH);
      redUntilMs = millis() + 400;   // 80 ms was too short to notice next to the OLED flash
      oled.flashDetection(d);
      buzzer.detection(d.severity());
    } else {
      Serial.println(F("Buffer FULL — sync to the phone to free space."));
    }
  }

  // -- display --------------------------------------------------------------
  // Rate-limits itself to 2 Hz internally; a full framebuffer push costs
  // ~23 ms of sampling, so it must not be called per loop.
  oled.showStatus(deviceUid, gps.hasFix(), gps.satellites(), gps.hdop(),
                  gps.speedKph(), buffer.pending(), readBatteryMv(),
                  ble.connected());

  // -- heartbeat ------------------------------------------------------------
  if (millis() - lastReportMs > 10000) {
    lastReportMs = millis();
    if (!gps.hasFix()) {
      LOGF("waiting for fix... sats %d  chars %lu  sentences %lu%s\n",
                    gps.satellites(), gps.charsProcessed(), gps.sentences(),
                    gps.charsProcessed() == 0
                        ? "   <- NO DATA ON UART2: check TX/RX and baud"
                        : "");
    }
  }
}

/// Raw NMEA sink for the 'g' command.
static void emitRawNmea(const String &line) {
  Serial.println(line);
  console.print(line);
}

/// Commands, from USB serial or the BLE terminal.
static void handleCommand(char c) {
    if (speedPrompt) {
      if ((c >= '0' && c <= '9') || c == '.') {
        if (speedLen < sizeof(speedBuf) - 1) speedBuf[speedLen++] = c;
        speedLastMs = millis();
        return;
      }
      if (c == '\n' || c == '\r' || c == ' ') {
        if (speedLen > 0) finishSpeedEntry();   // CR/LF right after 'b' is ignored
        return;
      }
      speedPrompt = false;
      speedLen = 0;
      LOGF("Speed entry cancelled. Gate stays %.1f km/h.\n", activeMinSpeedKph);
      // fall through: run this key as a normal command
    }
    if (c == '\n' || c == '\r' || c == ' ') return;
    if (faultMsg) {
      if (c == 'u') { LOGF("Entering firmware update mode.\n"); delay(200); enterUpdateMode(); }
      else LOGF("PathWatch %s (built %s %s) UID %s\nFATAL: %s. Only s and u work.\n",
                FIRMWARE_VERSION, __DATE__, __TIME__, deviceUid.c_str(), faultMsg);
      return;
    }
    if (c == 'g') {
      gps.onRawLine = emitRawNmea;
      gps.rawEcho = !gps.rawEcho;
      LOGF("raw NMEA echo %s\n", gps.rawEcho ? "ON" : "OFF");
      if (gps.rawEcho) {
        LOGF("  In $GPRMC the 3rd field is the status: A = valid, V = void.\n");
        LOGF("  In $GPGGA the 7th is fix quality: 0 = none, 1 = GPS.\n");
      }
    }
#ifdef WIFI_UPLOAD_ENABLED
    else if (c == 'w') {
      LOGF("Opening setup portal. BLE will drop while the AP is up.\n");
      prov.runPortal(deviceUid, PORTAL_TIMEOUT_MS);
    }
    else if (c == 'f') {
      prov.clear();
      LOGF("Stored network credentials erased. Run 'w' to set them again.\n");
    }
#endif
    else if (c == 'u') {
      LOGF("Entering firmware update mode. BLE will drop; reconnect after.\n");
      delay(200);                     // let the BLE notification go out first
      enterUpdateMode();
    }
    else if (c == 'b') {
      speedPrompt = true;
      speedLen = 0;
      speedLastMs = millis();
      LOGF("Speed gate is %.1f km/h. Send the new value in km/h:\n"
           "  0 = bench mode (gate off), %.0f = default. Not saved.\n",
           activeMinSpeedKph, MIN_SPEED_KPH);
    }
    else if (c == 'o') {
      oled.setFlipped(!oled.flipped());
      LOGF("OLED %s (saved).\n", oled.flipped() ? "flipped 180 degrees" : "normal way up");
    }
    else if (c == 'm') {
      buzzer.setMuted(!buzzer.muted());
      LOGF("Buzzer %s (saved).\n", buzzer.muted() ? "muted" : "on");
      buzzer.ready();   // a no-op when muted, so you hear it only when it is on
    }
    else if (c == 'c') runCalibration();
    else if (c == 'x') { buffer.clear(); ble.refreshStatus(); LOGF("Buffer cleared.\n"); }
    else if (c == 's') {
      // "0 mV" reads as a dead battery. Say what is actually true.
      const int mv = readBatteryMv();
      char batt[20];
      if (mv == 0) snprintf(batt, sizeof(batt), "no batt sense");
      else         snprintf(batt, sizeof(batt), "%d mV", mv);

      LOGF("\nPathWatch %s (built %s %s)\n", FIRMWARE_VERSION, __DATE__, __TIME__);
      if (activeMinSpeedKph <= 0) LOGF("BENCH MODE (speed gate off)\n");
      else LOGF("Speed gate %.1f km/h%s\n", activeMinSpeedKph,
                activeMinSpeedKph != MIN_SPEED_KPH ? " (temporary, set with b)" : "");
      LOGF("UID %s | buffered %lu | fix %s | sats %d | hdop %.1f | %.1f km/h | %s\n",
           deviceUid.c_str(), (unsigned long)buffer.pending(),
           gps.hasFix() ? "yes" : "no", gps.satellites(), gps.hdop(),
           gps.speedKph(), batt);
      LOGF("raw fix flag %d  quality %d  parsed %lu  unparsed %lu\n",
           gps.rawFixFlag() ? 1 : 0, gps.rawFixQuality(),
           gps.sentences(), gps.badSentences());
      LOGF("Skipped - no fix: %lu, too slow: %lu, poor hdop: %lu\n",
           (unsigned long)detector.skippedNoFix(),
           (unsigned long)detector.skippedSlow(),
           (unsigned long)detector.skippedHdop());
      LOGF("IMU resets since boot: %lu\n", (unsigned long)imu.resets());
      if (ble.drops() == 0) LOGF("BLE drops since boot: 0\n\n");
      else LOGF("BLE drops since boot: %lu, last 0x%02X %s after %.1f s\n\n",
                (unsigned long)ble.drops(), ble.lastDropReason(),
                BleLink::reasonText(ble.lastDropReason()),
                ble.lastDropAfterMs() / 1000.0f);
    }
}
