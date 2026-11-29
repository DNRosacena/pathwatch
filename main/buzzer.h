#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

/*
 * Beeps on the PCB buzzer (TMB12A05, an ACTIVE magnetic buzzer: it has its
 * own oscillator, so the pin only switches it on and off — no PWM).
 *
 * It is wired straight from GPIO14 to GND with no transistor. That is outside
 * what the part and the pin are rated for: the buzzer wants 5 V at ~30 mA,
 * the pin gives 3.3 V and should source no more than ~20 mA. In practice it
 * sounds (quieter than rated) and the pin survives SHORT bursts, so:
 *   - every "on" step is clamped to BUZZER_MAX_ON_MS, and
 *   - every pattern is a few short beeps, never a held tone.
 * If a transistor is ever added (NPN, GPIO -> 1k -> base, buzzer between
 * 5 V and collector), nothing here needs to change: HIGH still means on.
 *
 * Non-blocking: play() queues a pattern and service() in loop() steps it, so
 * a detection beep never stalls the 200 Hz sampler. block() exists for the
 * places that are about to stop running loop() (fault, update mode).
 *
 * 'm' toggles mute; the choice is kept in NVS.
 */
static const uint16_t BUZZER_MAX_ON_MS = 250;

class Buzzer {
 public:
  void begin() {
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);
    Preferences p;
    if (p.begin("pathwatch", true)) {
      muted_ = p.getBool("buzz_mute", false);
      p.end();
    }
  }

  bool muted() const { return muted_; }
  void setMuted(bool m) {
    muted_ = m;
    if (m) stop();
    Preferences p;
    if (p.begin("pathwatch", false)) {
      p.putBool("buzz_mute", m);
      p.end();
    }
  }

  // ── The vocabulary. Kept short; see the header comment for why. ──────
  void ready()     { static const uint16_t s[] = {60};                 play(s, 1); }
  void gpsFix()    { static const uint16_t s[] = {60, 80, 60};         play(s, 3); }
  void gpsLost()   { static const uint16_t s[] = {200};                play(s, 1); }
  void update()    { static const uint16_t s[] = {250};                play(s, 1); }
  void fault()     { static const uint16_t s[] = {150, 120, 150, 120, 150}; play(s, 5); }
  void detection(const char *severity) {
    // One click for an ordinary bump, more for the ones worth stopping for.
    static const uint16_t one[]   = {40};
    static const uint16_t two[]   = {40, 70, 40};
    static const uint16_t three[] = {40, 70, 40, 70, 40};
    if      (!strcmp(severity, "critical")) play(three, 5);
    else if (!strcmp(severity, "severe"))   play(two, 3);
    else                                    play(one, 1);
  }

  /// steps: on, off, on, off, ... in ms. Replaces whatever was playing.
  void play(const uint16_t *steps, uint8_t n) {
    if (muted_ || n == 0) return;
    n_ = n > MAX_STEPS ? MAX_STEPS : n;
    for (uint8_t i = 0; i < n_; i++) {
      steps_[i] = (i % 2 == 0 && steps[i] > BUZZER_MAX_ON_MS) ? BUZZER_MAX_ON_MS
                                                               : steps[i];
    }
    i_ = 0;
    active_ = true;
    digitalWrite(PIN_BUZZER, HIGH);
    nextMs_ = millis() + steps_[0];
  }

  void service() {
    if (!active_ || (int32_t)(millis() - nextMs_) < 0) return;
    if (++i_ >= n_) { stop(); return; }
    digitalWrite(PIN_BUZZER, i_ % 2 == 0 ? HIGH : LOW);
    nextMs_ = millis() + steps_[i_];
  }

  /// Finish the current pattern before returning.
  void block() {
    while (active_) { service(); delay(1); }
  }

  void stop() {
    active_ = false;
    digitalWrite(PIN_BUZZER, LOW);
  }

 private:
  static const uint8_t MAX_STEPS = 9;
  uint16_t steps_[MAX_STEPS] = {0};
  uint8_t  n_ = 0, i_ = 0;
  uint32_t nextMs_ = 0;
  bool     active_ = false, muted_ = false;
};
