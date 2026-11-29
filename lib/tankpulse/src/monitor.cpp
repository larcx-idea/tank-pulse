#include "monitor.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace tp {

namespace {
constexpr double kLongRunS = 1800.0;
constexpr size_t kDayVecCap = 1500;  // day medians use the first 1500 cycles of a day (RAM bound)
constexpr size_t kEventCap = 2000;   // 24 h start/micro history; beyond this counts are lower bounds

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
  char buf[640];
  va_list ap;
  va_start(ap, f);
  vsnprintf(buf, sizeof buf, f, ap);
  va_end(ap);
  return std::string(buf);
}

void push_capped(std::vector<float>* v, double x) {
  if (std::isnan(x)) return;
  if (v->size() < kDayVecCap) v->push_back(static_cast<float>(x));
}

double median_f(const std::vector<float>& v) { return median(std::vector<double>(v.begin(), v.end())); }
}  // namespace

const char* overall_code(Overall o) {
  switch (o) {
    case Overall::Unknown: return "UNKNOWN";
    case Overall::Unsupported: return "UNSUPPORTED";
    case Overall::Check: return "CHECK";
    case Overall::Learning: return "LEARNING";
    case Overall::NoChange: return "NO_CHANGE_SEEN";
  }
  return "UNKNOWN";
}

const char* level_code(Level l) {
  switch (l) {
    case Level::Unknown: return "unknown";
    case Level::Check: return "check";
    case Level::Incomplete: return "incomplete";
    case Level::Info: return "info";
  }
  return "unknown";
}

const char* finding_code(Code c) {
  static const char* names[] = {"signal",        "stale",          "constant_pressure", "low_pressure",
                                "high_pressure", "long_run",       "short_cycle_starts", "short_run",
                                "no_cycles",     "setpoints_moved", "waterlogged",      "refill_decline",
                                "incomplete_coverage", "incomplete_trend", "learning",   "not_zeroed",
                                "clock_not_set", "sawtooth_lost", "storage_error", "above_cut_out"};
  static_assert(sizeof(names) / sizeof(names[0]) == static_cast<size_t>(Code::kCount), "one name per code");
  const int i = static_cast<int>(c);
  if (i < 0 || i >= static_cast<int>(Code::kCount)) return "unknown";
  return names[i];
}

uint32_t Assessment::mask() const {
  uint32_t m = 0;
  for (const Finding& f : findings) m |= 1u << static_cast<int>(f.code);
  return m;
}

Monitor::Monitor(RecordLog* cycle_log, RecordLog* day_log) : cycle_log_(cycle_log), day_log_(day_log) {}

void Monitor::begin(uint16_t boot_id, const Settings& s, const Baseline& b) {
  boot_id_ = boot_id;
  settings_ = s;
  baseline_ = b;
  if (baseline_.version != kBaselineVersion) {
    baseline_ = Baseline();
    baseline_.start_cycle_seq = cycle_log_ ? cycle_log_->last_seq() : 0;
    baseline_.start_day_seq = day_log_ ? day_log_->last_seq() : 0;
    baseline_dirty_ = true;
  }
  n_learn_ = 0;
  if (!baseline_.established && cycle_log_) {
    CycleRecord r;
    const uint32_t lo = std::max(baseline_.start_cycle_seq + 1, cycle_log_->first_seq());
    for (uint32_t q = lo; q <= cycle_log_->last_seq(); ++q)
      if (cycle_log_->read_seq(q, &r) && (r.flags & kCycleClean)) ++n_learn_;
  }
}

int Monitor::learn_days() const {
  if (!day_log_) return 0;
  const int64_t d = static_cast<int64_t>(day_log_->last_seq()) - static_cast<int64_t>(baseline_.start_day_seq);
  return d > 0 ? static_cast<int>(d) : 0;
}

uint32_t Monitor::epoch_at(double t) const {
  if (!clock_set_) return 0;
  const double e = epoch_offset_ + t;
  return e > 0 ? static_cast<uint32_t>(e) : 0;
}

void Monitor::set_clock(double t, uint32_t epoch) {
  // Reject obviously wrong clocks (before 2024-01-01 or after 2100-01-01).
  if (epoch < 1704067200u || epoch > 4102444800u) return;
  epoch_offset_ = static_cast<double>(epoch) - t;
  clock_set_ = true;
}

void Monitor::rebaseline(double t) {
  (void)t;
  baseline_ = Baseline();
  baseline_.start_cycle_seq = cycle_log_ ? cycle_log_->last_seq() : 0;
  baseline_.start_day_seq = day_log_ ? day_log_->last_seq() : 0;
  baseline_dirty_ = true;
  n_learn_ = 0;
  est_t_ = -1;
  est_try_t_ = -1;
  recent_clean_.clear();
  recent_clean_t_.clear();
}

