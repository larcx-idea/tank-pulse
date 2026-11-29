// Regression tests built from the independent review's repro cases: faults
// whose pressure never crosses the high_pressure line (baseline cut-out + 10 psi)
// and so used to read "No change seen" for hours.
//   (a) Pressure switch stuck closed with the relief valve capping the tank a few
//       psi above cut-out (review: 50/70 switch, 75 psi relief: 1404 of 1404
//       minutes at relief read NO_CHANGE_SEEN).
//   (b) Switch stuck closed on a pump whose shut-off (dead-head) pressure is only
//       6-8 psi above cut-out: the pump runs non-stop against a closed system
//       (review: 470 minutes of "no change seen" before sawtooth_lost).
//   (c) Gauge port blocked: the sensor sees a frozen pressure with normal noise
//       (review: "no change seen" up to 23 h after the clog).
//   (d) Water in the transducer connector (review of the install guide: the BOM
//       had no cable seals for the sealed Metri-Pack housing).
#include <unity.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "report.h"
#include "wellsim.h"

using namespace wellsim;
using tp::Code;
using tp::Overall;

void setUp() {}
void tearDown() {}

static const double kDay = 86400.0;

static bool has(const tp::Assessment& a, Code c) {
  for (const auto& f : a.findings)
    if (f.code == c) return true;
  return false;
}
static std::string dump(const tp::Assessment& a) {
  std::string s = std::string(tp::overall_code(a.overall)) + " | " + a.headline;
  for (const auto& f : a.findings) s += "\n  [" + std::string(tp::level_code(f.level)) + "] " + tp::finding_code(f.code) + ": " + f.msg;
  return s;
}
static tp::Settings motor_1_5() {
  tp::Settings s;
  s.motor = tp::MotorClass::OnePhase1To5_5;
  return s;
}

// (a) Switch stuck closed; the relief valve holds the tank at `relief` psi.
static void stuck_switch_at_relief(double cin, double cout, double relief, uint64_t seed) {
  WellParams p;
  p.cut_in = cin;
  p.cut_out = cout;
  p.precharge_psi = cin - 2;
  p.relief_psi = relief;
  Runner r(p, seed);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  r.well.params().switch_stuck = true;
  int at_relief_min = 0, best_min = 0, not_check_min = 0;
  double first_relief_t = -1;
  for (int m = 0; m < 30 * 60; ++m) {
    r.run(60);
    if (first_relief_t < 0 && r.well.relieving()) first_relief_t = r.t;
    if (first_relief_t < 0 || r.t - first_relief_t < 60) continue;  // allow the first minute at relief
    ++at_relief_min;
    const tp::Assessment a = r.assess();
    if (a.overall == Overall::NoChange) ++best_min;
    if (a.overall != Overall::Check || !(has(a, Code::AboveCutOut) || has(a, Code::HighPressure))) {
      if (not_check_min == 0) TEST_MESSAGE(dump(a).c_str());
      ++not_check_min;
    }
  }
  char msg[200];
  snprintf(msg, sizeof msg, "%g/%g switch stuck, relief %g psi: %d minutes at relief, NO_CHANGE %d, not CHECK %d", cin,
           cout, relief, at_relief_min, best_min, not_check_min);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(at_relief_min > 20 * 60);
  TEST_ASSERT_EQUAL(0, best_min);
  TEST_ASSERT_EQUAL(0, not_check_min);
}

static void test_stuck_switch_50_70_relief_75() {
  // The review's failing case: relief only 5 psi above cut-out, under the 80 psi high_pressure line.
  stuck_switch_at_relief(50, 70, 75, 28);
}
static void test_stuck_switch_40_60_relief_75() { stuck_switch_at_relief(40, 60, 75, 28); }
static void test_stuck_switch_30_50_relief_75() { stuck_switch_at_relief(30, 50, 75, 28); }

