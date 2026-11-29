// Red-team tests: every path that could make the device look reassuring when it
// should not. The reassuring outputs are the NO_CHANGE_SEEN state, a pressure
// shown as current, a count of 0 checks, and LEARNING (neutral, never "fine").
// Each test feeds an input that could fake one of them and asserts it does not.
#include <unity.h>

#include <string>

#include "report.h"
#include "wellsim.h"

using namespace wellsim;
using tp::Code;
using tp::Level;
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
#define ASSERT_STATE(a, st) TEST_ASSERT_EQUAL_MESSAGE((int)(st), (int)(a).overall, dump(a).c_str())
#define ASSERT_HAS(a, c) TEST_ASSERT_TRUE_MESSAGE(has((a), (c)), dump(a).c_str())
#define ASSERT_NOT_BEST(a) TEST_ASSERT_TRUE_MESSAGE((a).overall != Overall::NoChange, dump(a).c_str())

static tp::Settings motor_1_5() {
  tp::Settings s;
  s.motor = tp::MotorClass::OnePhase1To5_5;
  return s;
}

// A well with a baseline that currently shows the best state.
static void healthy(Runner* r) {
  r->begin(motor_1_5());
  r->run(9 * kDay);
  ASSERT_STATE(r->assess(), Overall::NoChange);
}

static void test_no_samples_ever_is_unknown() {
  tp::RamStore cs(48 * 64), ds(64 * 16);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord)), dl(&ds, sizeof(tp::DayRecord));
  cl.begin();
  dl.begin();
  tp::Monitor m(&cl, &dl);
  m.begin(1, tp::Settings(), tp::Baseline());
  tp::Assessment a = m.assess(0.0);
  ASSERT_STATE(a, Overall::Unknown);
  a = m.assess(10 * kDay);
  ASSERT_STATE(a, Overall::Unknown);
  const std::string js = tp::status_json(m, 100.0);
  TEST_ASSERT_TRUE(js.find("\"pressure_psi\":null") != std::string::npos);
  TEST_ASSERT_TRUE(js.find("\"state\":\"UNKNOWN\"") != std::string::npos);
}

static void test_logger_frozen_is_stale_unknown() {
  Runner r(WellParams(), 21);
  healthy(&r);
  r.feeding = false;  // firmware loop stopped delivering samples
  r.run(5.0);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Unknown);
  ASSERT_HAS(a, Code::Stale);
  const std::string js = tp::status_json(r.mon, r.uptime());
  TEST_ASSERT_TRUE(js.find("\"pressure_psi\":null") != std::string::npos);
  TEST_ASSERT_TRUE(js.find("\"sensor_status\":\"stale\"") != std::string::npos);
}

static void run_with_raw_fault(tp::RawSample (*mk)(const tp::RawSample&, double p), tp::SampleStatus expect,
                               tp::SampleStatus also = tp::SampleStatus::NoData,
                               Overall want = Overall::Unknown) {
  Runner r(WellParams(), 22);
  healthy(&r);
  r.fault = [mk](double, double p, const tp::RawSample& raw) { return mk(raw, p); };
  r.run(1.0);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, want);
  if (want == Overall::Check) {
    // The signal finding itself is the CHECK, so it cannot vanish when other checks reset.
    bool signal_check = false;
    for (const auto& f : a.findings)
      if (f.code == Code::Signal && f.level == Level::Check) signal_check = true;
    TEST_ASSERT_TRUE_MESSAGE(signal_check, dump(a).c_str());
  }
  const bool match = r.mon.live_status() == expect || r.mon.live_status() == also;
  TEST_ASSERT_TRUE_MESSAGE(match, tp::sample_status_code(r.mon.live_status()));
  TEST_ASSERT_TRUE(std::isnan(r.mon.live_pressure()));
}

