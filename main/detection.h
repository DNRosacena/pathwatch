#pragma once
#include <Arduino.h>
#include "config.h"

/// One detected road-surface anomaly, in the shape the wire format expects.
struct Detection {
  long   epoch;        // seconds, UTC
  double lat;
  double lon;
  float  peakG;
  float  speedKph;
  float  hdop;
  uint16_t windowMs;

  const char *severity() const {
    if (peakG >= G_CRITICAL) return "critical";
    if (peakG >= G_SEVERE)   return "severe";
    if (peakG >= G_MODERATE) return "moderate";
    return "low";
  }

  /*
   * Confidence, 0..1.
   *
   * Honest about what it is: a heuristic, not a trained classifier. It rises
   * with impact strength and falls with poor GPS geometry, because a strong
   * reading at an uncertain position is still a weak report. Stored raw so the
   * research can re-derive something better later.
   */
  float confidence() const {
    float strength = constrain((peakG - NOISE_FLOOR_G) / 1.5f, 0.0f, 1.0f);
    float geometry = constrain(1.0f - (hdop - 1.0f) / 4.0f, 0.3f, 1.0f);
    return constrain(0.45f + strength * 0.45f * geometry, 0.0f, 0.98f);
  }

  /// One NDJSON line, matching docs/device-protocol.md §3.4.
  /// Short keys on purpose: every byte costs a BLE packet.
  size_t toJson(char *out, size_t size) const {
    return snprintf(out, size,
                    "{\"t\":%ld,\"lat\":%.6f,\"lon\":%.6f,\"g\":%.3f,"
                    "\"kph\":%.1f,\"conf\":%.2f,\"severity\":\"%s\","
                    "\"hdop\":%.2f,\"sample_window_ms\":%u}",
                    epoch, lat, lon, peakG, speedKph, confidence(),
                    severity(), hdop, windowMs);
  }
};

/*
 * Peak detector.
 *
 * Accumulates the largest vertical acceleration seen in each window and emits
 * a detection when that peak clears the noise floor — provided the vehicle is
 * actually moving, the fix is good enough to place it, and enough time has
 * passed since the last one.
 *
 * That last condition is not just debouncing. The server dedupe key is
 * <uid>:<epoch_seconds>, so two detections within the same second silently
 * become one row.
 */
class Detector {
 public:
  void reset() {
    windowPeak_ = 0;
    windowStart_ = millis();
  }

  /// Feed one sample. Returns true when `out` has been filled.
  bool feed(float verticalG, bool hasFix, double lat, double lon,
            float speedKph, float hdop, long epoch, Detection &out) {
    if (!isnan(verticalG) && verticalG > windowPeak_) windowPeak_ = verticalG;

    if (millis() - windowStart_ < DETECTION_WINDOW_MS) return false;

    float peak = windowPeak_;
    windowPeak_ = 0;
    windowStart_ = millis();
    lastPeak_ = peak;

    if (peak < NOISE_FLOOR_G) return false;
    if (millis() - lastDetectionMs_ < DETECTION_COOLDOWN_MS) return false;

    // Everything below this point is a reason the reading is real but not
    // reportable. Counted separately so the serial log can explain itself.
    if (!hasFix)                   { skippedNoFix_++;  return false; }
    if (epoch == 0)                { skippedNoFix_++;  return false; }
    if (speedKph < activeMinSpeedKph)  { skippedSlow_++;   return false; }
    if (hdop > MAX_HDOP)           { skippedHdop_++;   return false; }

    out.epoch    = epoch;
    out.lat      = lat;
    out.lon      = lon;
    out.peakG    = peak;
    out.speedKph = speedKph;
    out.hdop     = hdop;
    out.windowMs = DETECTION_WINDOW_MS;

    lastDetectionMs_ = millis();
    return true;
  }

  float lastPeak() const { return lastPeak_; }
  uint32_t skippedNoFix() const { return skippedNoFix_; }
  uint32_t skippedSlow() const  { return skippedSlow_; }
  uint32_t skippedHdop() const  { return skippedHdop_; }

 private:
  float    windowPeak_ = 0;
  float    lastPeak_ = 0;
  uint32_t windowStart_ = 0;
  uint32_t lastDetectionMs_ = 0;
  uint32_t skippedNoFix_ = 0, skippedSlow_ = 0, skippedHdop_ = 0;
};
