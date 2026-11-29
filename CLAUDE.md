# PathWatch firmware — context for Claude Code

Read this before changing anything. It is the story of what this repo is,
how it is built and shipped, and the rules that keep it working.

## What PathWatch is

BSECE coursework (group of five). A unit bolted to a vehicle detects road
anomalies (potholes, bumps), stamps each with GPS position and time, stores
it in flash, and hands it to a phone over BLE. The phone app (Flutter,
**separate repo, not here**) uploads to Supabase and draws a map.

```
MPU-6050 (200 Hz) ─┐
                   ├─> ESP32: peak detector ─> LittleFS buffer ─> BLE ─> phone app ─> Supabase ─> map
Adafruit GPS (5 Hz)┘          (gates: fix, speed, HDOP, cooldown)      (ACK frees records)
```

The app, the Supabase schema/edge functions, and `docs/device-protocol.md`
live in the app repo. You cannot see them. Anything that crosses the wire
(BLE UUIDs, JSON field names, severity cut-offs) must stay compatible with
them, so **do not rename or reshape wire formats** unless the user says the
app side is being changed too.

## Who you are working with, and where

The user is at an event for two days with **no laptop**: a phone/tablet, the
hardware on a breadboard, and this cloud session. That shapes everything:

- You cannot see the board. The user pastes what the BLE terminal shows.
- You cannot flash it. Your output is a **push**; GitHub Actions builds it;
  the user downloads `main.ino.bin` and installs it over WiFi.
- Keep replies short and lead with the result. Phone screens are small.
- A broken build costs the user a round trip they may not be able to fix.
  Make small, careful changes and say exactly what to test afterwards.

## The ship loop (how a change reaches the board)

1. You edit, commit, push (any branch is fine).
2. `.github/workflows/firmware.yml` compiles `main/` with arduino-cli and
   replaces the **`firmware-latest`** release with the new `main.ino.bin`.
   Title shows `Firmware <version> (<branch> @ <sha>)`. Takes ~2–4 min.
   Release page: https://github.com/DNRosacena/pathwatch/releases/tag/firmware-latest
3. User sends `u` in the BLE terminal, joins WiFi `PathWatch-<last 6 of
   UID>` (password = full UID, e.g. `PW-A4121C077000`), opens
   `http://192.168.4.1/`, uploads `main.ino.bin`. Recovery when BLE is
   unreachable: EN, then BOOT within 3 s → setup portal → **Firmware update**
   link (`/update`).
4. Unit verifies, reboots, user sends `s` to confirm the new build time.

After pushing, check the run with `gh run list` / `gh run view` if `gh` is
available, and tell the user when the release is ready. If the build fails,
fix it before telling them anything else.

### Rules for every change

- **Bump `FIRMWARE_VERSION`** in `main/config.h` (0.2.0 → 0.2.1 …) so the
  user can tell builds apart.
- **Always the `min_spiffs` partition scheme.** FQBN:
  `esp32:esp32:esp32:PartitionScheme=min_spiffs`. The default scheme's 1.3 MB
  app slot cannot hold BLE + WiFi; Huge APP has no OTA slot. The build is
  **~1.958 MB of 1.966 MB (99%) since WiFi upload went on in 0.3.0 — about
  7.5 KB left (0.3.11).** Report the size after every build. Do not add libraries; if
  something must grow, say so and propose what to cut first.
- **Never break the update path.** `main/ota_update.h`, the `u` command, the
  BOOT window early in `setup()`, and `fatal()` keeping BLE alive are the
  user's only way back from a bad build. Any build that removes or breaks
  them strands the unit until they are home with a laptop.
- Pinned toolchain: ESP32 core **3.3.12**, U8g2 **2.36.19**, Adafruit GPS
  Library **1.9.0**. Do not upgrade during the event.
- `main/secrets.h` is gitignored and must never be committed.
- Do not touch `enclosure/` (OpenSCAD case, finished and verified) unless
  asked.

## Hardware (breadboard, since the PCB is being redone)

