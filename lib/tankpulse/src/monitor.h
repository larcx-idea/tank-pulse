// Monitor: turns 10 Hz raw samples into cycle records, day summaries and an
// assessment. There is no "OK" state. The best state is "no change seen in the
// last N days", and only after a baseline exists and the last 24 h of data are
// complete. Everything else is UNKNOWN, UNSUPPORTED, CHECK or LEARNING.
// Not engineering advice; a licensed pump contractor diagnoses.
#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "detector.h"
#include "record_log.h"
#include "tp_core.h"

namespace tp {

struct Settings {
  MotorClass motor = MotorClass::Unknown;
  int custom_max_starts = 0;
  int custom_min_run_s = 60;
  float refill_decline_pct = 20.0f;  // v0 heuristic, see docs/rules.md
  Calibration cal;
};

// Persisted by the firmware (NVS). Version bump = incompatible layout.
constexpr uint32_t kBaselineVersion = 2;
struct Baseline {
  uint32_t version = kBaselineVersion;
  uint8_t established = 0;
  uint8_t pad[3] = {0, 0, 0};
  uint32_t start_cycle_seq = 0;  // clean cycles with a higher seq count toward learning
  uint32_t start_day_seq = 0;    // day records with a higher seq count toward learning
  float refill = NAN;            // median clean refill rate, psi/s
  float run = NAN;               // median clean pump-on time, s
  float cut_in = NAN;
  float cut_out = NAN;
  uint32_t n = 0;                // clean cycles used
  uint32_t established_epoch = 0;
  float max_quiet_s = 0;         // longest time between pump starts while learning (0 = unknown)
};

// Stored per pump cycle (36 bytes).
struct CycleRecord {
  uint16_t boot_id;
  uint16_t flags;          // CycleFlags
  uint32_t t_start_s;      // uptime seconds in that boot
  uint32_t epoch_start;    // UTC seconds, 0 = device clock was not set
  float cut_in;
  float cut_out;
  float pump_on_s;
  float refill_psi_s;
  float draw_s;
  float reserved;
};

// Stored once per 24 h of uptime (52 bytes).
struct DayRecord {
  uint16_t boot_id;
  uint16_t day_index;      // 0 = first 24 h after that boot
  uint32_t epoch_start;    // 0 = clock not set
  uint32_t t_start_s;
  uint16_t starts;
  uint16_t clean;
  float med_run_s;
  float med_refill;
  float med_cut_in;
  float med_cut_out;
  float min_psi;
  float max_psi;
  float valid_frac;        // share of the 24 h with a usable reading
  uint32_t finding_mask;   // bit per Code active at the end of the day
  uint8_t overall;         // Overall at the end of the day
  uint8_t pad[3];
};

enum class Overall : uint8_t { Unknown = 0, Unsupported, Check, Learning, NoChange };
enum class Level : uint8_t { Unknown = 0, Check, Incomplete, Info };

enum class Code : uint8_t {
  Signal = 0,
  Stale,
  ConstantPressure,
  LowPressure,
  HighPressure,
  LongRun,
  ShortCycleStarts,
  ShortRun,
  NoCycles,
  SetpointsMoved,
  Waterlogged,
  RefillDecline,
  IncompleteCoverage,
  IncompleteTrend,
  Learning,
  NotZeroed,
  ClockNotSet,
  SawtoothLost,
  StorageError,
  AboveCutOut,  // appended: day records store findings as a bit mask, so codes never move
  kCount
};

const char* overall_code(Overall o);
const char* level_code(Level l);
const char* finding_code(Code c);

struct Finding {
  Level level;
  Code code;
  std::string msg;
  const char* source;
};

struct Assessment {
  Overall overall = Overall::Unknown;
  int no_change_days = 0;
  std::string headline;
  std::vector<Finding> findings;
  uint32_t mask() const;
};

// After a failed baseline attempt (cycle records unreadable), wait this long
// before reading the whole cycle log back again.
constexpr double kEstablishRetryS = 600.0;

// Thresholds that are not from a manufacturer table (docs/rules.md explains each).
struct RuleParams {
  int baseline_min_clean = 30;
  int baseline_min_days = 7;
  int recent_n = 20;
  int recent_min = 10;
  double recent_window_s = 3 * 86400.0;
  double setpoint_tol_psi = 3.0;
  double waterlogged_run_ratio = 0.6;
  double waterlogged_refill_ratio = 1.5;
  double low_margin_psi = 5.0;
  double low_default_psi = 20.0;  // lowest common pressure-switch cut-in
  double low_hold_s = 120.0;
  double high_margin_psi = 10.0;
  double high_default_psi = 85.0;
  double high_hold_s = 30.0;
  // A working pressure switch stops the pump at cut-out, so pressure held above
  // it, or a run that ends above it, means the switch did not cut out.
  double above_margin_psi = 3.0;  // same tolerance as setpoint_tol_psi
  double above_hold_s = 180.0;
  // No start for longer than 1.5x the longest quiet spell seen while learning
  // (at least 6 h) raises no_cycles before the 24 h rule does.
  double quiet_factor = 1.5;
  double quiet_min_s = 6 * 3600.0;
  double vfd_window_s = 6 * 3600.0;
  int vfd_min_micro = 6;
  double day_s = 86400.0;
};

class Monitor {
 public:
  Monitor(RecordLog* cycle_log, RecordLog* day_log);
  void set_rule_params(const RuleParams& r) { rp_ = r; }

  void begin(uint16_t boot_id, const Settings& s, const Baseline& b);
  // One 10 Hz sample at uptime t (seconds).
  void on_sample(double t, const RawSample& raw);
  // Housekeeping (day rollover); on_sample calls it too.
  void tick(double t);
  Assessment assess(double t) const;

