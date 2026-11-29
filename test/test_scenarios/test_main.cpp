// End-to-end replays of synthetic wells through the full Monitor.
// Scenarios: normal, short-cycling, waterlogged, slowing pump, unplugged sensor,
// stuck value, constant-pressure (VFD). Every scenario also asserts that the
// device never shows the best state ("no change seen") when it should not.
#include <unity.h>

#include <cstdio>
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
static int count_level(const tp::Assessment& a, Level l) {
  int n = 0;
  for (const auto& f : a.findings)
    if (f.level == l) ++n;
  return n;
}
static std::string dump(const tp::Assessment& a) {
  std::string s = std::string(tp::overall_code(a.overall)) + " | " + a.headline;
  for (const auto& f : a.findings) s += "\n  [" + std::string(tp::level_code(f.level)) + "] " + tp::finding_code(f.code) + ": " + f.msg;
  return s;
}
// Print the firmware's own wording, so the README examples can be checked with
// `pio test -e native -f test_scenarios -v`.
static void say(const char* scenario, const tp::Assessment& a, Code c) {
  for (const auto& f : a.findings)
    if (f.code == c) TEST_MESSAGE((std::string(scenario) + ": " + f.msg).c_str());
}
static void say_headline(const char* scenario, const tp::Assessment& a) {
  TEST_MESSAGE((std::string(scenario) + ": " + tp::overall_code(a.overall) + " | " + a.headline).c_str());
}
#define ASSERT_STATE(a, st) TEST_ASSERT_EQUAL_MESSAGE((int)(st), (int)(a).overall, dump(a).c_str())
#define ASSERT_HAS(a, c) TEST_ASSERT_TRUE_MESSAGE(has((a), (c)), dump(a).c_str())
#define ASSERT_NOT_HAS(a, c) TEST_ASSERT_FALSE_MESSAGE(has((a), (c)), dump(a).c_str())
#define ASSERT_NOT_BEST(a) TEST_ASSERT_TRUE_MESSAGE((a).overall != Overall::NoChange, dump(a).c_str())

static tp::Settings motor_1_5() {
  tp::Settings s;
  s.motor = tp::MotorClass::OnePhase1To5_5;
  return s;
}

// ---------------------------------------------------------------- normal
static void test_normal_counts_every_start_and_learns() {
  Runner r(WellParams(), 1);
  r.begin(motor_1_5());
  r.run(3600);
  tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Learning);
  ASSERT_HAS(a, Code::IncompleteCoverage);
  r.run(3 * kDay - 3600);
  a = r.assess();
  ASSERT_STATE(a, Overall::Learning);
  r.run(7 * kDay);
  a = r.assess();
  say_headline("normal well, day 10", a);
  ASSERT_STATE(a, Overall::NoChange);
  TEST_ASSERT_TRUE(a.no_change_days >= 1);
  TEST_ASSERT_EQUAL(0, count_level(a, Level::Check));
  // Every true pump start was logged (the last one may still be in progress).
  const long truth = r.well.starts();
  const long logged = static_cast<long>(r.clog.last_seq());
  TEST_ASSERT_TRUE_MESSAGE(logged == truth || logged == truth - 1, (std::to_string(truth) + " vs " + std::to_string(logged)).c_str());
  // Setpoints learned within 1 psi of the switch settings.
  TEST_ASSERT_FLOAT_WITHIN(1.0, 40.0, r.mon.detector().learned_cut_in());
  TEST_ASSERT_FLOAT_WITHIN(1.0, 60.0, r.mon.detector().learned_cut_out());
  // Day summaries were written, one per 24 h.
  TEST_ASSERT_EQUAL(10, (int)r.dlog.last_seq());
}

static void test_normal_no_false_checks_across_seeds() {
  for (uint64_t seed : {2ull, 3ull, 4ull}) {
    Runner r(WellParams(), seed);
    r.begin(motor_1_5());
    r.run(kDay);
    for (int i = 0; i < 9 * 4; ++i) {
      r.run(6 * 3600);
      const tp::Assessment a = r.assess();
      TEST_ASSERT_EQUAL_MESSAGE(0, count_level(a, Level::Check), dump(a).c_str());
      TEST_ASSERT_EQUAL_MESSAGE(0, count_level(a, Level::Unknown), dump(a).c_str());
    }
  }
}

// ---------------------------------------------------------------- short cycling
static void test_short_cycling_flags_starts_and_run_time() {
  WellParams wp;
  wp.tank_gal = 4.0;  // undersized tank: about 1 gal drawdown
  Runner r(wp, 5);
  r.demand_scale = 2.0;
  r.begin(motor_1_5());
  r.run(kDay + 600);
  const tp::Assessment a = r.assess();
  say("undersized tank", a, Code::ShortCycleStarts);
  say("undersized tank", a, Code::ShortRun);
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::ShortCycleStarts);
  ASSERT_HAS(a, Code::ShortRun);
  // The limit used is cited.
  bool cited = false;
  for (const auto& f : a.findings)
    if (f.code == Code::ShortCycleStarts && std::string(f.source).find("M1311") != std::string::npos) cited = true;
  TEST_ASSERT_TRUE(cited);
}

