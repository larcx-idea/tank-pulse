#include "tp_core.h"

#include <algorithm>
#include <cstring>

namespace tp {

const char* sample_status_code(SampleStatus s) {
  switch (s) {
    case SampleStatus::Ok: return "reading";
    case SampleStatus::NoData: return "no_data";
    case SampleStatus::AdcError: return "adc_error";
    case SampleStatus::SupplyLow: return "supply_low";
    case SampleStatus::SupplyHigh: return "supply_high";
    case SampleStatus::Disconnected: return "disconnected";
    case SampleStatus::RailHigh: return "rail_high";
    case SampleStatus::BelowRange: return "below_range";
    case SampleStatus::AboveRange: return "above_range";
    case SampleStatus::Flatline: return "flatline";
  }
  return "unknown";
}

const char* sample_status_text(SampleStatus s) {
  switch (s) {
    case SampleStatus::Ok: return "sensor reading is in range";
    case SampleStatus::NoData: return "no sensor reading received yet";
    case SampleStatus::AdcError: return "the ADC board is not answering: check the I2C wiring";
    case SampleStatus::SupplyLow: return "the 5 V supply reads below 4.50 V: check the USB adapter and cable";
    case SampleStatus::SupplyHigh: return "the 5 V supply reads above 5.50 V: check the USB adapter";
    case SampleStatus::Disconnected:
      return "the sensor signal is near 0 V: sensor unplugged, a wire is broken, or the sensor is signalling a fault";
    case SampleStatus::RailHigh:
      return "the sensor signal is near the supply voltage: the sensor is signalling over-pressure or an internal "
             "fault, or a wire is shorted";
    case SampleStatus::BelowRange: return "pressure reads below -5 psi: sensor or calibration fault";
    case SampleStatus::AboveRange: return "pressure reads above the sensor's range: sensor fault or dangerous over-pressure";
    case SampleStatus::Flatline: return "the raw reading has not changed at all for 2 minutes: sensor or ADC stuck";
  }
  return "unknown sensor state";
}

Conversion convert(const RawSample& raw, const Calibration& cal) {
  Conversion c;
  if (!raw.adc_ok) {
    c.status = SampleStatus::AdcError;
    return c;
  }
  const double v_sig = raw.sig_counts * kAdcVoltsPerCount * kDividerGain;
  const double v_sup = raw.sup_counts * kAdcVoltsPerCount * kDividerGain;
  c.supply_v = v_sup;
  if (!(v_sup >= kSupplyMinV)) {
    c.status = SampleStatus::SupplyLow;
    return c;
  }
  if (v_sup > kSupplyMaxV) {
    c.status = SampleStatus::SupplyHigh;
    return c;
  }
  // Ratio of output to supply. In non-ratiometric mode the nominal 5.000 V is used.
  const double ratio = cal.ratiometric ? v_sig / v_sup : v_sig / 5.0;
  c.ratio = ratio;
  if (ratio < kRatioDisconnected) {
    c.status = SampleStatus::Disconnected;
    return c;
  }
  if (ratio > kRatioRailHigh) {
    c.status = SampleStatus::RailHigh;
    return c;
  }
  if (!(cal.full_scale_psi > 0) || !(cal.span > 0)) {
    c.status = SampleStatus::BelowRange;  // nonsense calibration never yields a reading
    return c;
  }
  const double p = (ratio - cal.zero_ratio) / 0.8 * cal.full_scale_psi * cal.span;
  if (p < kBelowRangePsi) {
    c.status = SampleStatus::BelowRange;
    return c;
  }
  if (p > cal.full_scale_psi * kAboveRangeFraction) {
    c.status = SampleStatus::AboveRange;
    return c;
  }
  c.status = SampleStatus::Ok;
  c.pressure_psi = p;
  return c;
}

RawSample counts_for(double pressure_psi, double supply_v, const Calibration& cal) {
  RawSample r;
  r.adc_ok = true;
  const double ratio = pressure_psi / (cal.full_scale_psi * cal.span) * 0.8 + cal.zero_ratio;
  const double v_sig = cal.ratiometric ? ratio * supply_v : ratio * 5.0;
  auto to_counts = [](double v) {
    double c = std::round(v / kDividerGain / kAdcVoltsPerCount);
    if (c > 32767) c = 32767;
    if (c < -32768) c = -32768;
    return static_cast<int16_t>(c);
  };
  r.sig_counts = to_counts(v_sig);
  r.sup_counts = to_counts(supply_v);
  return r;
}

// Franklin AIM 2026, p. 4, encapsulated motors: up to 0.75 hp 300 (both phases);
// 1-5.5 hp 100 single-phase / 300 three-phase; 7.5-30 hp 50 single-phase /
// 100 three-phase. "Run motors a minimum of one minute to dissipate heat build
// up from starting current."
StartLimit start_limit(MotorClass m, int custom_max_starts, int custom_min_run_s) {
  switch (m) {
    case MotorClass::OnePhaseUpTo075:
      return {300, 60, "single-phase motor up to 0.75 hp", kSrcFranklinStarts};
    case MotorClass::OnePhase1To5_5:
      return {100, 60, "single-phase motor 1-5.5 hp", kSrcFranklinStarts};
    case MotorClass::OnePhase7_5To30:
      return {50, 60, "single-phase motor 7.5-30 hp", kSrcFranklinStarts};
    case MotorClass::ThreePhaseUpTo075:
      return {300, 60, "three-phase motor up to 0.75 hp", kSrcFranklinStarts};
    case MotorClass::ThreePhase1To5_5:
      return {300, 60, "three-phase motor 1-5.5 hp", kSrcFranklinStarts};
    case MotorClass::ThreePhase7_5To30:
      return {100, 60, "three-phase motor 7.5-30 hp", kSrcFranklinStarts};
    case MotorClass::Custom: {
      // Out-of-range custom values fall back to the strictest table values.
      const int s = (custom_max_starts >= 1 && custom_max_starts <= 1000) ? custom_max_starts : 50;
      const int r = (custom_min_run_s >= 1 && custom_min_run_s <= 3600) ? custom_min_run_s : 60;
      return {s, r, "owner-entered limits from the pump maker's manual", "pump maker's manual (entered by owner)"};
    }
    case MotorClass::Unknown:
    case MotorClass::kCount:
    default:
      return {50, 60, "motor size not set: using the strictest single-phase limit", kSrcFranklinStarts};
  }
}

static const char* kMotorCodes[] = {"unknown",   "1ph_upto_0.75hp", "1ph_1-5.5hp", "1ph_7.5-30hp",
                                    "3ph_upto_0.75hp", "3ph_1-5.5hp", "3ph_7.5-30hp", "custom"};

const char* motor_class_code(MotorClass m) {
  const int i = static_cast<int>(m);
  if (i < 0 || i >= static_cast<int>(MotorClass::kCount)) return "unknown";
  return kMotorCodes[i];
}

bool motor_class_from_code(const char* code, MotorClass* out) {
  if (!code) return false;
  for (int i = 0; i < static_cast<int>(MotorClass::kCount); ++i) {
    if (std::strcmp(code, kMotorCodes[i]) == 0) {
      *out = static_cast<MotorClass>(i);
      return true;
    }
  }
  return false;
}

double median(std::vector<double> v) {
  v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return std::isnan(x); }), v.end());
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  const size_t n = v.size();
  return (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

double slope(const double* x, const double* y, size_t n) {
  if (n < 3) return NAN;
  double mx = 0, my = 0;
  for (size_t i = 0; i < n; ++i) {
    mx += x[i];
    my += y[i];
  }
  mx /= n;
  my /= n;
  double sxx = 0, sxy = 0;
  for (size_t i = 0; i < n; ++i) {
    sxx += (x[i] - mx) * (x[i] - mx);
    sxy += (x[i] - mx) * (y[i] - my);
  }
  if (sxx <= 0) return NAN;
  return sxy / sxx;
}

}  // namespace tp