static void test_adc_not_answering_is_unknown() {
  run_with_raw_fault([](const tp::RawSample& raw, double) { tp::RawSample x = raw; x.adc_ok = false; return x; },
                     tp::SampleStatus::AdcError);
}
static void test_supply_low_is_unknown() {
  run_with_raw_fault([](const tp::RawSample&, double p) { return tp::counts_for(p, 4.3, tp::Calibration()); },
                     tp::SampleStatus::SupplyLow);
}
static void test_supply_high_is_unknown() {
  run_with_raw_fault([](const tp::RawSample&, double p) { return tp::counts_for(p, 5.7, tp::Calibration()); },
                     tp::SampleStatus::SupplyHigh);
}
// A signal at the supply rail is a short, a sensor fault, or real over-pressure
// (the MIP drives 97.5 % of supply for both): it reads CHECK, never just UNKNOWN.
static void test_signal_shorted_to_supply_is_check() {
  run_with_raw_fault([](const tp::RawSample& raw, double) { tp::RawSample x = raw; x.sig_counts = raw.sup_counts; return x; },
                     tp::SampleStatus::RailHigh, tp::SampleStatus::NoData, Overall::Check);
}
static void test_over_range_is_check() {
  // Just above full scale reads AboveRange; far above it the output hits the rail.
  run_with_raw_fault([](const tp::RawSample&, double) {
                       const tp::Calibration c;
                       return tp::counts_for(1.06 * c.full_scale_psi, 5.15, c);
                     },
                     tp::SampleStatus::AboveRange, tp::SampleStatus::NoData, Overall::Check);
  run_with_raw_fault([](const tp::RawSample&, double) {
                       const tp::Calibration c;
                       return tp::counts_for(1.3 * c.full_scale_psi, 5.15, c);
                     },
                     tp::SampleStatus::RailHigh, tp::SampleStatus::AboveRange, Overall::Check);
}

static void test_short_glitch_keeps_coverage_long_gap_resets_it() {
  Runner r(WellParams(), 23);
  healthy(&r);
  double glitch_until = r.t + 3.0;
  r.fault = [&glitch_until](double t, double, const tp::RawSample& raw) {
    tp::RawSample x = raw;
    if (t < glitch_until) x.adc_ok = false;
    return x;
  };
  r.run(10.0);
  TEST_ASSERT_TRUE(r.mon.window(r.uptime()).coverage_s >= kDay - 1);
  ASSERT_STATE(r.assess(), Overall::NoChange);
  glitch_until = r.t + 6.0;
  r.run(10.0);
  TEST_ASSERT_TRUE(r.mon.window(r.uptime()).coverage_s < 10.0);
  const tp::Assessment a = r.assess();
  ASSERT_NOT_BEST(a);
  ASSERT_HAS(a, Code::IncompleteCoverage);
}

static void test_gap_during_pump_run_is_logged_not_dropped() {
  Runner r(WellParams(), 24);
  r.begin(motor_1_5());
  r.run(kDay);
  // Wait for the pump to start, let the detector confirm the rise, then unplug.
  while (!r.well.pump_on()) r.run(0.1);
  r.run(8.0);
  const uint32_t before = r.clog.last_seq();
  r.fault = [](double, double, const tp::RawSample& raw) { tp::RawSample x = raw; x.sig_counts = 0; return x; };
  r.run(10.0);
  TEST_ASSERT_TRUE(r.clog.last_seq() > before);
  tp::CycleRecord c;
  TEST_ASSERT_TRUE(r.clog.read_seq(r.clog.last_seq(), &c));
  TEST_ASSERT_TRUE(c.flags & tp::kCycleInterrupted);
  TEST_ASSERT_TRUE(std::isnan(c.cut_out));
}

static void test_dead_pump_low_pressure_check() {
  Runner r(WellParams(), 25);
  healthy(&r);
  r.well.params().pump_dead = true;
  r.run(kDay);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::LowPressure);
}

static void test_dead_pump_on_fresh_install_low_pressure_check() {
  WellParams wp;
  wp.pump_dead = true;
  Runner r(wp, 26);
  r.demand_scale = 3.0;
  r.begin(motor_1_5());
  r.run(kDay);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::LowPressure);
}

static void test_pump_that_cannot_reach_cut_out_long_run() {
  Runner r(WellParams(), 27);
  healthy(&r);
  r.well.params().shutoff_psi = 55.0;  // worn pump: shut-off head below the 60 psi cut-out
  // Once the pump has run 30 min without stopping, the best state must never come back.
  double on_since = -1;
  bool failed = false, saw_long_run = false;
  for (int m = 0; m < 3 * 24 * 60; ++m) {
    r.run(60);
    if (r.well.pump_on()) {
      if (on_since < 0) on_since = r.t;
      if (r.t - on_since > 1800) failed = true;
    } else {
      on_since = -1;
    }
    const tp::Assessment a = r.assess();
    if (has(a, Code::LongRun)) saw_long_run = true;
    if (failed && m % 30 == 0) {
      ASSERT_NOT_BEST(a);
      TEST_ASSERT_TRUE_MESSAGE(a.overall == Overall::Check, dump(a).c_str());
    }
  }
  TEST_ASSERT_TRUE(failed);
  TEST_ASSERT_TRUE(saw_long_run);
}

