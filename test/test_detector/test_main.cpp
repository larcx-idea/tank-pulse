// Cycle detector on hand-built traces with known answers (2 Hz points, no noise).
#include <unity.h>

#include <cmath>
#include <vector>

#include "detector.h"

using namespace tp;

void setUp() {}
void tearDown() {}

struct Trace {
  CycleDetector det;
  std::vector<CycleEvent> cycles;
  std::vector<double> micro;
  double t = 0;
  double p = 60;
  void hold(double secs) { ramp(secs, 0.0); }
  void ramp(double secs, double rate) {
    const int n = static_cast<int>(std::lround(secs * 2));
    for (int i = 0; i < n; ++i) {
      t += 0.5;
      p += rate * 0.5;
      det.feed(t, p, &cycles, &micro);
    }
  }
  // fall 60 -> 40 at -0.1 psi/s, rise 40 -> 60 at 0.25 psi/s, hold 30 s
  void sawtooth() {
    ramp(200, -0.1);
    ramp(80, 0.25);
    hold(30);
  }
};

static void test_ideal_sawtooth() {
  Trace tr;
  tr.hold(30);
  for (int i = 0; i < 5; ++i) tr.sawtooth();
  tr.hold(60);
  TEST_ASSERT_EQUAL(5, (int)tr.cycles.size());
  TEST_ASSERT_EQUAL(0, (int)tr.micro.size());
  for (size_t i = 0; i < tr.cycles.size(); ++i) {
    const CycleEvent& c = tr.cycles[i];
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 40.0, c.cut_in);
    TEST_ASSERT_DOUBLE_WITHIN(0.3, 60.0, c.cut_out);
    TEST_ASSERT_DOUBLE_WITHIN(1.5, 80.0, c.pump_on_s);
    TEST_ASSERT_TRUE(c.flags & kCycleClean);
    TEST_ASSERT_DOUBLE_WITHIN(0.01, 0.25, c.refill_psi_s);
    if (i == 0) {
      TEST_ASSERT_TRUE(std::isnan(c.draw_s));
    } else {
      TEST_ASSERT_DOUBLE_WITHIN(2.0, 230.0, c.draw_s);  // 30 s hold + 200 s fall
    }
  }
  TEST_ASSERT_TRUE(tr.det.learned());
  TEST_ASSERT_DOUBLE_WITHIN(0.3, 40.0, tr.det.learned_cut_in());
  TEST_ASSERT_DOUBLE_WITHIN(0.3, 60.0, tr.det.learned_cut_out());
}

static void test_draw_that_ends_early_still_clean() {
  Trace tr;
  tr.hold(30);
  tr.ramp(200, -0.1);
  tr.ramp(40, 0.1);    // 40 -> 44 with a tap open
  tr.ramp(64, 0.25);   // 44 -> 60 after the tap closes: the late half is clean
  tr.hold(40);
  TEST_ASSERT_EQUAL(1, (int)tr.cycles.size());
  TEST_ASSERT_TRUE(tr.cycles[0].flags & kCycleClean);
  TEST_ASSERT_DOUBLE_WITHIN(0.01, 0.25, tr.cycles[0].refill_psi_s);
  TEST_ASSERT_DOUBLE_WITHIN(1.5, 104.0, tr.cycles[0].pump_on_s);
}

static void test_draw_ending_inside_late_half_is_not_clean() {
  Trace tr;
  tr.hold(30);
  tr.ramp(200, -0.1);
  tr.ramp(140, 0.1);   // 40 -> 54 with a tap open (past the midpoint)
  tr.ramp(24, 0.25);   // 54 -> 60
  tr.hold(40);
  TEST_ASSERT_EQUAL(1, (int)tr.cycles.size());
  TEST_ASSERT_FALSE(tr.cycles[0].flags & kCycleClean);
  TEST_ASSERT_TRUE(std::isnan(tr.cycles[0].refill_psi_s));
}

static void test_draw_after_cut_out_is_not_clean() {
  Trace tr;
  tr.hold(30);
  tr.ramp(200, -0.1);
  tr.ramp(80, 0.25);
  tr.ramp(60, -0.1);   // water still running after the pump stops
  tr.hold(30);
  TEST_ASSERT_EQUAL(1, (int)tr.cycles.size());
  TEST_ASSERT_TRUE(tr.cycles[0].flags & kCycleNoPlateau);
  TEST_ASSERT_FALSE(tr.cycles[0].flags & kCycleClean);
}

