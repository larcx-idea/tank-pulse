#include "detector.h"

#include <algorithm>
#include <cmath>

#include "tp_core.h"

namespace tp {

namespace {
constexpr size_t kHistCap = 200;  // 100 s at 2 Hz
constexpr size_t kRiseCap = 1200; // 10 min at 2 Hz; older points are dropped (only the late rise is used)
}  // namespace

CycleDetector::CycleDetector() : CycleDetector(Params()) {}

CycleDetector::CycleDetector(const Params& p) : prm_(p) {
  hist_.resize(kHistCap);
  rise_.reserve(256);
}

bool CycleDetector::learned() const { return static_cast<int>(hist_out_.size()) >= prm_.learn_min; }

double CycleDetector::learned_cut_in() const {
  if (!learned()) return NAN;
  return median(hist_in_);
}

double CycleDetector::learned_cut_out() const {
  if (!learned()) return NAN;
  return median(hist_out_);
}

void CycleDetector::learn(const CycleEvent& e) {
  if (e.flags & (kCycleLongRun | kCycleInterrupted | kCycleContinuation)) return;
  if (std::isnan(e.cut_out)) return;
  hist_in_.push_back(e.cut_in);
  hist_out_.push_back(e.cut_out);
  while (static_cast<int>(hist_in_.size()) > prm_.learn_n) hist_in_.erase(hist_in_.begin());
  while (static_cast<int>(hist_out_.size()) > prm_.learn_n) hist_out_.erase(hist_out_.begin());
}

void CycleDetector::reset(std::vector<CycleEvent>* cycles) {
  if (pending_) emit_pending(false, cycles);
  if (state_ != State::Idle) {
    CycleEvent e = cur_;
    e.t_peak = last_t_ > 0 ? last_t_ : cur_.t_start;
    e.cut_out = NAN;
    e.pump_on_s = NAN;
    e.refill_psi_s = NAN;
    e.flags = static_cast<uint16_t>(e.flags | kCycleInterrupted);
    cycles->push_back(e);
  }
  state_ = State::Idle;
  hist_head_ = 0;
  hist_n_ = 0;
  rise_.clear();
  rise_accum_s_ = 0;
  last_t_ = -1;
  last_cutout_t_ = -1;
}

bool CycleDetector::rise_confirmed(double t, double p, double* trough_t, double* trough_p) {
  // Slope over about 3 s, using the newest history point at least 3 s old.
  const Pt* back = nullptr;
  for (size_t i = 1; i < hist_n_; ++i) {
    const Pt& q = hist_[(hist_head_ + kHistCap - 1 - i) % kHistCap];
    if (q.t <= t - 3.0) {
      back = &q;
      break;
    }
  }
  const double dt = (last_t_ < 0) ? 0.5 : std::min(1.0, t - last_t_);
  if (!back || t - back->t > 4.5) {
    rise_accum_s_ = 0;
    return false;
  }
  const double s = (p - back->p) / (t - back->t);
  if (s >= prm_.rise_on_psi_s) {
    rise_accum_s_ += dt;
  } else {
    rise_accum_s_ = 0;
  }
  if (rise_accum_s_ < prm_.rise_confirm_s) return false;

  // Trough: lowest point in the last 30 s, but never before the previous cut-out.
  double best_p = p, best_t = t;
  for (size_t i = 0; i < hist_n_; ++i) {
    const Pt& q = hist_[(hist_head_ + kHistCap - 1 - i) % kHistCap];
    if (q.t < t - prm_.trough_window_s) break;
    if (last_cutout_t_ >= 0 && q.t < last_cutout_t_) break;
    if (q.p < best_p) {
      best_p = q.p;
      best_t = q.t;
    }
  }
  if (p - best_p < prm_.rise_min_gain_psi) return false;
  *trough_t = best_t;
  *trough_p = best_p;
  return true;
}

void CycleDetector::start_cycle(double t_start, double p_start) {
  cur_ = CycleEvent();
  cur_.t_start = t_start;
  cur_.cut_in = static_cast<float>(p_start);
  cur_.draw_s = last_cutout_t_ >= 0 ? static_cast<float>(std::max(0.0, t_start - last_cutout_t_)) : NAN;
  cur_.refill_psi_s = NAN;
  cur_.cut_out = NAN;
  cur_.pump_on_s = NAN;
  rise_.clear();
  // Backfill the rise from history (chronological order).
  for (size_t i = hist_n_; i-- > 0;) {
    const Pt& q = hist_[(hist_head_ + kHistCap - 1 - i) % kHistCap];
    if (q.t >= t_start) rise_.push_back(q);
  }
  peak_ = p_start;
  for (const Pt& q : rise_) peak_ = std::max(peak_, q.p);
  const Pt& now = hist_[(hist_head_ + kHistCap - 1) % kHistCap];
  peak_ref_ = now.p;
  t_peak_ = now.t;
  seg_peak_ = peak_;
  rise_accum_s_ = 0;
}

double CycleDetector::late_refill(bool* ok) const {
  *ok = false;
  const double amp = peak_ - cur_.cut_in;
  if (amp <= 0) return NAN;
  const double lo = cur_.cut_in + 0.5 * amp;
  // First time the final segment reached the upper half of the band.
  size_t first = rise_.size();
  for (size_t i = rise_.size(); i-- > 0;) {
    if (rise_[i].t > t_peak_ - 0.5) continue;
    if (rise_[i].p >= lo) {
      first = i;
    } else {
      break;
    }
  }
  std::vector<double> xs, ys;
  for (size_t i = first; i < rise_.size(); ++i) {
    if (rise_[i].t > t_peak_ - 0.5) break;
    xs.push_back(rise_[i].t - cur_.t_start);
    ys.push_back(rise_[i].p);
  }
  const size_t n = xs.size();
  if (n < 8) return NAN;
  const size_t h = n / 2;
  const double s1 = slope(xs.data(), ys.data(), h);
  const double s2 = slope(xs.data() + h, ys.data() + h, n - h);
  const double s = slope(xs.data(), ys.data(), n);
  if (std::isnan(s1) || std::isnan(s2) || std::isnan(s)) return NAN;
  *ok = s1 > 0 && s2 > 0 && std::fabs(s2 - s1) <= prm_.late_consistency * std::max(s1, s2);
  return s;
}

void CycleDetector::emit_pending(bool restarted, std::vector<CycleEvent>* cycles) {
  std::vector<double> xs, ys;
  for (size_t i = hist_n_; i-- > 0;) {
    const Pt& q = hist_[(hist_head_ + kHistCap - 1 - i) % kHistCap];
    if (q.t >= pend_.t_peak + prm_.plateau_start_s && q.t <= pend_.t_peak + prm_.plateau_end_s) {
      xs.push_back(q.t - pend_.t_peak);
      ys.push_back(q.p);
    }
  }
  const double s = xs.size() >= 10 ? slope(xs.data(), ys.data(), xs.size()) : NAN;
  const bool plateau_ok = !restarted && !std::isnan(s) && std::fabs(s) <= prm_.plateau_max_slope;
  CycleEvent e = pend_;
  if (restarted) e.flags = static_cast<uint16_t>(e.flags | kCycleFastRestart);
  if (!plateau_ok) e.flags = static_cast<uint16_t>(e.flags | kCycleNoPlateau);
  const bool clean = plateau_ok && pend_late_ok_ &&
                     !(e.flags & (kCycleStalled | kCycleAmbiguous | kCycleLongRun | kCycleInterrupted));
  if (clean) {
    e.flags = static_cast<uint16_t>(e.flags | kCycleClean);
  } else {
    e.refill_psi_s = NAN;
  }
  cycles->push_back(e);
  pending_ = false;
}

void CycleDetector::finish_rise(double t, std::vector<CycleEvent>* cycles, std::vector<double>* micro) {
  (void)t;
  (void)cycles;
  const double amp = peak_ - cur_.cut_in;
  const bool near_cut_in = learned() && std::fabs(cur_.cut_in - learned_cut_in()) <= prm_.setpoint_tol_psi;
  if (amp < prm_.min_cycle_ampl_psi) {
    if (near_cut_in) {
      // A real start at cut-in that stalled under a heavy draw: the pump is still running.
      state_ = State::Stalled;
      cur_.flags = static_cast<uint16_t>(cur_.flags | kCycleStalled);
      rise_accum_s_ = 0;
      return;
    }
    if (micro) micro->push_back(cur_.t_start);
    state_ = State::Idle;
    rise_.clear();
    rise_accum_s_ = 0;
    return;
  }
  if (learned() && peak_ < learned_cut_out() - prm_.setpoint_tol_psi) {
    state_ = State::Stalled;
    cur_.flags = static_cast<uint16_t>(cur_.flags | kCycleStalled);
    rise_accum_s_ = 0;
    return;
  }
  cur_.cut_out = static_cast<float>(peak_);
  cur_.t_peak = t_peak_;
  cur_.pump_on_s = static_cast<float>(t_peak_ - cur_.t_start);
  bool late_ok = false;
  const double r = late_refill(&late_ok);
  pend_ = cur_;
  pend_.refill_psi_s = static_cast<float>(r);
  pend_late_ok_ = late_ok && !std::isnan(r);
  pending_ = true;
  learn(pend_);
  last_cutout_t_ = t_peak_;
  state_ = State::Idle;
  rise_.clear();
  rise_accum_s_ = 0;
}

void CycleDetector::close_long_run(double t, double p, std::vector<CycleEvent>* cycles) {
  CycleEvent e = cur_;
  e.cut_out = static_cast<float>(peak_);
  e.t_peak = t;
  e.pump_on_s = static_cast<float>(t - cur_.t_start);
  e.refill_psi_s = NAN;
  e.flags = static_cast<uint16_t>(e.flags | kCycleLongRun);
  cycles->push_back(e);
  // The pump is presumed still running (it never reached cut-out): carry on as a
  // continuation, which is not counted as a new start.
  cur_ = CycleEvent();
  cur_.t_start = t;
  cur_.cut_in = static_cast<float>(p);
  cur_.cut_out = NAN;
  cur_.pump_on_s = NAN;
  cur_.refill_psi_s = NAN;
  cur_.draw_s = NAN;
  cur_.flags = static_cast<uint16_t>(kCycleStalled | kCycleContinuation);
  rise_.clear();
  peak_ = p;
  seg_peak_ = p;
  peak_ref_ = p;
  t_peak_ = t;
  state_ = State::Stalled;
  rise_accum_s_ = 0;
}

void CycleDetector::push_rise(double t, double p) {
  if (rise_.size() >= kRiseCap) rise_.erase(rise_.begin(), rise_.begin() + kRiseCap / 2);
  rise_.push_back({t, p});
}

void CycleDetector::feed(double t, double p, std::vector<CycleEvent>* cycles, std::vector<double>* micro) {
  if (last_t_ >= 0 && t <= last_t_) return;  // time must move forward
  hist_[hist_head_] = {t, p};
  hist_head_ = (hist_head_ + 1) % kHistCap;
  if (hist_n_ < kHistCap) ++hist_n_;

  if (pending_ && state_ == State::Idle && t >= pend_.t_peak + prm_.plateau_end_s) emit_pending(false, cycles);

  double tt = 0, tpv = 0;
  switch (state_) {
    case State::Idle: {
      if (rise_confirmed(t, p, &tt, &tpv)) {
        if (pending_) emit_pending(true, cycles);
        start_cycle(tt, tpv);
        state_ = State::Rising;
      }
      break;
    }
    case State::Rising: {
      push_rise(t, p);
      peak_ = std::max(peak_, p);
      seg_peak_ = std::max(seg_peak_, p);
      if (p > peak_ref_ + prm_.peak_step_psi) {
        peak_ref_ = p;
        t_peak_ = t;
      }
      if (t - cur_.t_start > prm_.long_run_s) {
        close_long_run(t, p, cycles);
        break;
      }
      const bool stopped = (seg_peak_ - p >= prm_.stop_drop_psi) || (t - t_peak_ >= prm_.stop_no_peak_s);
      if (stopped) finish_rise(t, cycles, micro);
      break;
    }
    case State::Stalled: {
      push_rise(t, p);
      peak_ = std::max(peak_, p);
      if (t - cur_.t_start > prm_.long_run_s) {
        close_long_run(t, p, cycles);
        break;
      }
      if (rise_confirmed(t, p, &tt, &tpv)) {
        if (learned() && tpv <= learned_cut_in() + prm_.setpoint_tol_psi) {
          // The "stall" was really a stop, and the pump has restarted at cut-in.
          CycleEvent e = cur_;
          e.cut_out = static_cast<float>(peak_);
          e.t_peak = t_peak_;
          e.pump_on_s = static_cast<float>(t_peak_ - cur_.t_start);
          e.refill_psi_s = NAN;
          e.flags = static_cast<uint16_t>(e.flags | kCycleStalled | kCycleAmbiguous | kCycleNoPlateau);
          cycles->push_back(e);
          learn(e);
          last_cutout_t_ = t_peak_;
          start_cycle(tt, tpv);
          state_ = State::Rising;
        } else {
          // The pump never stopped: the same run continues.
          state_ = State::Rising;
          seg_peak_ = p;
          peak_ref_ = p;
          t_peak_ = t;
          rise_accum_s_ = 0;
        }
      }
      break;
    }
  }
  last_t_ = t;
}

}  // namespace tp