| Part | ESP32 pins / notes |
|---|---|
| MPU-6050 | SDA **21**, SCL **22**, 3.3 V. AD0 is **not** connected on the PCB; firmware probes 0x68 then 0x69 (boot log prints which). Clones report WHO_AM_I 0x70/0x72 |
| OLED 128×64, **SH1106** (since 0.3.3; was driven as SSD1306, which cut 2 px left and left garbage right) | same I2C bus, 0x3C/0x3D. U8g2 `U8G2_SH1106_128X64_NONAME_F_HW_I2C` (`OLED_SH1106` in config.h). Module pin order is VCC-GND. `o` flips it 180° (saved in NVS) |
| Adafruit Ultimate GPS (MTK3339) | GPS TX → **16**, GPS RX ← **17**, **VIN on 3.3 V** (VIN takes 3–5 V; its 3V3 pin is an output) |
| LEDs | red **25**, yellow **26**, green **27**, active high |
| Buzzer | **14**, TMB12A05 active 5 V buzzer wired straight to the pin (no transistor — over its rating at 3.3 V). Since 0.3.6 `buzzer.h` plays short beeps only, each on-step clamped to 250 ms; `m` mutes (saved in NVS) |
| Battery sense | GPIO **34**, NOT wired yet → firmware reports "no batt sense" |
| BOOT button | GPIO 0 — pressed within 3 s **after** power-up opens the WiFi setup portal, whose page links to the firmware update page (`/update`) |

Power on the real unit: 2× 14500 Li-ion in series → switch → LM2596 buck set
to 5.0 V → ESP32 VIN. On the bench it is just USB.

## Firmware map (`main/`)

