#pragma once
#include <Wire.h>
#include <Preferences.h>
#include "config.h"

/*
 * MPU-6050, driven over raw I2C rather than through a driver library.
 *
 * Deliberate: this project's results depend on the DLPF cut-off and the
 * accelerometer range, and going direct keeps both visible in the code
 * instead of buried in somebody else's defaults.
 */
class Imu {
 public:
  bool begin() {
    Wire.begin(PIN_SDA, PIN_SCL);
    Wire.setClock(400000);

    /*
     * Find the chip at either address. AD0 low = 0x68, high = 0x69. The PCB
     * leaves AD0 unconnected; GY-521 modules pull it low on-board (so 0x68),
     * but a bare chip or another breakout may float it high. Probing both
     * means the board does not have to get this right.
     */
    addr_ = 0;
    for (uint8_t a : {(uint8_t)0x68, (uint8_t)0x69}) {
      Wire.beginTransmission(a);
      if (Wire.endTransmission() == 0) { addr_ = a; break; }
    }
    if (addr_ == 0) return false;

    uint8_t who = readReg(0x75);
    // Genuine parts report 0x68; common clones report 0x70 or 0x72.
    if (who == 0xFF || who == 0x00) return false;

    configure();

    /*
     * Read the range back and trust the CHIP, not the write.
     *
     * Several MPU-6050 clones silently ignore ACCEL_CONFIG and stay at ±2g.
     * Assuming ±4g then divides every sample by half the right scale, so a
     * resting board reads ~2g instead of ~1g — which shows up as a constant
     * ~1.1g offset above the noise floor and a detection every cooldown
     * period, forever.
     */
    const uint8_t afsSel = (readReg(0x1C) >> 3) & 0x03;
    switch (afsSel) {
      case 0: lsbPerG_ = 16384.0f; break;  // ±2g
      case 1: lsbPerG_ = 8192.0f;  break;  // ±4g
      case 2: lsbPerG_ = 4096.0f;  break;  // ±8g
      default: lsbPerG_ = 2048.0f;         // ±16g
    }
    rangeG_ = 2 << afsSel;

    loadCalibration();
    return true;
  }

  uint8_t address() const { return addr_; }

  /// Times the chip was found reset (asleep, reading zeros) and re-woken.
  uint32_t resets() const { return resets_; }

  /// Vertical acceleration in g with gravity removed, or NAN on a bus error.
  float readVerticalG() {
    Wire.beginTransmission(addr_);
    Wire.write(0x3B);
    if (Wire.endTransmission(false) != 0) return NAN;
    if (Wire.requestFrom(addr_, 6) != 6) return NAN;

  /*
   * Read 6 bytes into a buffer BEFORE combining them.
   *
   * The obvious `(Wire.read() << 8) | Wire.read()` is broken: the operands of
   * `|` are unsequenced in C++, so the compiler may call the right-hand
   * read() first. GCC on xtensa generally does, which silently swaps the high
   * and low byte of every sample and turns the readings into noise.
   */
    uint8_t b[6];
    for (int i = 0; i < 6; i++) b[i] = Wire.read();
    int16_t rx = (int16_t)((b[0] << 8) | b[1]);
    int16_t ry = (int16_t)((b[2] << 8) | b[3]);
    int16_t rz = (int16_t)((b[4] << 8) | b[5]);

    // All three axes exactly zero is not a reading: gravity alone puts ~1g on
    // some axis. It is a chip that reset (a supply dip) and came back up in
    // its power-on SLEEP state. Without this the unit reports a phantom
    // ~1g "moderate" detection every cooldown, forever.
    if (rx == 0 && ry == 0 && rz == 0) { zeroSamples_++; recover(); return NAN; }
    goodSamples_++;

    float gx = rx / lsbPerG_, gy = ry / lsbPerG_, gz = rz / lsbPerG_;

    // Magnitude minus the at-rest baseline. Using total magnitude rather than
    // the Z axis alone means the unit does not have to be mounted perfectly
    // level — any fixed orientation calibrates out.
    float magnitude = sqrtf(gx * gx + gy * gy + gz * gz);
    return fabsf(magnitude - baseline_);
  }