void Monitor::set_settings(double t, const Settings& s) {
  const Calibration& a = settings_.cal;
  const Calibration& b = s.cal;
  const bool cal_changed = a.zero_ratio != b.zero_ratio || a.span != b.span || a.full_scale_psi != b.full_scale_psi ||
                           a.ratiometric != b.ratiometric;
  settings_ = s;
  settings_dirty_ = true;
  if (cal_changed) rebaseline(t);
}

std::string Monitor::calibrate_zero(double t) {
  if (recent_p_.size() < 50 || live_status_ != SampleStatus::Ok) {
    // live_status_ may be BelowRange if the default calibration is badly off; that still refuses.
    return "need 10 s of steady, valid readings first";
  }
  (void)t;
  std::vector<double> ratios(recent_ratio_.begin(), recent_ratio_.end());
  std::vector<double> ps(recent_p_.begin(), recent_p_.end());
  double mr = 0, mp = 0;
  for (double r : ratios) mr += r;
  for (double p : ps) mp += p;
  mr /= ratios.size();
  mp /= ps.size();
  double var = 0;
  for (double p : ps) var += (p - mp) * (p - mp);
  const double sd = std::sqrt(var / ps.size());
  if (sd > 0.3) return "reading is not steady: wait until the pressure stops changing";
  if (std::fabs(mr - 0.10) > 0.03)
    return fmt("the sensor reads about %.1f psi, which does not look like 0 psi: switch the pump breaker off, "
               "drain the system until the tank gauge reads 0, then try again",
               mp);
  Settings s = settings_;
  s.cal.zero_ratio = static_cast<float>(mr);
  s.cal.zeroed = true;
  set_settings(t, s);
  return "";
}

std::string Monitor::calibrate_span(double t, double reference_psi) {
  if (!settings_.cal.zeroed) return "zero the sensor first (with the system drained)";
  if (!(reference_psi >= 10.0 && reference_psi <= 150.0)) return "reference reading must be between 10 and 150 psi";
  if (recent_p_.size() < 50 || live_status_ != SampleStatus::Ok) return "need 10 s of steady, valid readings first";
  double mp = 0;
  for (double p : recent_p_) mp += p;
  mp /= recent_p_.size();
  double var = 0;
  for (double p : recent_p_) var += (p - mp) * (p - mp);
  if (std::sqrt(var / recent_p_.size()) > 0.3) return "reading is not steady: wait until the pressure stops changing";
  if (mp < 5.0) return "pressure is too low for a span check: do it with the system at normal pressure";
  const double new_span = settings_.cal.span * reference_psi / mp;
  if (new_span < 0.8 || new_span > 1.25)
    return fmt("the sensor and the gauge differ by more than 25%% (sensor %.1f psi, gauge %.1f psi): check the "
               "transducer range setting and the wiring before calibrating",
               mp, reference_psi);
  Settings s = settings_;
  s.cal.span = static_cast<float>(new_span);
  s.cal.spanned = true;
  set_settings(t, s);
  return "";
}

void Monitor::gap(double t) {
  det_.reset(&new_cycles_);
  handle_cycles(t);
  gap_open_ = true;
  bin_sum_ = 0;
  bin_n_ = 0;
  bin_total_ = 0;
  low_since_ = -1;
  high_since_ = -1;
  above_since_ = -1;
  recent_p_.clear();
  recent_ratio_.clear();
}

void Monitor::on_sample(double t, const RawSample& raw) {
  if (last_sample_t_ >= 0 && t <= last_sample_t_) return;  // time must move forward
  if (last_sample_t_ >= 0 && t - last_sample_t_ >= kGapS && !gap_open_) gap(last_sample_t_);
  last_sample_t_ = t;
  tick(t);

  const Conversion c = convert(raw, settings_.cal);
  SampleStatus st = c.status;
  live_supply_v_ = c.supply_v;
  if (raw.adc_ok) {
    if (raw.sig_counts == last_sig_) {
      ++same_count_;
    } else {
      same_count_ = 0;
      last_sig_ = raw.sig_counts;
    }
  } else {
    same_count_ = 0;
  }
  if (st == SampleStatus::Ok && same_count_ >= kFlatlineSamples) st = SampleStatus::Flatline;
  live_status_ = st;

  if (st == SampleStatus::Ok) {
    const double p = c.pressure_psi;
    live_p_ = p;
    last_valid_t_ = t;
    invalid_since_ = -1;
    if (gap_open_ || continuous_since_ < 0) {
      continuous_since_ = t;
      gap_open_ = false;
    }
    recent_p_.push_back(p);
    recent_ratio_.push_back(c.ratio);
    while (recent_p_.size() > 100) recent_p_.pop_front();
    while (recent_ratio_.size() > 100) recent_ratio_.pop_front();
    day_valid_s_ += kSamplePeriodS;
    day_min_ = std::isnan(day_min_) ? p : std::min(day_min_, p);
    day_max_ = std::isnan(day_max_) ? p : std::max(day_max_, p);

    if (p < low_threshold()) {
      if (low_since_ < 0) low_since_ = t;
    } else {
      low_since_ = -1;
    }
    if (p > high_threshold()) {
      if (high_since_ < 0) high_since_ = t;
    } else {
      high_since_ = -1;
    }
    const double ath = above_threshold();
    if (!std::isnan(ath) && p > ath) {
      if (above_since_ < 0) above_since_ = t;
    } else {
      above_since_ = -1;
    }
    bin_sum_ += p;
    ++bin_n_;
  } else {
    live_p_ = NAN;
    if (invalid_since_ < 0) invalid_since_ = t;
    if (!gap_open_ && t - invalid_since_ >= kGapS) gap(t);
    low_since_ = -1;
    high_since_ = -1;
    above_since_ = -1;
    recent_p_.clear();
    recent_ratio_.clear();
  }

  if (++bin_total_ >= 5) {
    if (bin_n_ >= 3 && !gap_open_) {
      det_.feed(t, bin_sum_ / bin_n_, &new_cycles_, &new_micro_);
      handle_cycles(t);
    }
    bin_sum_ = 0;
    bin_n_ = 0;
    bin_total_ = 0;
  }
}

