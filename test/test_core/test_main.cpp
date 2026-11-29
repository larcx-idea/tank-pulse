// Unit tests: transducer model, sample classification, cited limits, helpers,
// the flash record log, and the JSON/CSV reports.
#include <unity.h>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "record_log.h"
#include "report.h"
#include "tp_core.h"
#include "wellsim.h"

using namespace tp;

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- transducer
static void test_round_trip_pressure() {
  for (double fs : {232.06, 150.0}) {
    for (bool ratio : {true, false}) {
      Calibration c;
      c.full_scale_psi = static_cast<float>(fs);
      c.ratiometric = ratio;
      for (double sup : {4.8, 5.0, 5.25}) {
        for (double p : {0.0, 20.0, 40.0, 60.0, 100.0, fs}) {
          const Conversion v = convert(counts_for(p, sup, c), c);
          TEST_ASSERT_EQUAL_MESSAGE((int)SampleStatus::Ok, (int)v.status, sample_status_code(v.status));
          // One ADC count is 0.25 mV at the sensor: 232 psi / 4 V -> about 0.015 psi.
          TEST_ASSERT_DOUBLE_WITHIN(0.05, p, v.pressure_psi);
          TEST_ASSERT_DOUBLE_WITHIN(0.01, sup, v.supply_v);
        }
      }
    }
  }
}

static void test_nominal_points_match_datasheet_line() {
  // 0.5 V = 0 psi and 4.5 V = full scale on a 5.000 V supply: 10 % to 90 % of the
  // supply (Honeywell MIP datasheet 32354483 Issue H, Figure 2). Default range 150 psi.
  Calibration c;
  TEST_ASSERT_EQUAL_FLOAT(150.0f, c.full_scale_psi);
  RawSample r;
  r.adc_ok = true;
  r.sup_counts = static_cast<int16_t>(std::lround(5.0 / 2 / kAdcVoltsPerCount));
  r.sig_counts = static_cast<int16_t>(std::lround(0.5 / 2 / kAdcVoltsPerCount));
  TEST_ASSERT_DOUBLE_WITHIN(0.02, 0.0, convert(r, c).pressure_psi);
  r.sig_counts = static_cast<int16_t>(std::lround(4.5 / 2 / kAdcVoltsPerCount));
  TEST_ASSERT_DOUBLE_WITHIN(0.02, 150.0, convert(r, c).pressure_psi);
  r.sig_counts = static_cast<int16_t>(std::lround(2.5 / 2 / kAdcVoltsPerCount));
  TEST_ASSERT_DOUBLE_WITHIN(0.02, 75.0, convert(r, c).pressure_psi);
  // The MIP's fault levels: 97.5 % of supply (over-pressure or internal failure)
  // and 2.5 % (far under range) must never read as a pressure.
  r.sig_counts = static_cast<int16_t>(std::lround(0.975 * 5.0 / 2 / kAdcVoltsPerCount));
  TEST_ASSERT_EQUAL((int)SampleStatus::RailHigh, (int)convert(r, c).status);
  r.sig_counts = static_cast<int16_t>(std::lround(0.025 * 5.0 / 2 / kAdcVoltsPerCount));
  TEST_ASSERT_EQUAL((int)SampleStatus::Disconnected, (int)convert(r, c).status);
}

static void test_bad_samples_never_give_a_pressure() {
  Calibration c;
  struct Case { RawSample raw; SampleStatus want; };
  const RawSample ok = counts_for(50, 5.1, c);
  RawSample adc = ok; adc.adc_ok = false;
  RawSample open_wire = ok; open_wire.sig_counts = 2;
  RawSample negative = ok; negative.sig_counts = -40;
  RawSample shorted = ok; shorted.sig_counts = ok.sup_counts;
  RawSample no_supply = ok; no_supply.sup_counts = 0;
  const RawSample low = counts_for(50, 4.40, c);
  const RawSample high = counts_for(50, 5.60, c);
  const RawSample below = counts_for(-8.0, 5.1, c);
  const RawSample above = counts_for(1.06 * c.full_scale_psi, 5.1, c);
  const Case cases[] = {{adc, SampleStatus::AdcError},       {open_wire, SampleStatus::Disconnected},
                        {negative, SampleStatus::Disconnected}, {shorted, SampleStatus::RailHigh},
                        {no_supply, SampleStatus::SupplyLow},  {low, SampleStatus::SupplyLow},
                        {high, SampleStatus::SupplyHigh},      {below, SampleStatus::BelowRange},
                        {above, SampleStatus::AboveRange}};
  for (const Case& k : cases) {
    const Conversion v = convert(k.raw, c);
    TEST_ASSERT_EQUAL_MESSAGE((int)k.want, (int)v.status, sample_status_code(v.status));
    TEST_ASSERT_TRUE(std::isnan(v.pressure_psi));
  }
  Calibration broken;
  broken.full_scale_psi = 0;
  TEST_ASSERT_TRUE(convert(ok, broken).status != SampleStatus::Ok);
}