static void test_pressure_switch_stuck_closed_high_pressure() {
  Runner r(WellParams(), 28);
  healthy(&r);
  r.well.params().switch_stuck = true;
  bool failed = false, saw_high = false;
  for (int m = 0; m < 3 * 24 * 60; ++m) {
    r.run(60);
    if (r.well.pressure() > 75) failed = true;
    const tp::Assessment a = r.assess();
    if (has(a, Code::HighPressure)) saw_high = true;
    if (failed && m % 30 == 0) {
      ASSERT_NOT_BEST(a);
      TEST_ASSERT_TRUE_MESSAGE(a.overall == Overall::Check, dump(a).c_str());
    }
  }
  TEST_ASSERT_TRUE(failed);
  TEST_ASSERT_TRUE(saw_high);
  ASSERT_HAS(r.assess(), Code::HighPressure);
}

static void test_no_water_use_is_check_not_best() {
  Runner r(WellParams(), 29);
  healthy(&r);
  r.demand_scale = 0.0;  // house empty, or the sensor valved off
  r.run(25 * 3600);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::NoCycles);
}

static void test_reboot_needs_fresh_24h_before_best_state() {
  Runner r(WellParams(), 30);
  healthy(&r);
  const tp::Baseline b = r.mon.baseline();
  const uint32_t cycles_before = r.clog.last_seq();
  r.reboot(2, motor_1_5(), b);
  TEST_ASSERT_EQUAL(cycles_before, r.clog.last_seq());  // log survived the reboot
  r.run(12 * 3600);
  tp::Assessment a = r.assess();
  ASSERT_NOT_BEST(a);
  ASSERT_HAS(a, Code::IncompleteCoverage);
  r.run(13 * 3600);
  a = r.assess();
  ASSERT_STATE(a, Overall::NoChange);
  TEST_ASSERT_EQUAL(1, a.no_change_days);
}

static void test_unknown_motor_uses_strictest_limit() {
  WellParams wp;
  wp.tank_gal = 14.0;  // about 3.6 gal drawdown: roughly 70-90 starts a day
  Runner r(wp, 31);
  r.begin(tp::Settings());  // motor not set
  r.run(kDay + 600);
  tp::Assessment a = r.assess();
  const tp::Monitor::Window w = r.mon.window(r.uptime());
  TEST_ASSERT_TRUE_MESSAGE(w.starts > 50 && w.starts <= 100, std::to_string(w.starts).c_str());
  ASSERT_HAS(a, Code::ShortCycleStarts);
  // The same well with the motor set to 1-5.5 hp single-phase is under its 100/day limit.
  Runner r2(wp, 31);
  r2.begin(motor_1_5());
  r2.run(kDay + 600);
  TEST_ASSERT_FALSE(has(r2.assess(), Code::ShortCycleStarts));
}

static void test_setpoint_change_is_check_not_best() {
  Runner r(WellParams(), 32);
  healthy(&r);
  r.well.params().cut_in = 30.0;
  r.well.params().cut_out = 50.0;
  r.run(3 * kDay);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::SetpointsMoved);
}

static void test_zero_calibration_refuses_pressurized_system() {
  Runner r(WellParams(), 33);
  r.begin(motor_1_5());
  r.run(3600);
  const std::string why = r.mon.calibrate_zero(r.uptime());
  TEST_ASSERT_TRUE_MESSAGE(why.find("does not look like 0 psi") != std::string::npos || why.find("steady") != std::string::npos,
                           why.c_str());
  TEST_ASSERT_FALSE(r.mon.settings().cal.zeroed);
}

static void test_zero_and_span_calibration_restart_baseline() {
  Runner r(WellParams(), 34);
  healthy(&r);
  // Drained system: transducer sees 0 psi (with a small offset error).
  r.fault = [](double, double, const tp::RawSample&) {
    static Rng n(5);
    return tp::counts_for(0.8 + 0.05 * n.normal(), 5.15, tp::Calibration());
  };
  r.run(15.0);
  TEST_ASSERT_EQUAL_STRING("", r.mon.calibrate_zero(r.uptime()).c_str());
  TEST_ASSERT_TRUE(r.mon.settings().cal.zeroed);
  TEST_ASSERT_FALSE(r.mon.baseline().established);  // calibration change restarts learning
  TEST_ASSERT_TRUE(r.mon.baseline_dirty());
  r.run(1.0);
  TEST_ASSERT_FLOAT_WITHIN(0.3, 0.0, r.mon.live_pressure());
  ASSERT_NOT_BEST(r.assess());
  // Span: steady 50 psi on the sensor, gauge says 52.
  r.fault = [](double, double, const tp::RawSample&) {
    static Rng n(6);
    tp::Calibration c;
    return tp::counts_for(50.8 + 0.05 * n.normal(), 5.15, c);
  };
  r.run(15.0);
  TEST_ASSERT_TRUE(r.mon.calibrate_span(r.uptime(), 80.0).find("25%") != std::string::npos);
  TEST_ASSERT_EQUAL_STRING("", r.mon.calibrate_span(r.uptime(), 52.0).c_str());
  r.run(1.0);
  TEST_ASSERT_FLOAT_WITHIN(0.3, 52.0, r.mon.live_pressure());
}

