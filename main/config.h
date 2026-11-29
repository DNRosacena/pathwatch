#pragma once
/*
 * PathWatch firmware — build configuration.
 *
 * Anything you might reasonably want to change lives here. Credentials do not:
 * they go in secrets.h, which is not committed.
 */

// ---------------------------------------------------------------- hardware --
static const int PIN_SDA     = 21;   // MPU-6050
static const int PIN_SCL     = 22;
static const int PIN_GPS_RX  = 16;   // ESP32 receives; wire to the GPS TX pin
static const int PIN_GPS_TX  = 17;
static const int PIN_BATTERY = 34;   // input-only, behind a 2:1 divider

/*
 * Below this, treat the battery sense as NOT WIRED rather than flat.
 *
 * A single LiPo that genuinely read 500 mV would be destroyed, so any value
 * this low means GPIO 34 is floating — i.e. the divider was never built and
 * the unit is on USB. Reporting that as "0%" would be a lie the app then
 * repeats to the user.
 */
static const int BATTERY_MIN_VALID_MV = 500;
static const int PIN_LED     = 2;    // on-board LED on most WROOM-32 boards

// Status LEDs on the PCB, visible through the lid. Active high, 220 ohm each.
static const int PIN_LED_RED    = 25;  // flash = detection recorded; blink = fault
static const int PIN_LED_YELLOW = 26;  // solid = phone connected over BLE
static const int PIN_LED_GREEN  = 27;  // solid = GPS fix

// Buzzer on the PCB: TMB12A05, an ACTIVE 5 V magnetic buzzer (own oscillator,
// on/off only). Wired straight to the pin with no transistor, which is past
// its rating at 3.3 V — so buzzer.h only ever plays short beeps, each "on"
// clamped to BUZZER_MAX_ON_MS. Patterns and the reasoning: buzzer.h.
static const int PIN_BUZZER     = 14;

// OLED controller. The fitted module is an SH1106 (see display.h for how that
// was established from photos). 0 = genuine SSD1306.
#define OLED_SH1106 1

/*
 * GPS fix rate, in Hz. 1 or 5 only.
 *
 * At 1 Hz and 60 km/h the module fixes every ~16.7 m, so a defect cannot be
 * placed more precisely than that. At 5 Hz it is ~3.3 m, which is about the
 * module's own ~3 m accuracy floor — past that, more samples buy nothing.
 *
 * Do NOT set 10: the MTK3339 cannot emit GGA that fast, and GGA is what
 * carries HDOP. MAX_HDOP below would then be gating on a field that is no
 * longer present. Verify on your own module with test/test_gps.ino ('0').
 */
static const int GPS_UPDATE_HZ = 5;

// ------------------------------------------------------------------ sensing --
// 200 Hz. A pothole impact is a few tens of milliseconds wide, so sampling
// much slower risks stepping over the peak entirely.
static const uint32_t SAMPLE_INTERVAL_US = 5000;

// Window over which a peak is accumulated; reported as sample_window_ms.
static const uint32_t DETECTION_WINDOW_MS = 200;

// Ignore anything gentler than this — engine vibration and ordinary road
// texture live below it.
static const float NOISE_FLOOR_G = 0.35f;

/*
 * Reference severity bands, in g with gravity removed.
 *
 * These are a STARTING POINT, not a result. Real cut-offs depend on
 * suspension, tyre pressure, mounting rigidity and speed — which is exactly
 * what test_mpu6050.ino is for. Whatever you change them to, change them in
 * all three places or the map will disagree with itself:
 *
 *   here
 *   pathwatch/lib/data/enums.dart            AnomalySeverity.fromVerticalAccelG
 *   pathwatch/supabase/functions/device-ingest/index.ts   severityFromG
 */
static const float G_MODERATE = 0.60f;
static const float G_SEVERE   = 1.00f;
static const float G_CRITICAL = 1.60f;

/*
 * Minimum gap between detections, in milliseconds.
 *
 * Load-bearing, not a comfort setting. The server's dedupe key is
 * <device_uid>:<epoch_SECONDS>, so two detections inside the same second
 * collapse into one row and the second is silently lost. Keeping this above
 * 1000 ms guarantees every detection survives. It also debounces the front
 * and rear wheel striking the same defect.
 */
static const uint32_t DETECTION_COOLDOWN_MS = 1200;