void Monitor::handle_cycles(double t) {
  for (const CycleEvent& e : new_cycles_) {
    CycleRecord r{};
    r.boot_id = boot_id_;
    r.flags = e.flags;
    r.t_start_s = static_cast<uint32_t>(std::max(0.0, e.t_start));
    r.epoch_start = epoch_at(e.t_start);
    r.cut_in = e.cut_in;
    r.cut_out = e.cut_out;
    r.pump_on_s = e.pump_on_s;
    r.refill_psi_s = e.refill_psi_s;
    r.draw_s = e.draw_s;
    r.reserved = NAN;
    uint32_t seq = 0;
    if (cycle_log_) cycle_log_->append(&r, &seq);
    const bool is_start = !(e.flags & kCycleContinuation);
    starts_.push_back({e.t_start, e.pump_on_s, e.flags, e.cut_in, e.cut_out});
    if (is_start) ++day_starts_;
    if (is_start && !(e.flags & kCycleInterrupted)) {
      push_capped(&day_run_, e.pump_on_s);
      push_capped(&day_in_, e.cut_in);
      if (!(e.flags & kCycleLongRun)) push_capped(&day_out_, e.cut_out);
    }
    if (e.flags & kCycleClean) {
      ++day_clean_;
      push_capped(&day_refill_, e.refill_psi_s);
      recent_clean_.push_back(r);
      recent_clean_t_.push_back(e.t_start);
      while (static_cast<int>(recent_clean_.size()) > rp_.recent_n) {
        recent_clean_.pop_front();
        recent_clean_t_.pop_front();
      }
      if (!baseline_.established && (!cycle_log_ || seq > baseline_.start_cycle_seq)) ++n_learn_;
    }
  }
  new_cycles_.clear();
  for (double m : new_micro_) micro_.push_back(m);
  new_micro_.clear();
  // RAM bound for pathological rapid cycling: a count of 2000 is already far past every limit.
  while (starts_.size() > kEventCap) starts_.pop_front();
  while (micro_.size() > kEventCap) micro_.pop_front();
  while (!starts_.empty() && starts_.front().t < t - rp_.day_s - 60) starts_.pop_front();
  while (!micro_.empty() && micro_.front() < t - rp_.vfd_window_s) micro_.pop_front();
  // Constant-pressure evidence latches, so a quiet night does not turn it into "no cycles".
  const Window w = window(t);
  if (w.micro >= rp_.vfd_min_micro && w.micro >= 4 * w.cycles_vfd) vfd_latched_ = true;
  if (vfd_latched_ && w.cycles_vfd >= 3 && w.micro < 2 * w.cycles_vfd) vfd_latched_ = false;
  try_establish(t);
}

double Monitor::low_threshold() const {
  if (baseline_.established) return baseline_.cut_in - rp_.low_margin_psi;
  if (det_.learned()) return det_.learned_cut_in() - rp_.low_margin_psi;
  return rp_.low_default_psi;
}

double Monitor::high_threshold() const {
  if (baseline_.established) return baseline_.cut_out + rp_.high_margin_psi;
  if (det_.learned()) return det_.learned_cut_out() + rp_.high_margin_psi;
  return rp_.high_default_psi;
}

double Monitor::ref_cut_out() const {
  if (baseline_.established) return baseline_.cut_out;
  if (det_.learned()) return det_.learned_cut_out();
  return NAN;
}

