// Tank Pulse core types, constants and the transducer model.
// Pure C++17, no Arduino headers, so it builds and is tested on the host.
// Untested design: nobody has built this yet. Not engineering advice.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tp {

constexpr const char* kFirmwareVersion = "0.1.0";

// ---------------------------------------------------------------------------
// Sampling and analog front end (see docs/wiring.md)
// ---------------------------------------------------------------------------
constexpr double kSamplePeriodS = 0.1;         // 10 Hz
constexpr double kAdcVoltsPerCount = 4.096 / 32768.0;  // ADS1115, PGA +/-4.096 V: 125 uV/LSB (TI SBAS444E Table 7-1)
constexpr double kDividerGain = 2.0;           // 10k/10k divider on both channels: ADC sees half the voltage
constexpr double kSupplyMinV = 4.50;           // 5 V rail must be 4.50..5.50 V or readings are UNKNOWN
constexpr double kSupplyMaxV = 5.50;
constexpr double kRatioDisconnected = 0.05;    // output < 5 % of supply (live zero is 10 %): wire open
constexpr double kRatioRailHigh = 0.95;        // output > 95 % of supply: shorted or far over range
constexpr double kBelowRangePsi = -5.0;
constexpr double kAboveRangeFraction = 1.05;   // > 105 % of transducer full scale
constexpr int kFlatlineSamples = 1200;         // identical raw counts for 120 s = stuck reading
constexpr double kStaleAfterS = 3.0;           // no valid sample for 3 s = UNKNOWN
constexpr double kGapS = 5.0;                  // invalid for >= 5 s breaks "continuous data"

// ---------------------------------------------------------------------------
// Sample quality. "Ok" means "the reading is usable", never "the well is fine".
// ---------------------------------------------------------------------------
enum class SampleStatus : uint8_t {
  Ok = 0,
  NoData,        // nothing received yet
  AdcError,      // ADS1115 did not answer on I2C
  SupplyLow,     // 5 V rail below 4.50 V
  SupplyHigh,    // 5 V rail above 5.50 V
  Disconnected,  // signal near 0 V: open wire, unpowered sensor or the sensor's low fault level
  RailHigh,      // signal near the supply: over-pressure or fault level, or a short (reads CHECK)
  BelowRange,    // pressure below -5 psi after calibration
  AboveRange,    // pressure above 105 % of transducer full scale (reads CHECK)
  Flatline,      // raw value has not changed for 120 s
};
const char* sample_status_code(SampleStatus s);
const char* sample_status_text(SampleStatus s);

struct RawSample {
  bool adc_ok = false;
  int16_t sig_counts = 0;  // AIN0: transducer output through the divider
  int16_t sup_counts = 0;  // AIN1: 5 V rail through an identical divider
};

struct Calibration {
  // Default transducer: Honeywell MIPAN1XX150PSAAX, 0-150 psi sealed gauge,
  // ratiometric 10-90 % of a 5.0 V +/-0.25 V supply (Honeywell MIP Series
  // datasheet 32354483 Issue H, Table 2 and Figure 2).
  // For the DFRobot SEN0257 (0-1.6 MPa) set full_scale_psi = 232.06.
  float full_scale_psi = 150.0f;
  float zero_ratio = 0.10f;  // output/supply at 0 psig (0.5 V / 5 V nominal)
  float span = 1.0f;         // multiplier from a reference-gauge comparison
  bool ratiometric = true;   // true: output scales with supply (typical 0.5-4.5 V bridge sensors)
  bool zeroed = false;
  bool spanned = false;
};

struct Conversion {
  SampleStatus status = SampleStatus::NoData;
  double pressure_psi = NAN;  // NAN unless status == Ok
  double supply_v = NAN;
  double ratio = NAN;
};

// Convert raw ADC counts to gauge pressure and classify the sample.
// Pure function: no history. Flatline detection lives in SignalGuard.
Conversion convert(const RawSample& raw, const Calibration& cal);

// Inverse model, used by tests and the simulator: pressure -> raw counts.
RawSample counts_for(double pressure_psi, double supply_v, const Calibration& cal);

// ---------------------------------------------------------------------------
// Short-cycling limits. Source: Franklin Electric, "AIM Manual 60 Hz
// Submersible Systems: Application, Installation, Maintenance", 2026 Edition,
// form M1311 06-26, "Frequency of Starts", p. 4 (encapsulated motors table).
// ---------------------------------------------------------------------------
enum class MotorClass : uint8_t {
  Unknown = 0,       // not set: strictest single-phase limit (50/day) is used
  OnePhaseUpTo075,   // single-phase up to 0.75 hp: 300/day
  OnePhase1To5_5,    // single-phase 1-5.5 hp: 100/day
  OnePhase7_5To30,   // single-phase 7.5-30 hp: 50/day
  ThreePhaseUpTo075, // three-phase up to 0.75 hp: 300/day
  ThreePhase1To5_5,  // three-phase 1-5.5 hp: 300/day
  ThreePhase7_5To30, // three-phase 7.5-30 hp: 100/day (200 with RVS/VFD, not covered)
  Custom,            // owner enters the pump maker's own numbers
  kCount
};

struct StartLimit {
  int max_starts_per_24h;
  int min_run_s;
  const char* label;
  const char* source;
};

constexpr const char* kSrcFranklinStarts =
    "Franklin Electric AIM Manual 60 Hz Submersible Systems, 2026 Edition (M1311 06-26), "
    "'Frequency of Starts', p. 4";
constexpr const char* kSrcFranklinTrouble =
    "Franklin Electric AIM Manual 60 Hz Submersible Systems, 2026 Edition (M1311 06-26), "
    "'System Troubleshooting', p. 26";
constexpr const char* kSrcAmtrol =
    "AMTROL Well-X-Trol Installation & Operation Instructions, models WX-101 to WX-350, "
    "Part # 9015-868 MC10185 (06/19), PDF pp. 2, 3 and 6";
constexpr const char* kSrcTankPulse = "Tank Pulse v0 heuristic (no published standard; see docs/rules.md)";

StartLimit start_limit(MotorClass m, int custom_max_starts, int custom_min_run_s);
const char* motor_class_code(MotorClass m);
bool motor_class_from_code(const char* code, MotorClass* out);

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
double median(std::vector<double> v);  // NAN for empty input; ignores NANs
// Least-squares slope of y over x; NAN if fewer than 3 points or no x spread.
double slope(const double* x, const double* y, size_t n);

}  // namespace tp