| File | Role |
|---|---|
| `main.ino` | setup/loop, status LEDs, command handler, `fatal()`, `startBle()` |
| `config.h` | **every tunable lives here**: pins, thresholds, UUIDs, version |
| `imu.h` | MPU-6050 over raw I2C (no library, deliberately): 200 Hz, DLPF 44 Hz, ±4 g. Vertical g = \|accel\| − calibrated baseline, so mounting orientation calibrates out. Baseline in NVS. Since 0.3.7: an all-zero sample (chip reset, or dead sensor core) is dropped as NAN and the chip re-initialised (DEVICE_RESET + signal-path reset, alternating gyro/internal clock), max once per second; counted in `s` as "IMU resets since boot" |
| `gps_unit.h` | Adafruit GPS: 5 Hz RMC+GGA (GGA carries HDOP; MTK can't do GGA at 10 Hz). Also owns wall-clock time — no RTC, so time comes from the fix or the phone's `TIME:` |
| `detection.h` | `Detection` + `Detector`. 200 ms windows, peak > 0.35 g noise floor, then gates. Severity: ≥0.60 moderate, ≥1.00 severe, ≥1.60 critical. Heuristic confidence |
| `buffer_store.h` | LittleFS NDJSON at `/buffer.ndjson`, cap **300** (128 KB FS). Records freed only on ACK; rewrite-and-rename on drop |
| `ble_link.h` | Data service the app uses. Streams buffer as chunked NDJSON, `{"end":true,"count":N}`, frees on `ACK:N`. Live push when app sends `LIVE:1`. Since 0.3.4 records each disconnect's HCI reason (0x08 link lost, 0x13 phone ended it, 0x16 unit ended it…), shown in `s` |
| `ble_console.h` | Nordic UART terminal (for "Serial Bluetooth Terminal"). `LOGF()` writes to USB serial **and** BLE |
| `display.h` | OLED: inverted status bar, big speed + READY/SLOW/NO FIX, unsent count, bottom ticker paging last detection ↔ UID every 4 s; inverted full-screen detection flash. 2 Hz cap (a full redraw costs ~23 ms of sampling) — hence paging, never smooth scrolling |
| `ota_update.h` | WiFi update page (SoftAP + captive DNS + `Update`). Refuses merged/bootloader/partition images |
| `provisioning.h`, `uploader.h` | Direct WiFi→Supabase upload (`device-ingest`), **on since 0.3.0**. Credentials (SSID, password, project ref, ingest token) live in NVS, set via the setup portal. Uploads only while no phone is connected over BLE |

`test/` holds standalone diagnostic sketches (i2c scan, mpu6050, gps, oled,
ble, battery). They do **not** contain the update page — never tell the user
to OTA one of them, it would strand the unit.

### Detection gates, in order (and the counters `s` prints)

1. peak ≥ `NOISE_FLOOR_G` (0.35 g)
2. ≥ `DETECTION_COOLDOWN_MS` (1200) since last — **load-bearing**: server
   dedupe key is `<uid>:<epoch_seconds>`; two in one second lose one
3. GPS fix and epoch ≠ 0 → else "Skipped - no fix"
4. speed ≥ `activeMinSpeedKph` → else "too slow"
5. HDOP ≤ 3.0 → else "poor hdop"

`MIN_SPEED_KPH` is **6** in source (lowered from 10 in 0.3.12 at the user's
request: the demo vehicle is a bicycle, handlebar-mounted). Keep it at 6
unless the user asks. Bench testing uses the
runtime **`b`** command: it prompts for a number on the next line and sets
`activeMinSpeedKph` to it (0 = bench) until changed or power-cycled
(deliberately never saved). The BLE console passes CR/LF through since
0.3.13 so the prompt can see the end of the number; `handleCommand` drops
them for every other command. Never "fix" a bench problem
by lowering `MIN_SPEED_KPH` in source.

### Wire formats (must match the app)

- Service `7a1f0000-5b1e-4c6a-9b2e-0c1a2b3c4d5e`; chars DATA `…0001`
  (notify), CONTROL `…0002` (write: `SYNC`, `ACK:<n>`, `CLEAR`,
  `TIME:<epoch>`, `LIVE:0|1`, and since 0.3.1 BLE provisioning:
  `NET_SSID:` `NET_PASS:` `NET_REF:` `NET_TOKEN:` then `NET_SAVE` → one
  `{"prov":"ok"|"saved"|"error",...}` line on DATA, then restart. Values are
  verbatim and never logged), STATUS `…0003` (read JSON:
  `uid, fw, pending, [battery_mv], calib_g, gps_fix`).
- Detection line: `{"t","lat","lon","g","kph","conf","severity","hdop","sample_window_ms"}`;
  live pushes add `"live":true`.
- Severity cut-offs are duplicated in the app (`AnomalySeverity`) and the
  Supabase `device-ingest` function. Change all three or none.
- Device name `PathWatch-<UID>`; UID is `PW-` + 12 hex from the chip MAC.

## Console commands (USB serial or BLE terminal, single letters)

| Key | Does |
|---|---|
| `s` | status: version + build time, UID, buffered, fix/sats/HDOP/speed, battery, skip counters, IMU resets, BLE drops + last reason |
| `c` | calibrate (unit flat and still, 3 s), saved to NVS |
| `b` | asks for the speed gate on the next line: `0` = bench mode (gate off, OLED shows `BENCH`), any other number = gate in km/h (max 60). Never saved. Since 0.3.13 |
| `x` | clear buffer |
| `g` | raw NMEA echo toggle |
| `u` | firmware update mode |
| `w` | open the WiFi setup portal (5 min) |
| `f` | forget stored WiFi credentials and token |
| `o` | flip the OLED 180° (saved) |
| `m` | mute / unmute the buzzer (saved) |

In a **fault** (no IMU, LittleFS won't mount) the unit does not trap
silently: BLE still comes up, the fault repeats every 5 s, and only `s` and
`u` work. Red LED blinks (400 ms = IMU, 150 ms = storage).

LEDs in normal running: all three on 0.3 s at boot (lamp test); green =
GPS fix; yellow = phone connected; red 80 ms flash = detection recorded;
yellow fast blink = update mode.

## The event's goal: prove it performs as designed

Bench sequence the user is following:

1. Power on → lamp test; OLED shows UID. Fault? → `s` explains it.
2. BLE terminal → `s` (version 0.2.x, buffered 0).
3. Near a window/outside → green LED, `s` shows `fix yes` (first fix 30–60 s).
4. `c` with the unit still.
5. `b`, then `0` → bench mode.
6. Firm tap → red flash, `buffered` rises.
7. Disconnect terminal (**one BLE connection at a time**), sync from the
   PathWatch app → yellow LED, buffer drains, points appear on the map.
8. Power-cycle → `s` no longer says BENCH MODE.

When something fails, diagnose from what the user pastes. Common causes:
no fix indoors (most "nothing records" reports), loose I2C jumpers (fault
mode), OLED VCC/GND swapped, GPS TX/RX crossed (`g` shows nothing),
terminal still connected so the app cannot see the unit.

## Known history worth knowing

- The etched PCB had errors (D21 to the IMU's XDA, OLED VCC on ground,
  GPS VIN fed from the 3.3 V rail); a new board is being made. Treat
  hardware weirdness as wiring first.
- Changing partition scheme reformats the buffer; only possible over USB.