// Below walking pace a jolt is more likely a kerb, a gate, or the unit
// being handled than a road defect. 6 km/h since 0.3.12, when the demo
// vehicle became a bicycle (handlebar mount): 10 skipped slow riding, starts
// and climbs. Walking the bike (4-5 km/h) and GPS speed jitter while stopped
// (1-2 km/h) both stay under it.
static const float MIN_SPEED_KPH = 6.0f;

// The gate actually in force. Starts at MIN_SPEED_KPH on every boot. The 'b'
// command (USB or BLE) asks for a new value on the next line: 0 = bench mode
// (detections fire while stationary, to prove detect -> flash -> BLE -> map),
// anything else is the gate in km/h, up to SPEED_GATE_MAX_KPH.
//
// Deliberately NOT saved to NVS: at 0 the unit records every bump, knock and
// handling jolt as a road defect, so bench mode must never survive into a
// ride. A power cycle always puts the road value back.
inline float activeMinSpeedKph = MIN_SPEED_KPH;
static const float SPEED_GATE_MAX_KPH = 60.0f;

// Horizontal dilution of precision. Above this the fix is too loose to pin a
// defect to a lane, so the detection is not worth recording.
static const float MAX_HDOP = 3.0f;

// ------------------------------------------------------------------ storage --
static const char *BUFFER_PATH = "/buffer.ndjson";

// Roughly 150 bytes per line. The build uses the "Minimal SPIFFS" partition
// scheme (needed so BLE + WiFi update mode fit in an OTA app slot), which
// leaves only 128 KB of LittleFS. 300 lines is ~45 KB, and dropFirst()'s
// rewrite-and-rename needs up to twice that free. Still several rides between
// syncs.
static const uint32_t MAX_BUFFERED_DETECTIONS = 300;

// ---------------------------------------------------------------------- BLE --
// MUST match lib/data/services/ble_sync_service.dart. The app filters scan
// results on the service UUID, so a mismatch makes the unit invisible.
#define SERVICE_UUID "7a1f0000-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_DATA    "7a1f0001-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_CONTROL "7a1f0002-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_STATUS  "7a1f0003-5b1e-4c6a-9b2e-0c1a2b3c4d5e"

static const char *FIRMWARE_VERSION = "0.3.13";  // bump on every OTA build

// --------------------------------------------------------------- uploading --
/*
 * Direct WiFi upload. Comment this line out to run BLE-only, which needs no
 * credentials and no token.
 *
 * It MUST be a #define, not a `static const bool`. main.ino gates the WiFi
 * code with `#ifdef`, and the preprocessor cannot see C++ constants — an
 * undefined identifier in `#if` silently evaluates to 0, so a const would
 * leave the feature permanently off no matter what you set it to. That is the
 * kind of bug you lose an evening to.
 */
#define WIFI_UPLOAD_ENABLED   // ON since 0.3.0. Credentials come from the setup portal
                              // (or BLE provisioning) at runtime, not from source.
                              // Costs flash: the build sits at ~99% of min_spiffs.
static const int   UPLOAD_BATCH_MAX    = 100;   // server hard limit is 200

/*
 * SoftAP provisioning.
 *
 * The portal opens automatically when NVS holds no credentials, or on demand
 * with the 'w' command over USB or BLE. It must time out: an unprovisioned
 * unit is still fully functional over BLE, so blocking here forever would
 * break the path that needs none of this.
 */
static const uint32_t PORTAL_TIMEOUT_MS = 300000;   // 5 minutes, when asked for

// When the portal opens BY ITSELF because nothing is stored. Short, because
// an unprovisioned unit is otherwise fully working and this runs on every
// boot until it is provisioned. Any page load extends the deadline to 3 min,
// so somebody actually using the form is never cut off.
static const uint32_t PORTAL_AUTO_TIMEOUT_MS = 60000;

// The BOOT button. Pressed in the first few seconds AFTER power-up (not
// during — GPIO0 low at reset means flash download mode) it reopens the
// setup portal on a WiFi build, or the firmware update page on a BLE-only
// build (see ota_update.h).
static const int      PIN_SETUP            = 0;
static const uint32_t SETUP_HOLD_WINDOW_MS = 3000;

// Firmware update mode gives up after this long with no browser activity.
static const uint32_t UPDATE_IDLE_TIMEOUT_MS = 600000;   // 10 minutes
static const uint32_t UPLOAD_RETRY_MS  = 60000;
