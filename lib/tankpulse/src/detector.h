// Pump cycle detector: finds pressure-switch cycles in the tank-pressure sawtooth.
//
//   pressure
//   cut-out .....  /|          /|
//                 / |____     / |
//                /       \   /   \      rise = pump on (cut-in -> cut-out)
//   cut-in ...../         \_/     \_    fall = water drawn with the pump off
//
// It consumes 2 Hz points (the mean of five 10 Hz samples) and reports, per cycle:
// cut-in psi, cut-out psi, pump-on seconds, the refill rate (psi/s) measured on
// the no-draw part of the rise, and the draw seconds before the start.
// Physics anchors: the pump only starts at the switch's cut-in and only stops at
// its cut-out, so a rise that stalls well below the learned cut-out is treated as
// the pump still running against a draw, not as a new cycle.
#pragma once

#include <cstdint>
#include <vector>

namespace tp {

enum CycleFlags : uint16_t {
  kCycleClean = 1 << 0,        // refill measured with no draw: plateau after cut-out, steady late rise
  kCycleLongRun = 1 << 1,      // pump ran longer than 30 min without a clean cut-out
  kCycleStalled = 1 << 2,      // rise paused below cut-out (pump running against a draw)
  kCycleAmbiguous = 1 << 3,    // a stall that was followed by a restart near cut-in
  kCycleNoPlateau = 1 << 4,    // pressure kept falling right after cut-out (draw continued)
  kCycleInterrupted = 1 << 5,  // a data gap cut the cycle short: start counted, other fields unknown
  kCycleFastRestart = 1 << 6,  // next start came less than 18 s after this cut-out
  kCycleContinuation = 1 << 7, // the pump was already running (after a long run): not a new start
};

struct CycleEvent {
  double t_start = 0;  // uptime s at the trough where the rise began (cut-in)
  double t_peak = 0;   // uptime s at cut-out
  float cut_in = 0;
  float cut_out = 0;     // NAN if interrupted
  float pump_on_s = 0;   // NAN if interrupted
  float refill_psi_s = 0;  // NAN unless kCycleClean
  float draw_s = 0;      // NAN if the previous cut-out is unknown
  uint16_t flags = 0;
};

class CycleDetector {
 public:
  struct Params {
    double rise_on_psi_s = 0.04;     // slope over 3 s that means "pump running"
    double rise_confirm_s = 2.0;     // slope must hold this long
    double rise_min_gain_psi = 1.0;  // and pressure must be this far above the trough
    double trough_window_s = 60.0;
    double stop_drop_psi = 0.5;      // falls this far below the peak -> stopped
    double stop_no_peak_s = 8.0;     // or no 0.15 psi gain for this long -> stopped
    double peak_step_psi = 0.15;
    double min_cycle_ampl_psi = 10.0; // smaller rises are "micro rises" (constant-pressure systems);
                                      // pressure switches typically use a 20 psi differential
    double setpoint_tol_psi = 3.0;
    double long_run_s = 1800.0;
    double plateau_start_s = 3.0;
    double plateau_end_s = 18.0;
    double plateau_max_slope = 0.03; // psi/s
    double late_consistency = 0.35;  // late-rise half slopes may differ by this fraction
    int learn_n = 7;
    int learn_min = 3;
  };

  CycleDetector();
  explicit CycleDetector(const Params& p);

  // A data gap: emits any finished-but-pending cycle (not clean) and an
  // interrupted record for a cycle in progress. Clears history.
  void reset(std::vector<CycleEvent>* cycles);
  // Feed one 2 Hz point. Finished cycles go to *cycles, micro-rise times to *micro.
  void feed(double t, double p, std::vector<CycleEvent>* cycles, std::vector<double>* micro);

  bool learned() const;
  double learned_cut_in() const;   // NAN until learned
  double learned_cut_out() const;  // NAN until learned
  bool pump_running() const { return state_ != State::Idle; }
  double running_since() const { return state_ != State::Idle ? cur_.t_start : 0; }
  void clear_learning() { hist_in_.clear(); hist_out_.clear(); }

 private:
  enum class State { Idle, Rising, Stalled };
  struct Pt { double t; double p; };

  bool rise_confirmed(double t, double p, double* trough_t, double* trough_p);
  void start_cycle(double t_start, double p_start);
  void finish_rise(double t, std::vector<CycleEvent>* cycles, std::vector<double>* micro);
  void close_long_run(double t, double p, std::vector<CycleEvent>* cycles);
  void emit_pending(bool restarted, std::vector<CycleEvent>* cycles);
  void learn(const CycleEvent& e);
  double late_refill(bool* ok) const;
  void push_rise(double t, double p);

  Params prm_;
  State state_ = State::Idle;
  std::vector<Pt> hist_;  // ring, last ~64 s
  size_t hist_head_ = 0;
  size_t hist_n_ = 0;
  double rise_accum_s_ = 0;
  double last_t_ = -1;

  CycleEvent cur_;
  std::vector<Pt> rise_;  // points of the current rise, for the refill estimate
  double peak_ = 0;
  double peak_ref_ = 0;
  double seg_peak_ = 0;
  double t_peak_ = 0;

  bool pending_ = false;
  CycleEvent pend_;
  bool pend_late_ok_ = false;

  double last_cutout_t_ = -1;  // < 0 = unknown
  std::vector<double> hist_in_, hist_out_;
};

}  // namespace tp