double Monitor::above_threshold() const {
  const double r = ref_cut_out();
  return std::isnan(r) ? NAN : r + rp_.above_margin_psi;
}

double Monitor::quiet_threshold() const {
  if (!baseline_.established || !(baseline_.max_quiet_s > 0)) return 0;
  const double thr = std::max(rp_.quiet_min_s, rp_.quiet_factor * baseline_.max_quiet_s);
  return thr < rp_.day_s ? thr : 0;  // the 24 h no_cycles rule covers longer windows
}

bool Monitor::constant_pressure(double t) const {
  const Window w = window(t);
  return vfd_latched_ || (w.micro >= rp_.vfd_min_micro && w.micro >= 4 * w.cycles_vfd);
}

void Monitor::try_establish(double t) {
  if (baseline_.established) return;
  if (learn_days() < rp_.baseline_min_days || n_learn_ < rp_.baseline_min_clean) return;
  // Reading the cycle log back from flash is slow, and this runs at every 2 Hz
  // point. If an attempt fails (records unreadable), wait before re-reading.
  if (est_try_t_ >= 0 && t >= est_try_t_ && t - est_try_t_ < kEstablishRetryS) return;
  est_try_t_ = t;
  std::vector<double> rf, rn, ci, co;
  double max_quiet = 0;
  if (cycle_log_) {
    CycleRecord r;
    const uint32_t lo = std::max(baseline_.start_cycle_seq + 1, cycle_log_->first_seq());
    bool have_prev = false;
    uint16_t prev_boot = 0;
    uint32_t prev_t = 0;
    for (uint32_t q = lo; q <= cycle_log_->last_seq(); ++q) {
      if (!cycle_log_->read_seq(q, &r)) continue;
      if (!(r.flags & kCycleContinuation)) {
        // Longest time between consecutive starts in the same boot (a data gap only lengthens it).
        if (have_prev && r.boot_id == prev_boot && r.t_start_s >= prev_t)
          max_quiet = std::max(max_quiet, static_cast<double>(r.t_start_s - prev_t));
        have_prev = true;
        prev_boot = r.boot_id;
        prev_t = r.t_start_s;
      }
      if (!(r.flags & kCycleClean) || rf.size() >= 400) continue;
      rf.push_back(r.refill_psi_s);
      rn.push_back(r.pump_on_s);
      ci.push_back(r.cut_in);
      co.push_back(r.cut_out);
    }
  }
  if (static_cast<int>(rf.size()) < rp_.baseline_min_clean) return;
  Baseline b = baseline_;
  b.refill = static_cast<float>(median(rf));
  b.run = static_cast<float>(median(rn));
  b.cut_in = static_cast<float>(median(ci));
  b.cut_out = static_cast<float>(median(co));
  if (std::isnan(b.refill) || std::isnan(b.run) || !(b.refill > 0) || !(b.run > 0)) return;
  b.n = static_cast<uint32_t>(rf.size());
  b.max_quiet_s = static_cast<float>(max_quiet);
  b.established = 1;
  b.established_epoch = epoch_at(t);
  baseline_ = b;
  est_t_ = t;
  baseline_dirty_ = true;
}

void Monitor::reset_day(double t) {
  day_start_t_ = t;
  day_starts_ = 0;
  day_clean_ = 0;
  day_run_.clear();
  day_refill_.clear();
  day_in_.clear();
  day_out_.clear();
  day_min_ = NAN;
  day_max_ = NAN;
  day_valid_s_ = 0;
}

DayRecord Monitor::today(double t) const {
  DayRecord d{};
  d.boot_id = boot_id_;
  d.day_index = day_index_;
  d.epoch_start = day_start_t_ >= 0 ? epoch_at(day_start_t_) : 0;
  d.t_start_s = static_cast<uint32_t>(std::max(0.0, day_start_t_));
  d.starts = static_cast<uint16_t>(std::min(day_starts_, 65535));
  d.clean = static_cast<uint16_t>(std::min(day_clean_, 65535));
  d.med_run_s = static_cast<float>(median_f(day_run_));
  d.med_refill = static_cast<float>(median_f(day_refill_));
  d.med_cut_in = static_cast<float>(median_f(day_in_));
  d.med_cut_out = static_cast<float>(median_f(day_out_));
  d.min_psi = static_cast<float>(day_min_);
  d.max_psi = static_cast<float>(day_max_);
  const double span = day_start_t_ >= 0 ? std::max(1.0, std::min(rp_.day_s, t - day_start_t_)) : 1.0;
  d.valid_frac = static_cast<float>(std::min(1.0, day_valid_s_ / span));
  const Assessment a = assess(t);
  d.finding_mask = a.mask();
  d.overall = static_cast<uint8_t>(a.overall);
  return d;
}

