# PathWatch — ESP32 firmware

Detects road-surface defects from vertical acceleration, GPS-tags them,
buffers them to flash, and delivers them by either route:

- **BLE → phone → Supabase** — always available, phone is the gateway
- **WiFi → Edge Function** — optional, no phone needed

The contract this implements is
`~/Projects/VS_Projects/pathwatch/docs/device-protocol.md`. That document is
the source of truth; if the two ever disagree, the document wins.

```
pathwatch/
├─ test/     one sketch per component — work through these first
│  ├─ test_i2c_scan/      is the MPU-6050 electrically there?
│  ├─ test_mpu6050/       read + calibrate + find your own thresholds
│  ├─ test_oled/          panel check, redraw benchmark, shared-bus proof
│  ├─ test_oled_identify/ run this if test_oled shows speckle or won't refresh
│  ├─ test_gps/           NMEA, fix, speed, HDOP
│  ├─ test_battery/       ADC divider, calibrate against a multimeter
│  └─ test_ble/           full BLE protocol with FAKE detections
└─ main/     the real firmware
```

---

## Wiring (ESP32-WROOM-32)

| From | To | Note |
|---|---|---|
| MPU-6050 VCC | **3V3** | not 5V |
| MPU-6050 GND | GND | common with GPS and battery negative |
| MPU-6050 SCL | GPIO 22 | default `Wire` SCL |
| MPU-6050 SDA | GPIO 21 | default `Wire` SDA |
| MPU-6050 AD0 | leave unconnected | firmware finds the chip at `0x68` or `0x69` |
| GPS VIN | 3V3 or 5V | depends on your breakout's regulator |
| GPS GND | GND | |
| GPS TX | GPIO 16 | GPS transmits → ESP32 receives |
| GPS RX | GPIO 17 | only needed to send config sentences |
| GPS PPS | GPIO 18 | optional, best time reference available |
| OLED VCC | 3V3 | optional 0.96" 128x64 SSD1306 — check its pin order: modules ship as both VCC-GND and GND-VCC |
| OLED GND | GND | |
| OLED SCL | GPIO 22 | shares the bus with the MPU-6050 |
| OLED SDA | GPIO 21 | |

Battery sense — a 2:1 divider keeps a 4.2 V cell inside the 3.3 V ADC range:

```
LiPo + ──[ 100 kΩ ]──┬──[ 100 kΩ ]── GND
                     └── GPIO 34        (input-only: cannot be driven by accident)
```

Pull-ups: most MPU-6050 breakouts already carry them on SDA/SCL. If you add the
OLED to the same bus, do **not** add a second pair — one set per bus, or the
rise time suffers.

The OLED is genuinely optional. `main` probes `0x3C` and `0x3D` at startup; if
nothing answers, every display call becomes a no-op and the firmware behaves
exactly as before. There is no build flag to remember.

UART2 is used for GPS so the USB console on UART0 stays free. Share them and
you cannot tell your own prints from NMEA.

**Mount rigidly to the vehicle frame.** A seat, a bag or a phone cradle is
compliant, and compliance filters out the exact transient you are measuring.
Note which axis ends up vertical — every threshold is about vertical
acceleration.

---

## Setup

Arduino IDE → Boards Manager → **esp32 by Espressif**. Board: *ESP32 Dev
Module*. Two libraries from Library Manager:

- **Adafruit GPS Library** (Adafruit) — `test_gps` and `main`. It will offer
  to pull in Adafruit BusIO; accept.
- **U8g2** (olikraus) — the OLED driver for `main`, `test_oled` and
  `test_oled_identify`. Required for `main` to compile even with no display
  fitted; the firmware detects the panel's absence at runtime and runs
  headless. The fitted panel is an **SH1106** (`U8G2_SH1106_128X64_NONAME_F_HW_I2C`,
  set by `OLED_SH1106` in `config.h`) — that is also why the Adafruit SSD1306
  library rendered speckle on it. The Adafruit SSD1306 and GFX libraries are
  no longer used.

Everything else ships with the ESP32 core. TinyGPSPlus is no longer used.

---

## Order of work

Do not skip to `main/`. Each test removes one variable, and debugging a
detection algorithm when the real fault is a loose SDA wire wastes an evening.

1. **`test_i2c_scan`** — expect `0x68 <- MPU-6050`. Nothing else matters until
   this passes.
2. **`test_mpu6050`** — calibrate, then tap the board. This is also where you
   find *your* thresholds: mount it, ride over a defect you judge "severe",
   read the peak. The defaults are a starting point, not a result.