  // Owner actions (from the local web page).
  void set_clock(double t, uint32_t epoch);
  void set_settings(double t, const Settings& s);  // a calibration change restarts the baseline
  void rebaseline(double t);
  // Returns an empty string on success, else the reason the request was refused.
  std::string calibrate_zero(double t);
  std::string calibrate_span(double t, double reference_psi);

  // State for the web page and the firmware.
  const Settings& settings() const { return settings_; }
  const Baseline& baseline() const { return baseline_; }
  bool baseline_dirty() const { return baseline_dirty_; }
  void clear_baseline_dirty() { baseline_dirty_ = false; }
  bool settings_dirty() const { return settings_dirty_; }
  void clear_settings_dirty() { settings_dirty_ = false; }
  bool clock_set() const { return clock_set_; }
  uint32_t epoch_at(double t) const;
  uint16_t boot_id() const { return boot_id_; }

  SampleStatus live_status() const { return live_status_; }
  double live_pressure() const { return live_p_; }  // NAN unless the last sample was usable
  double last_sample_t() const { return last_sample_t_; }
  double last_valid_t() const { return last_valid_t_; }
  double live_supply_v() const { return live_supply_v_; }
  double continuous_since() const { return continuous_since_; }
  const CycleDetector& detector() const { return det_; }
  const RecordLog* cycle_log() const { return cycle_log_; }
  const RecordLog* day_log() const { return day_log_; }
  int learn_clean() const { return n_learn_; }
  int learn_days() const;
  bool constant_pressure(double t) const;
  // Low/high live-pressure thresholds: anchored to the baseline when one exists,
  // so a drifting learned setpoint can never hide a stuck switch or a weak pump.
  double low_threshold() const;
  double high_threshold() const;
  // This well's cut-out: the baseline's, else the learned one, else NAN.
  double ref_cut_out() const;
  // Pressure above ref_cut_out() + above_margin_psi; NAN without a reference.
  double above_threshold() const;
  // The longest time between pump starts while learning, and the no-start
  // window derived from it (0 = rule not active).
  double quiet_threshold() const;

  // Firmware notes for the page: the history storage was formatted at this boot.
  void set_log_formatted(bool f) { log_formatted_ = f; }
  bool log_formatted() const { return log_formatted_; }

  struct Window {
    double coverage_s = 0;
    int starts = 0;         // all starts with t in the last 24 h (lower bound if coverage < 24 h)
    int runs_n = 0;
    double median_run_s = NAN;
    int micro = 0;          // micro rises in the constant-pressure window
    int cycles_vfd = 0;     // cycles in the constant-pressure window
    bool long_run = false;
    int clean = 0;          // clean refills in the last 24 h
    int setpoint_n = 0;     // complete cycles with a usable cut-in and cut-out
    double cut_in = NAN;    // medians over all complete cycles in the last 24 h
    double cut_out = NAN;
    double max_cut_out = NAN;  // highest cut-out of any record in the last 24 h
    double last_start_t = -1;  // newest start in the last 24 h (-1 = none)
  };
  Window window(double t) const;

  struct Recent {
    int n = 0;
    double refill = NAN, run = NAN, cut_in = NAN, cut_out = NAN;
  };
  Recent recent(double t) const;
  DayRecord today(double t) const;  // the partial current day

 private:
  struct Start { double t; float run; uint16_t flags; float cut_in; float cut_out; };
  void handle_cycles(double t);
  void gap(double t);
  void roll_day(double t);
  void try_establish(double t);
  void reset_day(double t);

  RecordLog* cycle_log_;
  RecordLog* day_log_;
  RuleParams rp_;
  CycleDetector det_;
  Settings settings_;
  Baseline baseline_;
  bool baseline_dirty_ = false;
  bool settings_dirty_ = false;
  uint16_t boot_id_ = 0;

  bool clock_set_ = false;
  double epoch_offset_ = 0;

  // live signal
  SampleStatus live_status_ = SampleStatus::NoData;
  double live_p_ = NAN;
  double live_supply_v_ = NAN;
  double last_sample_t_ = -1;
  double last_valid_t_ = -1;
  double invalid_since_ = -1;
  bool gap_open_ = false;
  double continuous_since_ = -1;
  int16_t last_sig_ = 0;
  int same_count_ = 0;
  std::deque<double> recent_p_;      // last ~10 s of valid pressure (for calibration)
  std::deque<double> recent_ratio_;  // matching output/supply ratios

  // 2 Hz points
  double bin_sum_ = 0;
  int bin_n_ = 0;
  int bin_total_ = 0;

  std::vector<CycleEvent> new_cycles_;
  std::vector<double> new_micro_;
  std::deque<Start> starts_;
  std::deque<double> micro_;
  std::deque<CycleRecord> recent_clean_;
  std::deque<double> recent_clean_t_;
  double est_t_ = -1;
  double est_try_t_ = -1;  // last baseline attempt that read the cycle log (-1 = none)
  int n_learn_ = 0;

  bool vfd_latched_ = false;  // constant-pressure evidence seen; cleared by real switch cycles
  double low_since_ = -1;
  double high_since_ = -1;
  double above_since_ = -1;
  bool log_formatted_ = false;

  // day accumulators
  double day_start_t_ = -1;
  uint16_t day_index_ = 0;
  int day_starts_ = 0;
  int day_clean_ = 0;
  std::vector<float> day_run_, day_refill_, day_in_, day_out_;
  double day_min_ = NAN, day_max_ = NAN;
  double day_valid_s_ = 0;
};

}  // namespace tp