void Monitor::roll_day(double t) {
  const double end = day_start_t_ + rp_.day_s;
  DayRecord d = today(end);
  if (day_log_) day_log_->append(&d);
  ++day_index_;
  reset_day(end);
  try_establish(t);
}

void Monitor::tick(double t) {
  if (day_start_t_ < 0) {
    reset_day(t);
    return;
  }
  while (t - day_start_t_ >= rp_.day_s) roll_day(t);
}

Monitor::Window Monitor::window(double t) const {
  Window w;
  w.coverage_s = (continuous_since_ >= 0 && !gap_open_ && live_status_ == SampleStatus::Ok)
                     ? std::min(rp_.day_s, t - continuous_since_)
                     : 0.0;
  std::vector<double> runs, ins, outs;
  for (const Start& s : starts_) {
    if (s.t < t - rp_.day_s) continue;
    if (!std::isnan(s.cut_out) && (std::isnan(w.max_cut_out) || s.cut_out > w.max_cut_out)) w.max_cut_out = s.cut_out;
    if (s.flags & kCycleLongRun) w.long_run = true;
    if (s.flags & kCycleClean) ++w.clean;
    if (!(s.flags & (kCycleInterrupted | kCycleContinuation | kCycleLongRun)) && !std::isnan(s.cut_out)) {
      ins.push_back(s.cut_in);
      outs.push_back(s.cut_out);
    }
    if (s.flags & kCycleContinuation) continue;  // the pump was already running: not a start
    ++w.starts;
    w.last_start_t = std::max(w.last_start_t, s.t);
    if (!(s.flags & kCycleInterrupted) && !std::isnan(s.run)) runs.push_back(s.run);
    if (s.t >= t - rp_.vfd_window_s) ++w.cycles_vfd;
  }
  w.setpoint_n = static_cast<int>(outs.size());
  w.cut_in = median(ins);
  w.cut_out = median(outs);
  if (det_.pump_running() && t - det_.running_since() > kLongRunS) w.long_run = true;
  w.runs_n = static_cast<int>(runs.size());
  w.median_run_s = median(runs);
  for (double m : micro_)
    if (m >= t - rp_.vfd_window_s) ++w.micro;
  return w;
}

Monitor::Recent Monitor::recent(double t) const {
  Recent r;
  std::vector<double> rf, rn, ci, co;
  for (size_t i = 0; i < recent_clean_.size(); ++i) {
    if (recent_clean_t_[i] < t - rp_.recent_window_s) continue;
    rf.push_back(recent_clean_[i].refill_psi_s);
    rn.push_back(recent_clean_[i].pump_on_s);
    ci.push_back(recent_clean_[i].cut_in);
    co.push_back(recent_clean_[i].cut_out);
  }
  r.n = static_cast<int>(rf.size());
  r.refill = median(rf);
  r.run = median(rn);
  r.cut_in = median(ci);
  r.cut_out = median(co);
  return r;
}