  /// Hold the unit still. Stores the result in NVS so it survives a reboot.
  bool calibrate(uint32_t durationMs = 3000) {
    // A chip that reset since begin() is asleep and would "calibrate" to 0g.
    if (readReg(0x6B) & 0x40) recover();
    double sum = 0;
    int samples = 0;
    uint32_t until = millis() + durationMs;

    while (millis() < until) {
      Wire.beginTransmission(addr_);
      Wire.write(0x3B);
      if (Wire.endTransmission(false) == 0 && Wire.requestFrom(addr_, 6) == 6) {
        uint8_t b[6];
        for (int i = 0; i < 6; i++) b[i] = Wire.read();
        int16_t rx = (int16_t)((b[0] << 8) | b[1]);
        int16_t ry = (int16_t)((b[2] << 8) | b[3]);
        int16_t rz = (int16_t)((b[4] << 8) | b[5]);
        if (rx == 0 && ry == 0 && rz == 0) { recover(); delay(5); continue; }
        sum += sqrt(powf(rx / lsbPerG_, 2) + powf(ry / lsbPerG_, 2) +
                    powf(rz / lsbPerG_, 2));
        samples++;
      }
      delay(5);
    }
    lastSamples_ = samples;
    lastMeasured_ = samples > 0 ? (float)(sum / samples) : 0.0f;

    if (samples < 50) {
      lastError_ = "too few I2C reads succeeded — bus or wiring fault";
      return false;
    }

    // A still board reads very close to 1g in total magnitude.
    if (fabsf(lastMeasured_ - 1.0f) > 0.25f) {
      // Near 2g almost always means the ±4g range write did not take, so the
      // readings are being divided by half the correct scale factor.
      lastError_ = (lastMeasured_ > 1.6f && lastMeasured_ < 2.4f)
          ? "reads ~2g at rest: ACCEL_CONFIG did not take, still at +/-2g scale"
          : (lastMeasured_ < 0.2f
                 ? "reads ~0g: sensor asleep or returning zeros"
                 : "magnitude far from 1g — unit was moving");
      return false;
    }

    lastError_ = nullptr;
    baseline_ = lastMeasured_;
    Preferences p;
    p.begin("pathwatch", false);
    p.putFloat("calib_g", baseline_);
    p.end();
    return true;
  }

  float baseline() const { return baseline_; }

  // Populated by calibrate() so the caller can report what actually happened.
  const char *lastError() const { return lastError_; }
  float lastMeasured() const { return lastMeasured_; }
  int   lastSamples() const { return lastSamples_; }

  /// Reads ACCEL_CONFIG back. Writing a register is not proof it took —
  /// some clones silently ignore it, which is exactly the ~2g failure above.
  uint8_t accelConfig() { return readReg(0x1C); }

  /// Full-scale range the chip actually reports, in g (2, 4, 8 or 16).
  int rangeG() const { return rangeG_; }
  float lsbPerG() const { return lsbPerG_; }

 private:
  float baseline_ = 1.0f;
  /// Derived from the range the chip actually reports, never assumed.
  float lsbPerG_ = 8192.0f;
  int   rangeG_ = 4;
  const char *lastError_ = nullptr;
  uint32_t resets_ = 0, lastRecoverMs_ = 0;
  uint32_t goodSamples_ = 0, zeroSamples_ = 0;   // between recoveries
  bool useInternalClock_ = false;

  /// Wake and configure. Shared by begin() and recover().
  void configure() {
    // Full chip reset, then reset the accel/gyro/temp signal paths. Clears a
    // sensor core that came up wedged; harmless on a healthy chip.
    writeReg(0x6B, 0x80);  // DEVICE_RESET
    delay(100);
    writeReg(0x68, 0x07);  // SIGNAL_PATH_RESET: gyro, accel, temp
    delay(100);
    writeReg(0x6B, 0x00);  // wake
    delay(100);
    // Clock from gyro X is steadier than the internal RC — but a chip whose
    // gyro is dead never ticks on it and freezes every data register at 0.
    // recover() falls back to the internal oscillator if that happens.
    writeReg(0x6B, useInternalClock_ ? 0x00 : 0x01);
    writeReg(0x1A, 0x03);  // DLPF 44 Hz: keeps impacts, drops engine buzz
    writeReg(0x1C, 0x08);  // request ±4g — a hard hit exceeds ±2g and clips
    writeReg(0x19, 0x04);  // 1 kHz / 5 = 200 Hz
    delay(50);
  }

  /// Re-wake a chip that reset. Rate-limited: configure() blocks ~150 ms,
  /// and a supply that keeps dipping must not stall the sampler every loop.
  void recover() {
    if (lastRecoverMs_ && millis() - lastRecoverMs_ < 1000) return;
    lastRecoverMs_ = millis();
    resets_++;
    // PWR_MGMT_1 bit 6 (0x40) set = it really reset and is asleep (a supply
    // dip). Anything else = awake but returning zeros (dead sensor core, as
    // the first GY-521 on the v2 PCB did).
    const uint8_t pwr = readReg(0x6B);
    Serial.printf("[imu] reading zeros (PWR1=0x%02X, %s clock); re-initialised (#%lu, "
                  "%lu good samples since last)\n",
                  pwr, useInternalClock_ ? "internal" : "gyro",
                  (unsigned long)resets_, (unsigned long)goodSamples_);
    // Nothing good since the last attempt: try the other clock source.
    if (goodSamples_ == 0) useInternalClock_ = !useInternalClock_;
    goodSamples_ = zeroSamples_ = 0;
    configure();
  }
  float lastMeasured_ = 0.0f;
  int   lastSamples_ = 0;
  uint8_t addr_ = 0x68;   // set by begin(): 0x68 or 0x69

  void loadCalibration() {
    Preferences p;
    p.begin("pathwatch", true);
    baseline_ = p.getFloat("calib_g", 1.0f);
    p.end();
  }

  void writeReg(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(addr_);
    Wire.write(reg);
    Wire.write(value);
    Wire.endTransmission();
  }

  uint8_t readReg(uint8_t reg) {
    Wire.beginTransmission(addr_);
    Wire.write(reg);
    Wire.endTransmission(false);
    Wire.requestFrom(addr_, 1);
    return Wire.available() ? Wire.read() : 0xFF;
  }
};