static void test_small_bumps_are_micro_rises_not_cycles() {
  Trace tr;
  tr.p = 50;
  tr.hold(30);
  for (int i = 0; i < 8; ++i) {
    tr.ramp(20, -0.15);  // -3 psi
    tr.ramp(6, 0.5);     // +3 psi
    tr.hold(60);
  }
  TEST_ASSERT_EQUAL(0, (int)tr.cycles.size());
  TEST_ASSERT_EQUAL(8, (int)tr.micro.size());
  TEST_ASSERT_FALSE(tr.det.learned());
}

static void test_stall_below_cut_out_is_one_run_not_two() {
  Trace tr;
  tr.hold(30);
  for (int i = 0; i < 3; ++i) tr.sawtooth();  // learn 40/60
  const size_t before = tr.cycles.size();
  tr.ramp(200, -0.1);
  tr.ramp(40, 0.25);   // 40 -> 50
  tr.hold(60);         // pump running against a draw: flat
  tr.ramp(40, 0.25);   // 50 -> 60 after the draw stops
  tr.hold(40);
  TEST_ASSERT_EQUAL(before + 1, tr.cycles.size());
  const CycleEvent& c = tr.cycles.back();
  TEST_ASSERT_TRUE(c.flags & kCycleStalled);
  TEST_ASSERT_FALSE(c.flags & kCycleClean);
  TEST_ASSERT_DOUBLE_WITHIN(1.5, 140.0, c.pump_on_s);
  TEST_ASSERT_DOUBLE_WITHIN(0.3, 60.0, c.cut_out);
}

static void test_long_run_then_continuation_is_not_a_new_start() {
  Trace tr;
  tr.hold(30);
  for (int i = 0; i < 3; ++i) tr.sawtooth();
  const size_t before = tr.cycles.size();
  tr.ramp(200, -0.1);
  tr.ramp(48, 0.25);    // 40 -> 52, then the pump cannot get higher
  tr.hold(2 * 3600);
  TEST_ASSERT_TRUE(tr.cycles.size() >= before + 2);
  TEST_ASSERT_TRUE(tr.cycles[before].flags & kCycleLongRun);
  TEST_ASSERT_FALSE(tr.cycles[before].flags & kCycleContinuation);
  for (size_t i = before + 1; i < tr.cycles.size(); ++i) TEST_ASSERT_TRUE(tr.cycles[i].flags & kCycleContinuation);
  TEST_ASSERT_TRUE(tr.det.pump_running());
}

static void test_reset_mid_rise_emits_interrupted() {
  Trace tr;
  tr.hold(30);
  tr.ramp(200, -0.1);
  tr.ramp(30, 0.25);
  TEST_ASSERT_TRUE(tr.det.pump_running());
  tr.det.reset(&tr.cycles);
  TEST_ASSERT_EQUAL(1, (int)tr.cycles.size());
  TEST_ASSERT_TRUE(tr.cycles[0].flags & kCycleInterrupted);
  TEST_ASSERT_TRUE(std::isnan(tr.cycles[0].cut_out));
  TEST_ASSERT_FALSE(tr.det.pump_running());
}

static void test_time_must_move_forward() {
  Trace tr;
  tr.hold(10);
  const double t = tr.t;
  tr.det.feed(t - 5, 80, &tr.cycles, &tr.micro);  // ignored
  tr.det.feed(t, 80, &tr.cycles, &tr.micro);      // ignored (same time)
  tr.hold(30);
  TEST_ASSERT_EQUAL(0, (int)tr.cycles.size());
  TEST_ASSERT_FALSE(tr.det.pump_running());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_ideal_sawtooth);
  RUN_TEST(test_draw_that_ends_early_still_clean);
  RUN_TEST(test_draw_ending_inside_late_half_is_not_clean);
  RUN_TEST(test_draw_after_cut_out_is_not_clean);
  RUN_TEST(test_small_bumps_are_micro_rises_not_cycles);
  RUN_TEST(test_stall_below_cut_out_is_one_run_not_two);
  RUN_TEST(test_long_run_then_continuation_is_not_a_new_start);
  RUN_TEST(test_reset_mid_rise_emits_interrupted);
  RUN_TEST(test_time_must_move_forward);
  return UNITY_END();
}
