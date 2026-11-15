/*
 * PathWatch — test 2 of 6: MPU-6050 read + calibration
 *
 * Talks to the MPU-6050 over raw I2C rather than through a driver library.
 * That is deliberate: this project depends on the DLPF setting and the
 * accelerometer range, and going direct keeps both visible instead of buried
 * in somebody else's defaults.
 *
 * What it does
 *   1. Verifies WHO_AM_I
 *   2. Configures ±4g range and a 44 Hz digital low-pass filter
 *   3. Runs a 3-second calibration with the unit held STILL
 *   4. Streams vertical acceleration with gravity removed
 *
 * Use it to find your own thresholds: mount the unit, ride over a defect you
 * judge "severe", and read the peak. The reference bands in the app are a
 * starting point, not a result.
 *
 * Wiring: as test_i2c_scan.
 */

#include <Wire.h>

static const int  PIN_SDA = 21;
static const int  PIN_SCL = 22;
static const uint8_t MPU_ADDR = 0x68;

// MPU-6050 registers
static const uint8_t REG_SMPLRT_DIV   = 0x19;
static const uint8_t REG_CONFIG       = 0x1A;
static const uint8_t REG_ACCEL_CONFIG = 0x1C;
static const uint8_t REG_ACCEL_XOUT_H = 0x3B;
static const uint8_t REG_PWR_MGMT_1   = 0x6B;
static const uint8_t REG_WHO_AM_I     = 0x75;

// ±4g full scale -> 8192 LSB per g.
static const float ACCEL_LSB_PER_G = 8192.0f;

float gravityBaseline = 1.0f;   // measured magnitude at rest, in g

static void writeReg(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

static uint8_t readReg(uint8_t reg) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom((int)MPU_ADDR, 1);
  return Wire.available() ? Wire.read() : 0xFF;
}

static bool readAccel(float &gx, float &gy, float &gz) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(REG_ACCEL_XOUT_H);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)MPU_ADDR, 6) != 6) return false;

  /*
   * Read into a buffer BEFORE combining. `(Wire.read() << 8) | Wire.read()`
   * is broken: the operands of `|` are unsequenced in C++, so the compiler
   * may call the right-hand read() first — GCC on xtensa generally does —
   * which swaps every sample's high and low byte and yields noise.
   */
  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();
  int16_t rx = (int16_t)((b[0] << 8) | b[1]);
  int16_t ry = (int16_t)((b[2] << 8) | b[3]);
  int16_t rz = (int16_t)((b[4] << 8) | b[5]);

  gx = rx / ACCEL_LSB_PER_G;
  gy = ry / ACCEL_LSB_PER_G;
  gz = rz / ACCEL_LSB_PER_G;
  return true;
}

static void calibrate() {
  Serial.println(F("Calibrating — hold the unit STILL for 3 seconds..."));
  delay(500);

  double sum = 0;
  int samples = 0;
  unsigned long until = millis() + 3000;

  while (millis() < until) {
    float gx, gy, gz;
    if (readAccel(gx, gy, gz)) {
      sum += sqrt(gx * gx + gy * gy + gz * gz);
      samples++;
    }
    delay(5);
  }

  if (samples > 0) gravityBaseline = sum / samples;
  Serial.printf("Baseline magnitude: %.4f g over %d samples\n",
                gravityBaseline, samples);

  // A healthy board at rest reads very close to 1g in total magnitude.
  if (fabs(gravityBaseline - 1.0f) > 0.15f) {
    Serial.println(F("WARNING: baseline is far from 1.000 g."));
    Serial.println(F("Either the unit was moving, or the range setting is wrong."));
  }
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);

  Serial.println();
  Serial.println(F("PathWatch MPU-6050 test"));

  uint8_t who = readReg(REG_WHO_AM_I);
  Serial.printf("WHO_AM_I = 0x%02X (expect 0x68, some clones report 0x70/0x72)\n", who);
  if (who == 0xFF) {
    Serial.println(F("No response. Run test_i2c_scan first."));
    while (true) delay(1000);
  }

  writeReg(REG_PWR_MGMT_1, 0x00);   // wake from sleep
  delay(100);
  writeReg(REG_PWR_MGMT_1, 0x01);   // clock from gyro X — steadier than internal RC
  writeReg(REG_CONFIG, 0x03);       // DLPF 44 Hz: keeps road impacts, drops engine buzz
  writeReg(REG_ACCEL_CONFIG, 0x08); // ±4g — a hard pothole hit exceeds ±2g
  writeReg(REG_SMPLRT_DIV, 0x04);   // 1 kHz / (1+4) = 200 Hz
  delay(100);

  calibrate();
  Serial.println(F("vert_g = magnitude - baseline. Tap the board to see peaks."));
  Serial.println(F("peak_g,severity"));
}

void loop() {
  static float windowPeak = 0;
  static unsigned long windowStart = 0;

  float gx, gy, gz;
  if (!readAccel(gx, gy, gz)) return;

  float magnitude = sqrt(gx * gx + gy * gy + gz * gz);
  float vertical = fabs(magnitude - gravityBaseline);
  if (vertical > windowPeak) windowPeak = vertical;

  // Report the peak of each 200 ms window, matching sample_window_ms in the
  // app's schema.
  if (millis() - windowStart >= 200) {
    if (windowPeak >= 0.20f) {
      const char *severity = windowPeak >= 1.60f ? "critical"
                           : windowPeak >= 1.00f ? "severe"
                           : windowPeak >= 0.60f ? "moderate"
                                                 : "low";
      Serial.printf("%.3f,%s\n", windowPeak, severity);
    }
    windowPeak = 0;
    windowStart = millis();
  }

  delay(5);  // ~200 Hz
}