static void test_above_cut_out_message_names_the_switch() {
  WellParams p;
  p.cut_in = 50;
  p.cut_out = 70;
  p.precharge_psi = 48;
  p.relief_psi = 75;
  Runner r(p, 28);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  r.well.params().switch_stuck = true;
  // Run until the stuck pump has held the tank at the relief setting for 10 minutes
  // (the next pump start may be hours away at night).
  int relieving_min = 0;
  for (int m = 0; m < 30 * 60 && relieving_min < 10; ++m) {
    r.run(60);
    relieving_min = r.well.relieving() ? relieving_min + 1 : 0;
  }
  TEST_ASSERT_EQUAL(10, relieving_min);
  const tp::Assessment a = r.assess();
  bool named = false;
  for (const auto& f : a.findings)
    if (f.code == Code::AboveCutOut && f.msg.find("stuck closed") != std::string::npos &&
        f.msg.find("licensed pump contractor") != std::string::npos && f.msg.find("tank gauge") != std::string::npos)
      named = true;
  TEST_ASSERT_TRUE_MESSAGE(named, dump(a).c_str());
  TEST_ASSERT_FALSE_MESSAGE(has(a, Code::HighPressure), dump(a).c_str());  // 75 psi is under the 80 psi line
}

// (b) Switch stuck closed, pump dead-heads a few psi above cut-out.
static void stuck_switch_dead_head(double shutoff, uint64_t seed) {
  WellParams p;
  p.shutoff_psi = shutoff;
  Runner r(p, seed);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  r.well.params().switch_stuck = true;
  double on_since = -1, pmax = 0;
  int best_after = 0, minutes_after = 0, first_check = -1;
  for (int m = 0; m < 30 * 60; ++m) {
    r.run(60);
    pmax = std::max(pmax, r.well.pressure());
    if (r.well.pump_on() && on_since < 0) on_since = r.t;
    const tp::Assessment a = r.assess();
    if (first_check < 0 && on_since >= 0 && a.overall == Overall::Check) first_check = static_cast<int>((r.t - on_since) / 60);
    // Once the first CHECK has shown (at most 15 minutes into the stuck run), the best state must never come back.
    if (first_check >= 0) {
      ++minutes_after;
      if (a.overall == Overall::NoChange) {
        if (best_after == 0) TEST_MESSAGE(dump(a).c_str());
        ++best_after;
      }
    }
  }
  char msg[220];
  snprintf(msg, sizeof msg, "40/60, shut-off %g psi, switch stuck: first CHECK %d min after the stuck run began; "
           "NO_CHANGE in %d of the %d minutes after it; max %.1f psi", shutoff, first_check, best_after, minutes_after, pmax);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(r.well.pump_on());
  TEST_ASSERT_TRUE(first_check >= 0 && first_check <= 15);
  TEST_ASSERT_EQUAL(0, best_after);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::Check, (int)r.assess().overall, dump(r.assess()).c_str());
}
static void test_stuck_switch_dead_head_66() { stuck_switch_dead_head(66, 31); }
static void test_stuck_switch_dead_head_68() { stuck_switch_dead_head(68, 31); }

// (d) Review repro: a runaway stuck switch with no relief valve drives the tank
// past the transducer's range. The above-range reading used to be UNKNOWN only,
// and it reset the high_pressure / above_cut_out timers, so the CHECK findings
// disappeared and the page showed the less urgent "UNKNOWN: cannot vouch".
static void test_over_pressure_past_sensor_range_stays_check() {
  WellParams p;
  p.relief_psi = 0;      // no working relief valve
  p.shutoff_psi = 220;   // the pump can push far past the 150 psi sensor
  Runner r(p, 33);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  // The Honeywell MIP holds its output at 97.5 % of supply past its range (datasheet Figure 2, Table 7).
  r.fault = [](double, double, const tp::RawSample& raw) {
    tp::RawSample x = raw;
    const double cap = 0.975 * raw.sup_counts;
    if (x.sig_counts > cap) x.sig_counts = static_cast<int16_t>(cap);
    return x;
  };
  r.well.params().switch_stuck = true;
  const double fs = r.mon.settings().cal.full_scale_psi;
  double on_since = -1;
  int first_check = -1, not_check_after = 0, minutes_past_range = 0;
  for (int m = 0; m < 12 * 60; ++m) {
    r.run(60);
    if (r.well.pump_on() && on_since < 0) on_since = r.t;
    const tp::Assessment a = r.assess();
    if (first_check < 0 && on_since >= 0 && a.overall == Overall::Check) first_check = static_cast<int>((r.t - on_since) / 60);
    if (first_check >= 0 && a.overall != Overall::Check) {
      if (not_check_after == 0) TEST_MESSAGE(dump(a).c_str());
      ++not_check_after;
    }
    if (r.well.pressure() > 1.1 * fs) {
      ++minutes_past_range;
      bool signal_check = false;
      for (const auto& f : a.findings)
        if (f.code == Code::Signal && f.level == tp::Level::Check && f.msg.find("breaker") != std::string::npos)
          signal_check = true;
      TEST_ASSERT_TRUE_MESSAGE(signal_check, dump(a).c_str());
    }
  }
  char msg[200];
  snprintf(msg, sizeof msg, "stuck switch, no relief valve, %.0f psi sensor: first CHECK %d min into the run; %d minutes "
           "past the sensor's range; %d minutes not CHECK after the first CHECK; final %.0f psi",
           fs, first_check, minutes_past_range, not_check_after, r.well.pressure());
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(first_check >= 0 && first_check <= 15);
  TEST_ASSERT_TRUE(minutes_past_range > 60);
  TEST_ASSERT_EQUAL(0, not_check_after);
}