static void test_outputs_never_say_ok() {
  Runner r(WellParams(), 35);
  healthy(&r);
  std::string all = tp::status_json(r.mon, r.uptime()) + tp::days_json(r.mon, r.uptime(), 30);
  tp::cycles_csv(r.mon, [&all](const std::string& l) { all += l; });
  tp::days_csv(r.mon, r.uptime(), [&all](const std::string& l) { all += l; });
  for (const char* bad : {"\"OK\"", ",OK,", "\"ok\"", "healthy", "\"state\":\"OK", "all clear", "All clear"})
    TEST_ASSERT_TRUE_MESSAGE(all.find(bad) == std::string::npos, bad);
  TEST_ASSERT_TRUE(all.find("NO_CHANGE_SEEN") != std::string::npos);
  TEST_ASSERT_TRUE(all.find("nan") == std::string::npos);
  TEST_ASSERT_TRUE(all.find("inf") == std::string::npos || all.find("inf") == all.find("info"));
}

static void test_learning_is_never_reported_as_best_even_when_quiet() {
  Runner r(WellParams(), 36);
  r.begin(motor_1_5());
  for (int h = 0; h < 6 * 24; ++h) {
    r.run(3600);
    ASSERT_NOT_BEST(r.assess());
  }
}

static void test_storage_failure_is_check_never_best() {
  tp::RamStore tiny(4);  // too small for one slot: like a missing flash partition
  tp::RecordLog cl(&tiny, sizeof(tp::CycleRecord)), dl(&tiny, sizeof(tp::DayRecord));
  cl.begin();
  dl.begin();
  tp::Monitor m(&cl, &dl);
  tp::Baseline b;  // even with a baseline restored from NVS
  b.established = 1;
  b.refill = 0.24f;
  b.run = 100;
  b.cut_in = 40;
  b.cut_out = 60;
  m.begin(1, motor_1_5(), b);
  Well w{WellParams()};
  Household h(3);
  Rng n(4);
  double t = 0;
  for (int i = 0; i < 3 * 864000; ++i) {
    t += 0.1;
    w.step(0.1, h.demand(t, 0.1));
    m.on_sample(t, tp::counts_for(w.pressure() + 0.1 * n.normal(), 5.15, tp::Calibration()));
  }
  const tp::Assessment a = m.assess(t);
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::StorageError);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_no_samples_ever_is_unknown);
  RUN_TEST(test_logger_frozen_is_stale_unknown);
  RUN_TEST(test_adc_not_answering_is_unknown);
  RUN_TEST(test_supply_low_is_unknown);
  RUN_TEST(test_supply_high_is_unknown);
  RUN_TEST(test_signal_shorted_to_supply_is_check);
  RUN_TEST(test_over_range_is_check);
  RUN_TEST(test_short_glitch_keeps_coverage_long_gap_resets_it);
  RUN_TEST(test_gap_during_pump_run_is_logged_not_dropped);
  RUN_TEST(test_dead_pump_low_pressure_check);
  RUN_TEST(test_dead_pump_on_fresh_install_low_pressure_check);
  RUN_TEST(test_pump_that_cannot_reach_cut_out_long_run);
  RUN_TEST(test_pressure_switch_stuck_closed_high_pressure);
  RUN_TEST(test_no_water_use_is_check_not_best);
  RUN_TEST(test_reboot_needs_fresh_24h_before_best_state);
  RUN_TEST(test_unknown_motor_uses_strictest_limit);
  RUN_TEST(test_setpoint_change_is_check_not_best);
  RUN_TEST(test_zero_calibration_refuses_pressurized_system);
  RUN_TEST(test_zero_and_span_calibration_restart_baseline);
  RUN_TEST(test_outputs_never_say_ok);
  RUN_TEST(test_learning_is_never_reported_as_best_even_when_quiet);
  RUN_TEST(test_storage_failure_is_check_never_best);
  return UNITY_END();
}