3. **`test_oled`** — optional hardware, but run it if you fitted one. Beyond
   checking for dead pixels it does two things worth having: it **measures**
   how long a full framebuffer push really takes on your panel (the firmware
   assumes ~23 ms and budgets ~1% of lost accelerometer samples around that
   figure), and it hammers the display while reading the MPU-6050 to prove
   the two can share the bus. It also renders the exact status layout `main`
   draws, so you can judge it before flashing.

   **If the panel shows speckled "dead" pixels, will not refresh, or only
   renders a readable band at the top — it is almost certainly not broken.**
   That is what a controller or geometry mismatch looks like. Run
   `test_oled_identify`, which cycles through the four likely combinations and
   shows a numbered test card on each; exactly one will render cleanly. (For
   this project's 0.96" module the answer was SSD1306 128x64 NONAME, already
   set in `main`.) The usual culprits:

   | Symptom | Likely cause |
   |---|---|
   | Speckle, partly-legible strip | SH1106 sold as "SSD1306" — common on 1.3" |
   | Top half fine, bottom garbage | Panel is 128x32, driver set to 128x64 |
   | Nothing at all, no I2C answer | Power or wiring, not the driver |
   | I2C answers but init fails | Wrong controller family |

   Physical size is a strong hint: 0.96" is usually SSD1306 128x64, 0.91" is
   usually SSD1306 128x32, and 1.3" is very often SH1106.

4. **`test_gps`** — go outside. First fix takes 30–60 s and may never come
   indoors. Sentences climbing with `Fix: NO` means wiring is fine, you just
   have no sky.

   This sketch also settles a real design question. At **1 Hz and 60 km/h the
   module only fixes every ~16.7 m**, so a pothole cannot be placed more
   precisely than that — far coarser than the ~5 m the precision-9 geohash in
   the dedupe key implies. At 5 Hz it is ~3.3 m. The sketch defaults to 5 Hz
   and raises the link to 57600 baud to fit the extra sentences. Press `1`/`5`
   to compare. **`main` is still at 1 Hz** — carry this across once you have
   confirmed 5 Hz is stable on your module.
5. **`test_battery`** — compare against a multimeter, tune `CALIBRATION_FACTOR`.
6. **`test_ble`** — serves three invented detections. Pair the phone app and
   watch pins appear on the map. This separates "is the protocol right?" from
   "is the detector right?", which are miserable to debug together.
7. **`main`** — the real thing.

---

## First run of `main`

Flash, open Serial at 115200, then:

| Key | Does |
|---|---|
| `c` | Calibrate — hold the unit still for 3 s. Saved to flash. |
| `s` | Status: buffer depth, fix, satellites, HDOP, speed, battery, IMU resets, BLE drops and why the last one happened |
| `x` | Clear the buffer |
| `b` | Asks for the speed gate, then send a number: `0` = bench mode (gate off, records while stationary, OLED shows `BENCH`); e.g. `8` = only record at 8 km/h or faster. Never saved; a power cycle restores the 6 km/h default. |
| `u` | Firmware update over WiFi (see below) |
| `o` | Flip the OLED 180° (saved across power cycles) |
| `m` | Mute / unmute the buzzer (saved across power cycles) |

### What the OLED shows

Device UID and BLE link state on the top line; GPS fix, satellites and HDOP;
speed in large type, with a **"too slow"** marker when you are under the
6 km/h gate — otherwise there is no way to tell why nothing is being
recorded. Below the divider: buffered count, the last detection's severity and
peak g, and battery percentage. A detection flashes full-screen for a moment
before the status view returns.

⚠️ A full framebuffer push costs ~23 ms, during which no accelerometer samples
are taken — about 5 lost samples at 200 Hz. Redraws are capped at 2 Hz, which
keeps the loss near 1%. That cap is the reason the screen is not refreshed
every loop, and it is worth leaving alone.

Calibrate once per vehicle. The baseline is stored in NVS and survives reboots.

### Firmware updates without a laptop

Build with the **Minimal SPIFFS (1.9MB APP with OTA / 190KB SPIFFS)**
partition scheme — always, from now on:

```bash
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=min_spiffs main
```

The default 1.3 MB slot cannot hold BLE plus the WiFi stack the update page
needs. The first flash with this scheme must be over USB (OTA cannot change
the partition table) and reformats the detection buffer, so sync first.

Then, from any phone or tablet:

1. Enter update mode: send `u` from the BLE terminal (or USB), **or** press
   **BOOT** within 3 s of power-up. BOOT is the recovery path — it runs before
   the IMU/GPS init, so a build that hangs later in `setup()` can still be
   replaced. Yellow LED blinks fast while in update mode.
2. Join WiFi `PathWatch-<last 6 of UID>`, password = the full UID.
3. Open `http://192.168.4.1/`, pick **`main.ino.bin`** (not the `merged`,
   `bootloader` or `partitions` file — those are refused), upload.