Assessment Monitor::assess(double t) const {
  Assessment a;
  auto add = [&a](Level l, Code c, std::string msg, const char* src) { a.findings.push_back({l, c, std::move(msg), src}); };
  const char* kSrcChecks = "Tank Pulse sensor checks (docs/rules.md)";

  // 1. Is the reading usable right now?
  bool signal_ok = true;
  if (last_valid_t_ < 0 && live_status_ == SampleStatus::NoData) {
    add(Level::Unknown, Code::Signal, std::string("UNKNOWN: ") + sample_status_text(SampleStatus::NoData) + ".", kSrcChecks);
    signal_ok = false;
  } else if (last_sample_t_ < 0 || t - last_sample_t_ > kStaleAfterS) {
    add(Level::Unknown, Code::Stale,
        fmt("UNKNOWN: no sensor sample for %.0f s. The logger may have stalled or lost power.",
            last_sample_t_ < 0 ? 0.0 : t - last_sample_t_),
        kSrcChecks);
    signal_ok = false;
  } else if (live_status_ == SampleStatus::AboveRange || live_status_ == SampleStatus::RailHigh) {
    // A reading past the top of the sensor's range is either a failed sensor or
    // real over-pressure (a stuck switch with no working relief valve). It must
    // never be less urgent than the above_cut_out / high_pressure checks it
    // replaces, so it is a CHECK, not just UNKNOWN (review finding).
    add(Level::Check, Code::Signal,
        std::string("CHECK: ") + sample_status_text(live_status_) +
            ". Look at the tank gauge now. If it reads at or above the relief-valve setting, or the pump is running "
            "without stopping, switch the pump breaker off and call a licensed pump contractor. If the gauge reads "
            "normal, the sensor or its wiring has failed and Tank Pulse cannot see the well.",
        kSrcChecks);
    signal_ok = false;
  } else if (live_status_ != SampleStatus::Ok) {
    add(Level::Unknown, Code::Signal,
        std::string("UNKNOWN: ") + sample_status_text(live_status_) + ". Tank Pulse cannot see the well right now.",
        kSrcChecks);
    signal_ok = false;
  }

  const Window w = window(t);
  const StartLimit lim = start_limit(settings_.motor, settings_.custom_max_starts, settings_.custom_min_run_s);

  // 2. Constant-pressure (VFD) systems have no sawtooth: refuse to judge them.
  const bool constant_pressure = this->constant_pressure(t);
  if (constant_pressure && baseline_.established)
    add(Level::Check, Code::SawtoothLost,
        fmt("The pressure-switch sawtooth this well had at baseline has disappeared: %d small pressure corrections and "
            "%d switch cycles in the last 6 h. The pump may be running without stopping (worn pump, low water level, "
            "leak or stuck check valve), or a constant-pressure controller was fitted. Check.",
            w.micro, w.cycles_vfd),
        kSrcFranklinTrouble);
  else if (constant_pressure)
    add(Level::Unknown, Code::ConstantPressure,
        fmt("UNSUPPORTED: this looks like a constant-pressure (variable-speed) system: %d small pressure corrections "
            "and %d pressure-switch cycles in the last 6 h. Tank Pulse only reads pressure-switch systems, so it says "
            "nothing about this pump.",
            w.micro, w.cycles_vfd),
        kSrcTankPulse);

  // 3. Live pressure checks (only with a usable reading).
  if (signal_ok && low_since_ >= 0 && t - low_since_ >= rp_.low_hold_s) {
    const double thr = low_threshold();
    add(Level::Check, Code::LowPressure,
        fmt("Pressure has stayed below %.0f psi for %.0f min. The pump may not be starting or keeping up (dry well, "
            "failed pump or control, broken pipe, or a very large draw). If you have no water, call a licensed pump "
            "contractor.",
            thr, (t - low_since_) / 60.0),
        kSrcFranklinTrouble);
  }
  if (signal_ok && high_since_ >= 0 && t - high_since_ >= rp_.high_hold_s) {
    const double thr = high_threshold();
    add(Level::Check, Code::HighPressure,
        fmt("Pressure has stayed above %.0f psi for %.0f s. The pressure switch may not be cutting out (Franklin "
            "lists welded switch contacts under 'motor runs continuously'). If it keeps climbing toward the "
            "relief-valve setting, switch the pump breaker off and call a licensed pump contractor.",
            thr, t - high_since_),
        kSrcFranklinTrouble);
  }
  // A working pressure switch stops the pump at its cut-out, so pressure held
  // above it, or a run that ended above it, means the switch did not cut out.
  // This catches a stuck switch whose pressure levels off below the high_pressure
  // line: capped by the relief valve, or a pump dead-heading a few psi past cut-out.
  const double ref_out = ref_cut_out();
  if (!std::isnan(ref_out)) {
    const double thr = ref_out + rp_.above_margin_psi;
    const char* basis = baseline_.established ? "at baseline" : "while learning";
    const bool held = signal_ok && above_since_ >= 0 && t - above_since_ >= rp_.above_hold_s;
    if (held) {
      add(Level::Check, Code::AboveCutOut,
          fmt("Pressure has stayed above %.0f psi for %.0f min, more than %.0f psi above the %.0f psi cut-out this well "
              "had %s. A working pressure switch stops the pump at cut-out, so the switch may be stuck closed with the "
              "pump running against the relief valve or a closed system (Franklin lists welded switch contacts under "
              "'motor runs continuously'). Compare with the tank gauge. If the gauge agrees and the pump runs without "
              "stopping, or the relief valve is letting water out, switch the pump breaker off and call a licensed "
              "pump contractor. If the switch was adjusted on purpose, start a new baseline.",
              thr, (t - above_since_) / 60.0, rp_.above_margin_psi, ref_out, basis),
          kSrcFranklinTrouble);
    } else if (!std::isnan(w.max_cut_out) && w.max_cut_out > thr) {
      add(Level::Check, Code::AboveCutOut,
          fmt("A pump run in the last 24 h reached %.1f psi, more than %.0f psi above the %.0f psi cut-out this well "
              "had %s. A working pressure switch stops the pump at cut-out, so the switch may have stuck, even if only "
              "once. Watch the tank gauge during the next pump run: if the pump keeps running past the usual cut-out, "
              "switch the pump breaker off and call a licensed pump contractor. If the switch was adjusted on purpose, "
              "start a new baseline.",
              w.max_cut_out, rp_.above_margin_psi, ref_out, basis),
          kSrcFranklinTrouble);
    }
  }

  // 4. Cycle checks over the last 24 h.
  if (w.long_run)
    add(Level::Check, Code::LongRun,
        "The pump ran more than 30 minutes without a normal cut-out in the last 24 h. Long irrigation can do this; "
        "otherwise Franklin's troubleshooting table lists low water level, a leak, a worn pump or a stuck check valve.",
        kSrcFranklinTrouble);
  if (w.starts > lim.max_starts_per_24h)
    add(Level::Check, Code::ShortCycleStarts,
        fmt("%d pump starts in the last 24 h, above the limit of %d per 24 h (%s). Franklin lists a waterlogged tank, "
            "a leak, a stuck check valve and the pressure switch as causes of too-frequent starts.",
            w.starts, lim.max_starts_per_24h, lim.label),
        lim.source);
  if (w.runs_n >= 3 && w.median_run_s < lim.min_run_s)
    add(Level::Check, Code::ShortRun,
        fmt("Typical pump run in the last 24 h is %.0f s (%d runs), under the %d s minimum run time. Too-short runs "
            "usually mean the tank is too small or has lost its air charge.",
            w.median_run_s, w.runs_n, lim.min_run_s),
        lim.source);
  const double quiet_thr = quiet_threshold();
  const double quiet_since = std::max(w.last_start_t, continuous_since_);
  if (signal_ok && w.coverage_s >= rp_.day_s && w.starts == 0 && !constant_pressure) {
    add(Level::Check, Code::NoCycles,
        "No pump cycles in the last 24 h. That is normal only if no water was used. Otherwise the sensor may be "
        "valved off from the tank or its port blocked, or the pump is not starting or is running without stopping.",
        kSrcTankPulse);
  } else if (signal_ok && quiet_thr > 0 && !constant_pressure && !det_.pump_running() && continuous_since_ >= 0 &&
             w.coverage_s >= quiet_thr && t - quiet_since >= quiet_thr) {
    add(Level::Check, Code::NoCycles,
        fmt("No pump start for %.1f h. While learning, the longest time between starts was %.1f h. That is normal "
            "only if no water was used. Otherwise the sensor may be valved off from the tank or its port blocked, or "
            "the pump is not starting or is running without stopping.",
            (t - quiet_since) / 3600.0, baseline_.max_quiet_s / 3600.0),
        kSrcTankPulse);
  }

  // 5. Trend checks against this well's own baseline.
  if (baseline_.established) {
    const Recent r = recent(t);
    // Setpoints from every complete cycle of the last 24 h (clean or not), so a
    // stuck switch or a pump that stalls below cut-out cannot hide behind old clean cycles.
    const bool moved_24h = w.setpoint_n >= 3 && (std::fabs(w.cut_in - baseline_.cut_in) > rp_.setpoint_tol_psi ||
                                                 std::fabs(w.cut_out - baseline_.cut_out) > rp_.setpoint_tol_psi);
    const bool moved_recent = r.n >= rp_.recent_min && (std::fabs(r.cut_in - baseline_.cut_in) > rp_.setpoint_tol_psi ||
                                                        std::fabs(r.cut_out - baseline_.cut_out) > rp_.setpoint_tol_psi);
    if (moved_24h || moved_recent) {
      const double ci = moved_24h ? w.cut_in : r.cut_in;
      const double co = moved_24h ? w.cut_out : r.cut_out;
      add(Level::Check, Code::SetpointsMoved,
          fmt("Cut-in/cut-out are now %.0f/%.0f psi; the baseline was %.0f/%.0f psi. The pressure switch was adjusted, "
              "is failing, or the sensor drifted. Re-zero the sensor (docs/calibration.md); if the switch was changed "
              "on purpose, start a new baseline. Trend checks are paused until then.",
              ci, co, baseline_.cut_in, baseline_.cut_out),
          kSrcTankPulse);
    } else if (r.n < rp_.recent_min || w.clean < 1) {
      add(Level::Incomplete, Code::IncompleteTrend,
          fmt("Only %d clean refills in the last 3 days (needs %d) and %d in the last 24 h (needs 1) to compare with "
              "the baseline.",
              r.n, rp_.recent_min, w.clean),
          kSrcTankPulse);
    } else if (r.run <= rp_.waterlogged_run_ratio * baseline_.run &&
               r.refill >= rp_.waterlogged_refill_ratio * baseline_.refill) {
      add(Level::Check, Code::Waterlogged,
          fmt("Waterlogged-tank signature: a clean refill now takes %.0f s (baseline %.0f s) and pressure rises %.1fx "
              "faster, while cut-in and cut-out are unchanged. Do not add air yourself: AMTROL warns that a tank whose "
              "cycle time dropped may be corroded inside and can rupture. Ask a licensed pump contractor to check the "
              "tank. That check is done with the power off and the tank drained; precharge is normally 2 psi below "
              "cut-in (38 psi for a 40/60 switch).",
              r.run, baseline_.run, r.refill / baseline_.refill),
          kSrcAmtrol);
    } else if (r.refill <= (1.0 - settings_.refill_decline_pct / 100.0) * baseline_.refill) {
      add(Level::Check, Code::RefillDecline,
          fmt("Refill rate is down %.0f%% (now %.3f psi/s, baseline %.3f psi/s), past the %.0f%% alert level. The "
              "pump's output or the water level is changing: check. A licensed pump contractor can measure flow and "
              "water level before anything is pulled.",
              100.0 * (1.0 - r.refill / baseline_.refill), r.refill, baseline_.refill,
              static_cast<double>(settings_.refill_decline_pct)),
          kSrcTankPulse);
    }
    if (est_t_ >= 0 && t - est_t_ < rp_.day_s)
      add(Level::Incomplete, Code::IncompleteTrend, "The baseline is less than a day old.", kSrcTankPulse);
  } else {
    add(Level::Info, Code::Learning,
        fmt("Learning this well: %d of %d clean refills and %d of %d days so far. Until a baseline exists Tank Pulse "
            "cannot say whether anything changed.",
            n_learn_, rp_.baseline_min_clean, learn_days(), rp_.baseline_min_days),
        kSrcTankPulse);
  }

  // 6. Completeness and housekeeping.
  if (signal_ok && w.coverage_s < rp_.day_s)
    add(Level::Incomplete, Code::IncompleteCoverage,
        fmt("Only %.1f h of continuous data since the last restart or sensor gap. Tank Pulse needs 24 h of unbroken "
            "data before it can say 'no change'.",
            std::floor(w.coverage_s / 360.0) / 10.0),
        kSrcTankPulse);
  if (!cycle_log_ || cycle_log_->capacity() == 0 || !day_log_ || day_log_->capacity() == 0)
    add(Level::Check, Code::StorageError,
        "Storage error: cycle history and day summaries are not being saved, so no baseline can be learned and "
        "nothing can be compared. Re-flash the firmware; if it persists, the board's flash may be failing.",
        kSrcChecks);
  else if (cycle_log_->failed_appends() + day_log_->failed_appends() > 0)
    add(Level::Check, Code::StorageError,
        fmt("Storage error: %u record%s could not be saved to flash since the last restart, so the history has holes. "
            "If this keeps happening after a restart, the board's flash may be failing.",
            static_cast<unsigned>(cycle_log_->failed_appends() + day_log_->failed_appends()),
            cycle_log_->failed_appends() + day_log_->failed_appends() == 1 ? "" : "s"),
        kSrcChecks);
  if (!settings_.cal.zeroed)
    add(Level::Info, Code::NotZeroed,
        "Sensor not zeroed yet: absolute psi may be off by a few psi. Trends still work. See docs/calibration.md.",
        kSrcTankPulse);
  if (!clock_set_)
    add(Level::Info, Code::ClockNotSet, "Device clock not set. Opening this page from a phone or computer sets it.",
        kSrcTankPulse);

  // Overall state. There is no OK state.
  bool any_unknown = false, any_check = false, any_incomplete = false;
  for (const Finding& f : a.findings) {
    if (f.level == Level::Unknown && f.code != Code::ConstantPressure) any_unknown = true;
    if (f.level == Level::Check) any_check = true;
    if (f.level == Level::Incomplete) any_incomplete = true;
  }
  int n_check = 0;
  for (const Finding& f : a.findings)
    if (f.level == Level::Check) ++n_check;
  if (any_unknown) {
    a.overall = Overall::Unknown;
    a.headline = "UNKNOWN: Tank Pulse cannot vouch for the well right now";
  } else if (any_check) {
    // A check outranks "unsupported": low/high pressure and long runs matter on any system.
    a.overall = Overall::Check;
    a.headline = fmt("CHECK: %d item%s need%s a look", n_check, n_check == 1 ? "" : "s", n_check == 1 ? "s" : "");
  } else if (constant_pressure) {
    a.overall = Overall::Unsupported;
    a.headline = "UNSUPPORTED: constant-pressure system. Tank Pulse cannot judge this pump";
  } else if (!baseline_.established) {
    a.overall = Overall::Learning;
    a.headline = "LEARNING: no baseline yet. This is not an all-clear";
  } else if (any_incomplete) {
    a.overall = Overall::Unknown;
    a.headline = "UNKNOWN: not enough recent data to say whether anything changed";
  } else {
    const double since = std::max(continuous_since_, est_t_);
    const int days = static_cast<int>(std::floor((t - since) / rp_.day_s));
    if (days < 1) {
      a.overall = Overall::Unknown;
      a.headline = "UNKNOWN: not enough recent data to say whether anything changed";
    } else {
      a.overall = Overall::NoChange;
      a.no_change_days = days;
      a.headline = fmt("No change seen in the last %d day%s", days, days == 1 ? "" : "s");
    }
  }
  return a;
}

}  // namespace tp
