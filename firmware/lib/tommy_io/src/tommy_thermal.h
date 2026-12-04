// tommy_thermal.h - overheating protection for the Tommy enclosure (pure logic, no Arduino
// calls, so it is tested on a PC: test/thermal_test.cpp).
//
// Input: the DHT22 air temperature inside the case, every ~2.5 s, or "no reading".
// Output: a level, whether the fan runs, and how much of the light brightness is allowed.
//
// Three layers, as in the HNK relay builds:
//   1. EMA smoothing      - one noisy DHT22 reading cannot change anything
//   2. hysteresis         - every "on" threshold has a lower "off" threshold
//   3. confirm delay      - the smoothed value must stay past a threshold for confirmMs
// Fail-safe: if the sensor gives no valid reading for sensorTimeoutMs, the fan runs and the
// level is SENSOR_FAIL (the screen board then sends an email alert).
#pragma once
#include <stdint.h>

namespace tommy {

enum ThermLevel : uint8_t { TH_OK = 0, TH_WARM = 1, TH_HOT = 2, TH_CRIT = 3, TH_SENSOR_FAIL = 4 };

struct ThermalCfg {
  float fanOnC = 35.0f, fanOffC = 32.0f;    // WARM: fan on
  float hotC = 45.0f, hotClearC = 42.0f;    // HOT: fan on, light at half brightness, email
  float critC = 55.0f, critClearC = 50.0f;  // CRITICAL: light panel off, email
  float emaAlpha = 0.3f;                    // weight of each new reading
  uint32_t confirmMs = 10000;               // a level must hold this long before it changes
  uint32_t sensorTimeoutMs = 30000;         // no valid reading this long = SENSOR_FAIL
};

class Thermal {
 public:
  explicit Thermal(const ThermalCfg& c = ThermalCfg()) : cfg_(c) {}

  // Call with every reading attempt. valid=false when the DHT22 read failed (NaN).
  void update(bool valid, float tempC, uint32_t nowMs) {
    if (!started_) { started_ = true; lastValidMs_ = nowMs; pendingSince_ = nowMs; }
    if (valid && tempC > -40.0f && tempC < 125.0f) {
      ema_ = haveEma_ ? ema_ + cfg_.emaAlpha * (tempC - ema_) : tempC;
      haveEma_ = true;
      lastValidMs_ = nowMs;
    }
    if (!haveEma_ || nowMs - lastValidMs_ >= cfg_.sensorTimeoutMs) {
      // only "no sensor at all" waits for the timeout; then it is immediate (fail-safe)
      if (nowMs - lastValidMs_ >= cfg_.sensorTimeoutMs && level_ != TH_SENSOR_FAIL) {
        // keep whatever protection was active: never more than half brightness without a sensor
        failCapPct_ = level_ == TH_CRIT ? 0 : 50;
        failFrom_ = level_;
        level_ = TH_SENSOR_FAIL; pending_ = TH_SENSOR_FAIL;
      }
      return;
    }
    // back from a sensor failure: resume from the level before it, so its hysteresis still applies
    if (level_ == TH_SENSOR_FAIL) { level_ = target(failFrom_); pending_ = level_; pendingSince_ = nowMs; return; }

    ThermLevel want = target(level_);
    if (want == level_) { pending_ = level_; pendingSince_ = nowMs; return; }
    if (want != pending_) { pending_ = want; pendingSince_ = nowMs; }
    // Going UP to CRITICAL is not delayed by the full confirm time: half of it is enough.
    uint32_t need = (want == TH_CRIT) ? cfg_.confirmMs / 2 : cfg_.confirmMs;
    if (nowMs - pendingSince_ >= need) level_ = want;
  }

  ThermLevel level() const { return level_; }
  // The fan starts as soon as the smoothed temperature points above OK (no confirm delay),
  // runs before the first reading, and in every level except OK.
  bool fanOn() const { return !haveEma_ || level_ != TH_OK || pending_ != TH_OK; }
  // Percent of the user's light brightness that is allowed at this level.
  uint8_t brightnessPct() const {
    switch (level_) { case TH_HOT: return 50; case TH_CRIT: return 0; case TH_SENSOR_FAIL: return failCapPct_; default: return 100; }
  }
  bool haveReading() const { return haveEma_; }
  float smoothedC() const { return ema_; }

 private:
  // The level the smoothed temperature points to, given the current level (hysteresis).
  ThermLevel target(ThermLevel from) const {
    float t = ema_;
    if (t >= cfg_.critC) return TH_CRIT;
    if (from == TH_CRIT && t > cfg_.critClearC) return TH_CRIT;
    if (t >= cfg_.hotC) return TH_HOT;
    if ((from == TH_HOT || from == TH_CRIT) && t > cfg_.hotClearC) return TH_HOT;
    if (t >= cfg_.fanOnC) return TH_WARM;
    if (from != TH_OK && from != TH_SENSOR_FAIL && t > cfg_.fanOffC) return TH_WARM;
    return TH_OK;
  }

  ThermalCfg cfg_;
  bool started_ = false, haveEma_ = false;
  float ema_ = 0;
  uint32_t lastValidMs_ = 0, pendingSince_ = 0;
  ThermLevel level_ = TH_OK, pending_ = TH_OK;
  uint8_t failCapPct_ = 50;
  ThermLevel failFrom_ = TH_OK;
};

inline const char* thermName(ThermLevel l) {
  switch (l) { case TH_OK: return "ok"; case TH_WARM: return "warm"; case TH_HOT: return "hot";
    case TH_CRIT: return "critical"; default: return "sensor_fail"; }
}

}  // namespace tommy