4. The unit verifies the image, reboots into it, and `s` (or the boot banner)
   shows the new version and build time. A failed or interrupted upload changes nothing.

Bump `FIRMWARE_VERSION` in `config.h` on every OTA build. Only upload builds of
`main/` — a sketch without `ota_update.h` cannot be replaced over the air.

### WiFi upload

**On since 0.3.0** (`#define WIFI_UPLOAD_ENABLED` in `config.h`). The unit
uploads straight to Supabase over WiFi whenever no phone is connected over
BLE. It needs credentials, which it gets at runtime — never from source.

The build is ~1.95 MB of the Minimal SPIFFS slot's 1,966,080 bytes (**99%**).
Huge APP has more room but no OTA, so updates would need USB again.

1. In the app: **Device → Issue WiFi ingest token**. Shown **once** — the
   database stores only its SHA-256.
2. With nothing stored, the unit opens the setup portal by itself for 60 s at
   boot (3 min once someone loads the page), then carries on BLE-only.
   Otherwise press **BOOT** within 3 seconds of power-up, or send `w` from
   any console. It raises an access point:

   | | |
   |---|---|
   | Network | `PathWatch-<last 6 of the UID>` |
   | Password | the full device UID, printed on the unit (`PW-` + 12 hex) |
   | Then open | `http://192.168.4.1/` (most phones pop it up by themselves) |

   Enter the WiFi network (2.4 GHz only), its password, the Supabase project
   ref and the ingest token. The unit tests the connection, stores everything
   in NVS, and reboots onto your network.

   The portal page also links to **Firmware update** (`/update`), so on this
   build BOOT is still a recovery path for a bad image.

**Or skip the portal (Android, firmware 0.3.1+):** after **Issue WiFi ingest
token**, tap **Send to unit**, enter the network name and password, and pick
the unit. The app writes everything over BLE; the unit tests the network,
reports back and restarts. Protocol: app repo `docs/device-protocol.md` §3.3b.

Press BOOT *after* power-up, never during — GPIO0 held low at reset puts the
ESP32 into flash download mode before any of this code runs.

`secrets.h` is now only a fallback for a bench unit you reflash constantly.
If it is absent the firmware compiles fine and expects the portal instead.
`f` erases stored credentials.

Approximate cost, measured not guessed:

| Build | Flash |
|---|---|
| BLE only (default partition) | 1,204,683 (91%) — no longer fits with OTA |
| BLE + OTA update page (Minimal SPIFFS) | 1,815,119 (92%) |
| WiFi upload + setup portal (Huge APP) | 1,924,035 (61%) |
| WiFi upload + portal + OTA (Minimal SPIFFS), 0.3.0 | 1,951,447 (99%) |

The portal itself is ~35 KB of that. Almost all the rest is the WiFi stack,
which the upload path needs regardless.

The firmware never holds the Supabase anon key, and never holds a user
credential of any kind. The token proves *"I am this device"*; the server
reads `owner_id` off the `devices` row. A stolen unit exposes no account.

---

## Three things that are load-bearing

**Detections must be ≥1 second apart.** The server's dedupe key is
`<device_uid>:<epoch_seconds>`, so two detections inside the same second
collapse into one row and the second is silently lost. That is what
`DETECTION_COOLDOWN_MS = 1200` protects. It also debounces the front and rear
wheel hitting the same defect.

**Live mode is presentation, not the data path.** With `LIVE:1` the unit
pushes each detection as it happens, but never acknowledges them — they stay
in flash and are offered again at the next `SYNC`. That is safe because the
server's dedupe key collapses the two into one row. Batch sync remains the
guarantee; live just makes it visible instantly.

**`ACK` is the commit point.** The device frees buffered records only when the
consumer confirms it has them. Freeing on send instead loses a ride's data to
one dropped connection.

**The severity bands exist in three places** and must not drift:

| Where | What |
|---|---|
| `main/config.h` | `G_MODERATE` / `G_SEVERE` / `G_CRITICAL` |
| `pathwatch/lib/data/enums.dart` | `AnomalySeverity.fromVerticalAccelG` |
| `.../functions/device-ingest/index.ts` | `severityFromG` |

A Dart test pins the app's copy. Nothing pins the firmware's — that is on you.

---

## Not verified

This firmware has **never been compiled or flashed**. There is no Arduino
toolchain on the laptop it was written on, so it has had review and a brace
check and nothing more. Expect to fix something on first compile; the likely
candidates are library version differences in the ESP32 BLE API and
`analogSetPinAttenuation` naming between core 2.x and 3.x.
