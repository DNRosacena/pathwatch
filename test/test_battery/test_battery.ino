/*
 * PathWatch — test 5 of 6: battery sense
 *
 * Wiring — a 2:1 divider keeps a 4.2V cell inside the ESP32's 3.3V ADC range:
 *
 *   LiPo + ──[ 100 kΩ ]──┬──[ 100 kΩ ]── GND
 *                        └── GPIO 34
 *
 * GPIO 34 is input-only, which is exactly what you want for a sense line —
 * it cannot be driven high by accident.
 *
 * ⚠️ The ESP32's ADC is not linear near its rails and varies between chips.
 * Calibrate: measure the real cell voltage with a multimeter, then adjust
 * CALIBRATION_FACTOR until this sketch agrees.
 */

static const int   PIN_BATTERY   = 34;
static const float DIVIDER_RATIO = 2.0f;    // two equal resistors
static const float ADC_REF_V     = 3.3f;
static const int   ADC_MAX       = 4095;    // 12-bit
static float CALIBRATION_FACTOR  = 1.0f;    // tune against a multimeter

// A single LiPo cell: ~4.2V full, ~3.3V empty.
static const int MV_FULL  = 4200;
static const int MV_EMPTY = 3300;

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  analogReadResolution(12);
  // 11 dB attenuation gives roughly 0–3.3V of usable range.
  analogSetPinAttenuation(PIN_BATTERY, ADC_11db);

  Serial.println();
  Serial.println(F("PathWatch battery sense test — GPIO 34"));
  Serial.println(F("Compare against a multimeter and tune CALIBRATION_FACTOR."));
  Serial.println();
}

void loop() {
  // Average many samples: a single ADC read on the ESP32 is noisy enough to
  // swing the result by tens of millivolts.
  uint32_t total = 0;
  const int SAMPLES = 64;
  for (int i = 0; i < SAMPLES; i++) {
    total += analogRead(PIN_BATTERY);
    delayMicroseconds(200);
  }
  float raw = (float)total / SAMPLES;

  float pinVolts = (raw / ADC_MAX) * ADC_REF_V;
  float cellVolts = pinVolts * DIVIDER_RATIO * CALIBRATION_FACTOR;
  int millivolts = (int)(cellVolts * 1000.0f);

  int percent = (int)(((float)(millivolts - MV_EMPTY) /
                       (float)(MV_FULL - MV_EMPTY)) * 100.0f);
  percent = constrain(percent, 0, 100);

  Serial.printf("raw:%.0f  pin:%.3fV  cell:%.3fV  %d mV  ~%d%%\n",
                raw, pinVolts, cellVolts, millivolts, percent);

  if (millivolts < 3400) Serial.println(F("  LOW — charge before a field run."));
  delay(1000);
}