static void test_calibration_zero_and_span_applied() {
  Calibration c;
  c.zero_ratio = 0.102f;  // sensor reads a little high at 0 psi
  c.span = 1.04f;
  Calibration nominal;
  const RawSample r = counts_for(50.0, 5.1, nominal);  // what a nominal sensor outputs at 50 psi
  const double fs = nominal.full_scale_psi;
  const double expect = ((50.0 / fs * 0.8 + 0.1) - 0.102) / 0.8 * fs * 1.04;
  TEST_ASSERT_DOUBLE_WITHIN(0.05, expect, convert(r, c).pressure_psi);
}

// ---------------------------------------------------------------- limits
static void test_franklin_starts_table() {
  // Franklin AIM Manual 60 Hz, 2026 Edition (M1311 06-26), p. 4, encapsulated motors.
  TEST_ASSERT_EQUAL(300, start_limit(MotorClass::OnePhaseUpTo075, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(100, start_limit(MotorClass::OnePhase1To5_5, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(50, start_limit(MotorClass::OnePhase7_5To30, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(300, start_limit(MotorClass::ThreePhaseUpTo075, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(300, start_limit(MotorClass::ThreePhase1To5_5, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(100, start_limit(MotorClass::ThreePhase7_5To30, 0, 0).max_starts_per_24h);
  for (int m = 0; m < (int)MotorClass::Custom; ++m) {
    const StartLimit l = start_limit((MotorClass)m, 0, 0);
    TEST_ASSERT_EQUAL(60, l.min_run_s);  // "Run motors a minimum of one minute"
    TEST_ASSERT_NOT_NULL(std::strstr(l.source, "M1311"));
  }
  // Not set: the strictest single-phase limit.
  TEST_ASSERT_EQUAL(50, start_limit(MotorClass::Unknown, 0, 0).max_starts_per_24h);
  // Custom values from the owner, with nonsense falling back to the strictest values.
  TEST_ASSERT_EQUAL(120, start_limit(MotorClass::Custom, 120, 90).max_starts_per_24h);
  TEST_ASSERT_EQUAL(90, start_limit(MotorClass::Custom, 120, 90).min_run_s);
  TEST_ASSERT_EQUAL(50, start_limit(MotorClass::Custom, 0, 0).max_starts_per_24h);
  TEST_ASSERT_EQUAL(50, start_limit(MotorClass::Custom, 5000, -3).max_starts_per_24h);
  TEST_ASSERT_EQUAL(60, start_limit(MotorClass::Custom, 5000, -3).min_run_s);
}

static void test_motor_codes_round_trip() {
  for (int m = 0; m < (int)MotorClass::kCount; ++m) {
    MotorClass out = MotorClass::Unknown;
    TEST_ASSERT_TRUE(motor_class_from_code(motor_class_code((MotorClass)m), &out));
    TEST_ASSERT_EQUAL(m, (int)out);
  }
  MotorClass out;
  TEST_ASSERT_FALSE(motor_class_from_code("2hp", &out));
  TEST_ASSERT_FALSE(motor_class_from_code(nullptr, &out));
}

// ---------------------------------------------------------------- helpers
static void test_median_and_slope() {
  TEST_ASSERT_TRUE(std::isnan(median({})));
  TEST_ASSERT_TRUE(std::isnan(median({NAN, NAN})));
  TEST_ASSERT_EQUAL_DOUBLE(2.0, median({3, 1, 2}));
  TEST_ASSERT_EQUAL_DOUBLE(2.5, median({4, 1, NAN, 2, 3}));
  const double x[] = {0, 1, 2, 3, 4}, y[] = {1, 3, 5, 7, 9};
  TEST_ASSERT_DOUBLE_WITHIN(1e-9, 2.0, slope(x, y, 5));
  TEST_ASSERT_TRUE(std::isnan(slope(x, y, 2)));
  const double same[] = {1, 1, 1};
  TEST_ASSERT_TRUE(std::isnan(slope(same, y, 3)));
}

static void test_iso_and_escaping() {
  TEST_ASSERT_EQUAL_STRING("", iso_utc(0).c_str());
  TEST_ASSERT_EQUAL_STRING("2025-11-28T00:00:00Z", iso_utc(1764288000u).c_str());
  TEST_ASSERT_EQUAL_STRING("2024-02-29T12:00:00Z", iso_utc(1709208000u).c_str());
  TEST_ASSERT_EQUAL_STRING("2026-12-31T23:59:59Z", iso_utc(1798761599u).c_str());
  TEST_ASSERT_EQUAL_STRING("a\\\"b\\\\c\\nd\\u0001", json_escape(std::string("a\"b\\c\nd\x01")).c_str());
  TEST_ASSERT_EQUAL_STRING("null", json_num(NAN, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("null", json_num(INFINITY, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("", csv_num(NAN, 1).c_str());
  TEST_ASSERT_EQUAL_STRING("1.50", csv_num(1.5, 2).c_str());
  TEST_ASSERT_EQUAL_STRING("clean|interrupted", cycle_flag_names(kCycleClean | kCycleInterrupted).c_str());
  // Review finding: continuation rows used to show only "stalled" and looked like new starts in cycles.csv.
  TEST_ASSERT_EQUAL_STRING("stalled|continuation", cycle_flag_names(kCycleStalled | kCycleContinuation).c_str());
  TEST_ASSERT_EQUAL_STRING("long_run", cycle_flag_names(kCycleLongRun).c_str());
}

// ---------------------------------------------------------------- record log
struct Rec { uint32_t a; float b; };

static void test_record_log_wraps_and_counts_overwrites() {
  RamStore st(10 * 12 + 5);  // slot = 4 + 8 + 2 -> 16 bytes; 125 bytes -> 7 slots
  RecordLog log(&st, sizeof(Rec));
  TEST_ASSERT_TRUE(log.begin());
  TEST_ASSERT_EQUAL(16, (int)log.slot_size());
  TEST_ASSERT_EQUAL(7, (int)log.capacity());
  for (uint32_t i = 1; i <= 25; ++i) {
    Rec r{i, i * 0.5f};
    uint32_t seq = 0;
    TEST_ASSERT_TRUE(log.append(&r, &seq));
    TEST_ASSERT_EQUAL(i, seq);
  }
  TEST_ASSERT_EQUAL(25, (int)log.last_seq());
  TEST_ASSERT_EQUAL(7, (int)log.stored());
  TEST_ASSERT_EQUAL(18, (int)log.overwritten());
  TEST_ASSERT_EQUAL(19, (int)log.first_seq());
  Rec r;
  TEST_ASSERT_FALSE(log.read_seq(18, &r));
  TEST_ASSERT_TRUE(log.read_seq(19, &r));
  TEST_ASSERT_EQUAL(19, (int)r.a);
  TEST_ASSERT_FALSE(log.read_seq(26, &r));
  TEST_ASSERT_FALSE(log.read_seq(0, &r));
  // A reboot rescans and finds the same state.
  RecordLog again(&st, sizeof(Rec));
  TEST_ASSERT_TRUE(again.begin());
  TEST_ASSERT_EQUAL(25, (int)again.last_seq());
  TEST_ASSERT_EQUAL(7, (int)again.stored());
  // A corrupted slot is detected, skipped and reported, never returned.
  const size_t idx = (22 - 1) % 7;
  st.raw()[idx * 16 + 6] ^= 0x5A;
  RecordLog third(&st, sizeof(Rec));
  TEST_ASSERT_TRUE(third.begin());
  TEST_ASSERT_EQUAL(1, (int)third.corrupt());
  TEST_ASSERT_EQUAL(6, (int)third.stored());
  TEST_ASSERT_FALSE(third.read_seq(22, &r));
  TEST_ASSERT_TRUE(third.read_seq(23, &r));
}

static void test_record_log_too_small_store() {
  RamStore st(8);
  RecordLog log(&st, sizeof(Rec));
  TEST_ASSERT_FALSE(log.begin());
  Rec r{1, 1};
  TEST_ASSERT_FALSE(log.append(&r));
  TEST_ASSERT_FALSE(log.read_seq(1, &r));
}

// ---------------------------------------------------------------- reports
// Minimal JSON syntax checker (objects, arrays, strings, numbers, true/false/null).
struct J {
  const char* p;
  void ws() { while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') ++p; }
  bool str() {
    if (*p != '"') return false;
    ++p;
    while (*p && *p != '"') {
      if (static_cast<unsigned char>(*p) < 0x20) return false;
      if (*p == '\\') ++p;
      if (*p) ++p;
    }
    if (*p != '"') return false;
    ++p;
    return true;
  }
  bool num() {
    const char* s = p;
    if (*p == '-') ++p;
    while ((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-') ++p;
    return p > s;
  }
  bool lit(const char* w) {
    const size_t n = std::strlen(w);
    if (std::strncmp(p, w, n) != 0) return false;
    p += n;
    return true;
  }
  bool val() {
    ws();
    if (*p == '{') {
      ++p;
      ws();
      if (*p == '}') { ++p; return true; }
      for (;;) {
        ws();
        if (!str()) return false;
        ws();
        if (*p++ != ':') return false;
        if (!val()) return false;
        ws();
        if (*p == ',') { ++p; continue; }
        if (*p == '}') { ++p; return true; }
        return false;
      }
    }
    if (*p == '[') {
      ++p;
      ws();
      if (*p == ']') { ++p; return true; }
      for (;;) {
        if (!val()) return false;
        ws();
        if (*p == ',') { ++p; continue; }
        if (*p == ']') { ++p; return true; }
        return false;
      }
    }
    if (*p == '"') return str();
    if (*p == 't') return lit("true");
    if (*p == 'f') return lit("false");
    if (*p == 'n') return lit("null");
    return num();
  }
  static bool ok(const std::string& s) {
    J j{s.c_str()};
    if (!j.val()) return false;
    j.ws();
    return *j.p == 0;
  }
};

static void test_reports_are_valid_and_complete() {
  wellsim::Runner r(wellsim::WellParams(), 41);
  r.begin();
  // Before any sample.
  TEST_ASSERT_TRUE(J::ok(status_json(r.mon, 0.0)));
  TEST_ASSERT_TRUE(J::ok(days_json(r.mon, 0.0, 30)));
  r.run(3 * 86400.0 + 60.0);
  r.mon.set_clock(r.t, 1764288000u);
  const std::string st = status_json(r.mon, r.t);
  TEST_ASSERT_TRUE_MESSAGE(J::ok(st), st.c_str());
  const std::string dj = days_json(r.mon, r.t, 30);
  TEST_ASSERT_TRUE_MESSAGE(J::ok(dj), dj.c_str());
  TEST_ASSERT_TRUE(st.find("\"untested_design\":true") != std::string::npos);
  TEST_ASSERT_TRUE(st.find("Not engineering advice") != std::string::npos);
  TEST_ASSERT_TRUE(st.find("\"now_utc\":\"2025-11-28T00:00:00Z\"") != std::string::npos);
  // Three stored days plus today's partial day.
  size_t n = 0;
  for (size_t i = dj.find("\"partial\""); i != std::string::npos; i = dj.find("\"partial\"", i + 1)) ++n;
  TEST_ASSERT_EQUAL(4, (int)n);

  // Cycles CSV: every stored cycle, fixed column count, missing values empty.
  std::vector<std::string> lines;
  cycles_csv(r.mon, [&lines](const std::string& l) { lines.push_back(l); });
  TEST_ASSERT_EQUAL((int)r.clog.stored() + 1, (int)lines.size());
  for (const std::string& l : lines) {
    int commas = 0;
    for (char ch : l) commas += ch == ',';
    TEST_ASSERT_EQUAL_MESSAGE(10, commas, l.c_str());
    TEST_ASSERT_TRUE(l.find("nan") == std::string::npos);
  }
  // Days CSV: header + 3 days + partial.
  lines.clear();
  days_csv(r.mon, r.t, [&lines](const std::string& l) { lines.push_back(l); });
  TEST_ASSERT_EQUAL(5, (int)lines.size());
  TEST_ASSERT_TRUE(lines.back().rfind(",1,", 0) == 0);  // partial flag on the last row
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_round_trip_pressure);
  RUN_TEST(test_nominal_points_match_datasheet_line);
  RUN_TEST(test_bad_samples_never_give_a_pressure);
  RUN_TEST(test_calibration_zero_and_span_applied);
  RUN_TEST(test_franklin_starts_table);
  RUN_TEST(test_motor_codes_round_trip);
  RUN_TEST(test_median_and_slope);
  RUN_TEST(test_iso_and_escaping);
  RUN_TEST(test_record_log_wraps_and_counts_overwrites);
  RUN_TEST(test_record_log_too_small_store);
  RUN_TEST(test_reports_are_valid_and_complete);
  return UNITY_END();
}