// ---------------------------------------------------------------- waterlogged
static void test_waterlogged_signature_after_baseline() {
  Runner r(WellParams(), 6);
  r.begin(motor_1_5());
  r.run(10 * kDay);
  ASSERT_STATE(r.assess(), Overall::NoChange);
  r.well.set_precharge(0.0);  // the tank has lost its air charge
  r.run(3 * kDay);
  const tp::Assessment a = r.assess();
  say("waterlogged tank, 3 days after", a, Code::Waterlogged);
  ASSERT_STATE(a, Overall::Check);
  ASSERT_HAS(a, Code::Waterlogged);
  ASSERT_NOT_HAS(a, Code::RefillDecline);
  // The message must steer the owner away from re-airing a tank themselves.
  bool warns = false;
  for (const auto& f : a.findings)
    if (f.code == Code::Waterlogged && f.msg.find("Do not add air yourself") != std::string::npos &&
        f.msg.find("2 psi below") != std::string::npos)
      warns = true;
  TEST_ASSERT_TRUE(warns);
}

// ---------------------------------------------------------------- slowing pump
static void test_slowing_pump_refill_decline() {
  Runner r(WellParams(), 7);
  r.begin(motor_1_5());
  tp::Assessment at14, at32;
  for (int h = 0; h < 32 * 24; ++h) {
    r.well.params().pump_factor = 1.0 - 0.01 * (r.t / kDay);  // 1 % per day
    r.run(3600);
    if (h == 14 * 24 - 1) at14 = r.assess();
  }
  at32 = r.assess();
  say_headline("slowing pump, day 14", at14);
  say("slowing pump, day 32", at32, Code::RefillDecline);
  ASSERT_NOT_HAS(at14, Code::RefillDecline);
  ASSERT_STATE(at14, Overall::NoChange);
  ASSERT_STATE(at32, Overall::Check);
  ASSERT_HAS(at32, Code::RefillDecline);
  ASSERT_NOT_HAS(at32, Code::Waterlogged);
  ASSERT_NOT_HAS(at32, Code::SetpointsMoved);
}

// ---------------------------------------------------------------- unplugged
static void test_unplugged_sensor_reads_unknown_then_needs_24h() {
  Runner r(WellParams(), 8);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  ASSERT_STATE(r.assess(), Overall::NoChange);
  bool unplugged = true;
  r.fault = [&unplugged](double, double, const tp::RawSample& raw) {
    if (!unplugged) return raw;
    tp::RawSample x = raw;
    x.sig_counts = 3;  // divider pulls the open input to about 0 V
    return x;
  };
  r.run(1.0);
  tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Unknown);
  ASSERT_HAS(a, Code::Signal);
  const std::string js = tp::status_json(r.mon, r.t);
  TEST_ASSERT_TRUE(js.find("\"pressure_psi\":null") != std::string::npos);
  TEST_ASSERT_TRUE(js.find("\"reading_usable\":false") != std::string::npos);
  TEST_ASSERT_TRUE(js.find("\"sensor_status\":\"disconnected\"") != std::string::npos);
  r.run(3600);
  ASSERT_STATE(r.assess(), Overall::Unknown);
  unplugged = false;
  r.run(12 * 3600);
  a = r.assess();
  ASSERT_NOT_BEST(a);
  ASSERT_HAS(a, Code::IncompleteCoverage);
  r.run(13 * 3600);
  ASSERT_STATE(r.assess(), Overall::NoChange);
}

// ---------------------------------------------------------------- stuck value
static void test_stuck_value_flatline_unknown() {
  Runner r(WellParams(), 9);
  r.begin(motor_1_5());
  r.run(9 * kDay);
  bool frozen = false;
  tp::RawSample held;
  r.fault = [&](double, double, const tp::RawSample& raw) {
    if (!frozen) {
      held = raw;
      frozen = true;
    }
    return held;
  };
  r.run(125.0);
  const tp::Assessment a = r.assess();
  ASSERT_STATE(a, Overall::Unknown);
  ASSERT_HAS(a, Code::Signal);
  TEST_ASSERT_EQUAL((int)tp::SampleStatus::Flatline, (int)r.mon.live_status());
}

// ---------------------------------------------------------------- VFD
static void test_constant_pressure_system_unsupported() {
  WellParams wp;
  wp.vfd = true;
  Runner r(wp, 10);
  r.begin(motor_1_5());
  bool seen_unsupported = false;
  for (int h = 0; h < 48; ++h) {
    r.run(3600);
    const tp::Assessment a = r.assess();
    ASSERT_NOT_BEST(a);
    if (h >= 12) ASSERT_STATE(a, Overall::Unsupported);
    if (a.overall == Overall::Unsupported) seen_unsupported = true;
  }
  TEST_ASSERT_TRUE(seen_unsupported);
  // It must not have mistaken the corrections for pump cycles or learned a baseline.
  TEST_ASSERT_FALSE(r.mon.baseline().established);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_normal_counts_every_start_and_learns);
  RUN_TEST(test_normal_no_false_checks_across_seeds);
  RUN_TEST(test_short_cycling_flags_starts_and_run_time);
  RUN_TEST(test_waterlogged_signature_after_baseline);
  RUN_TEST(test_slowing_pump_refill_decline);
  RUN_TEST(test_unplugged_sensor_reads_unknown_then_needs_24h);
  RUN_TEST(test_stuck_value_flatline_unknown);
  RUN_TEST(test_constant_pressure_system_unsupported);
  return UNITY_END();
}