// (c) Gauge port blocked after a baseline: frozen pressure with normal noise.
static void test_clogged_port_flagged_before_24h() {
  Runner r(WellParams(), 5);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  const double thr_h = r.mon.quiet_threshold() / 3600.0;
  const tp::Calibration cal = r.mon.settings().cal;
  const double frozen = r.well.pressure();
  Rng nz(7);
  r.fault = [&](double, double, const tp::RawSample&) { return tp::counts_for(frozen + 0.1 * nz.normal(), 5.15, cal); };
  int last_best_h = 0;
  for (int h = 1; h <= 30; ++h) {
    r.run(3600);
    if (r.assess().overall == Overall::NoChange) last_best_h = h;
  }
  char msg[200];
  snprintf(msg, sizeof msg, "clogged port: no-start window %.1f h (longest learning gap %.1f h); last NO_CHANGE %d h after the clog",
           thr_h, r.mon.baseline().max_quiet_s / 3600.0, last_best_h);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(thr_h >= 6.0 && thr_h < 24.0);
  TEST_ASSERT_TRUE(last_best_h <= static_cast<int>(thr_h) + 1);
  const tp::Assessment a = r.assess();
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::Check, (int)a.overall, dump(a).c_str());
  TEST_ASSERT_TRUE_MESSAGE(has(a, Code::NoCycles), dump(a).c_str());
}

// (d) Water in the transducer's connector. Honeywell's MIP datasheet (32354483
//     Issue H, p. 4) warns that improper or damaged connector seals "can
//     compromise ingress protection, leading to short circuits". A hard short
//     must never read as fine, and a leak that pulls the signal low enough to
//     move the learned cut-in/cut-out by more than 3 psi must reach CHECK.
static void test_wet_connector_short_is_unknown() {
  Runner r(WellParams(), 31);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  r.fault = [](double, double, const tp::RawSample& raw) { tp::RawSample x = raw; x.sig_counts = 0; return x; };
  int best_min = 0, not_unknown_min = 0;
  for (int m = 0; m < 6 * 60; ++m) {
    r.run(60);
    const tp::Assessment a = r.assess();
    if (a.overall == Overall::NoChange) ++best_min;
    if (a.overall != Overall::Unknown) {
      if (not_unknown_min == 0) TEST_MESSAGE(dump(a).c_str());
      ++not_unknown_min;
    }
  }
  TEST_ASSERT_EQUAL(0, best_min);
  TEST_ASSERT_EQUAL(0, not_unknown_min);
  TEST_ASSERT_TRUE(std::isnan(r.mon.live_pressure()));
  TEST_ASSERT_EQUAL((int)tp::SampleStatus::Disconnected, (int)r.mon.live_status());
}

struct LeakResult {
  int first_any_check_h = -1;  // hours until the first CHECK of any kind; -1 = never
  int first_check_h = -1;      // hours until CHECK with setpoints_moved; -1 = never
  int best_before_check = 0;   // hourly checks showing NO_CHANGE_SEEN before the first CHECK
  int best_after_check = 0;    // hourly checks showing NO_CHANGE_SEEN after the first CHECK
  std::string trace;           // first 24 hourly checks: first letter of each state
};

static LeakResult signal_scaled(double scale, uint64_t seed, int max_h) {
  Runner r(WellParams(), seed);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)r.assess().overall, dump(r.assess()).c_str());
  r.fault = [scale](double, double, const tp::RawSample& raw) {
    tp::RawSample x = raw;
    x.sig_counts = static_cast<int16_t>(raw.sig_counts * scale);
    return x;
  };
  LeakResult res;
  for (int h = 1; h <= max_h; ++h) {
    r.run(3600);
    const tp::Assessment a = r.assess();
    if (res.first_any_check_h < 0 && a.overall == Overall::Check) res.first_any_check_h = h;
    if (res.first_check_h < 0 && a.overall == Overall::Check && has(a, Code::SetpointsMoved)) res.first_check_h = h;
    if (a.overall == Overall::NoChange) ++(res.first_any_check_h < 0 ? res.best_before_check : res.best_after_check);
    if (h <= 24) res.trace += tp::overall_code(a.overall)[0];
  }
  return res;
}

static void test_wet_connector_leak_pulling_signal_low_reaches_check() {
  // 7 % low is about 4-5 psi at a 40/60 switch: the reading never reaches the learned cut-out.
  const LeakResult big = signal_scaled(0.93, 32, 48);
  // 2 % low is about 1.3 psi, inside every tolerance: documented as not caught (README).
  const LeakResult small = signal_scaled(0.98, 33, 48);
  char msg[360];
  snprintf(msg, sizeof msg, "signal pulled 7%% low: first CHECK after %d h, setpoints_moved after %d h, NO_CHANGE in %d "
           "hourly checks before the first CHECK and %d after; pulled 2%% low: first CHECK after %d h (-1 = never in "
           "48 h), NO_CHANGE in %d of 48 hourly checks",
           big.first_any_check_h, big.first_check_h, big.best_before_check, big.best_after_check,
           small.first_any_check_h, small.best_before_check + small.best_after_check);
  TEST_MESSAGE(msg);
  TEST_MESSAGE(("7% low, first 24 hourly states: " + big.trace).c_str());
  TEST_ASSERT_TRUE_MESSAGE(big.first_any_check_h >= 1 && big.first_any_check_h <= 3, msg);  // 2 h when written
  TEST_ASSERT_TRUE_MESSAGE(big.first_check_h >= 1 && big.first_check_h <= 26, msg);         // 22 h when written
  TEST_ASSERT_EQUAL(0, big.best_after_check);
}

// A deliberate switch adjustment upward reads CHECK (above_cut_out and
// setpoints_moved) until the owner starts a new baseline, and then clears.
static void test_switch_raised_on_purpose_clears_after_rebaseline() {
  Runner r(WellParams(), 12);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  r.well.params().cut_in = 50;
  r.well.params().cut_out = 70;
  r.run(kDay);
  tp::Assessment a = r.assess();
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::Check, (int)a.overall, dump(a).c_str());
  TEST_ASSERT_TRUE_MESSAGE(has(a, Code::AboveCutOut), dump(a).c_str());
  r.mon.rebaseline(r.uptime());
  r.run(10 * kDay);
  a = r.assess();
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::NoChange, (int)a.overall, dump(a).c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_stuck_switch_50_70_relief_75);
  RUN_TEST(test_stuck_switch_40_60_relief_75);
  RUN_TEST(test_stuck_switch_30_50_relief_75);
  RUN_TEST(test_above_cut_out_message_names_the_switch);
  RUN_TEST(test_stuck_switch_dead_head_66);
  RUN_TEST(test_stuck_switch_dead_head_68);
  RUN_TEST(test_over_pressure_past_sensor_range_stays_check);
  RUN_TEST(test_clogged_port_flagged_before_24h);
  RUN_TEST(test_wet_connector_short_is_unknown);
  RUN_TEST(test_wet_connector_leak_pulling_signal_low_reaches_check);
  RUN_TEST(test_switch_raised_on_purpose_clears_after_rebaseline);
  return UNITY_END();
}
