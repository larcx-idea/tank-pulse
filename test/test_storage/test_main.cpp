// Flash storage tests. The device keeps its cycle and day rings on raw NOR flash
// (src/main.cpp: 90 + 9 sectors of the default "spiffs" partition, no file
// system). These tests replay that layout on a simulated NOR flash that only
// lets bits go from 1 to 0, and check the review finding that started this
// file: a LittleFS mid-file write blocked loop() for seconds per record, long
// enough to open a data gap and restart the 24 h clock. Here every record must
// cost at most one sector erase, so the worst-case datasheet block is ~0.4 s.
#include <unity.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "report.h"
#include "wellsim.h"

using namespace wellsim;
using tp::Code;
using tp::Overall;

void setUp() {}
void tearDown() {}

static const double kDay = 86400.0;
static const size_t kSec = 4096;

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

static tp::CycleRecord rec(uint32_t i) {
  tp::CycleRecord r{};
  r.boot_id = 1;
  r.t_start_s = i * 3600;
  r.cut_in = 40.0f + (i % 7) * 0.1f;
  r.cut_out = 60.0f;
  r.pump_on_s = static_cast<float>(i);
  r.refill_psi_s = 0.2f;
  r.draw_s = 10.0f;
  r.reserved = NAN;
  return r;
}

// Every record costs at most one erase and a couple of page programs, across
// several full passes of the ring, and everything the log says it keeps reads back.
static void test_each_record_costs_at_most_one_erase() {
  tp::SimNorFlash nor((kCycleSectors + kDaySectors) * kSec);
  tp::SectorStore cs(&nor, 0, kCycleSectors * kSec), ds(&nor, kCycleSectors * kSec, kDaySectors * kSec);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord)), dl(&ds, sizeof(tp::DayRecord));
  TEST_ASSERT_TRUE(cl.begin());
  TEST_ASSERT_TRUE(dl.begin());
  // The device promises 8,192 cycles and 512 day summaries are always kept.
  TEST_ASSERT_TRUE_MESSAGE(cl.capacity() >= 8192, std::to_string(cl.capacity()).c_str());
  TEST_ASSERT_TRUE_MESSAGE(dl.capacity() >= 512, std::to_string(dl.capacity()).c_str());

  const uint32_t n = static_cast<uint32_t>(3 * cl.slots() + 17);
  uint64_t max_erases = 0, max_pages = 0;
  double worst_block_s = 0;
  const FlashTiming worst;
  for (uint32_t i = 1; i <= n; ++i) {
    const uint64_t e0 = nor.erases, p0 = nor.program_pages;
    tp::CycleRecord r = rec(i);
    uint32_t seq = 0;
    TEST_ASSERT_TRUE(cl.append(&r, &seq));
    TEST_ASSERT_EQUAL_UINT32(i, seq);
    max_erases = std::max<uint64_t>(max_erases, nor.erases - e0);
    max_pages = std::max<uint64_t>(max_pages, nor.program_pages - p0);
    worst_block_s = std::max(worst_block_s, (nor.erases - e0) * worst.erase_s + (nor.program_pages - p0) * worst.page_program_s);
  }
  TEST_ASSERT_TRUE(max_erases == 1);
  TEST_ASSERT_TRUE(max_pages <= 2);
  // Erases happen once per sector per pass: about n * 44 / 4096 in total.
  const double expect = static_cast<double>(n) * cl.slot_size() / kSec;
  TEST_ASSERT_TRUE_MESSAGE(nor.erases <= expect + 3 * 3 + 1 && nor.erases + 3 >= expect,
                           (std::to_string(nor.erases) + " erases vs about " + std::to_string(expect)).c_str());
  // Worst case at datasheet maximum timings: far below the 5 s data-gap line and the 15 s watchdog.
  char msg[160];
  snprintf(msg, sizeof msg, "worst-case blocking per cycle record: %.3f s (gap line %.1f s)", worst_block_s, tp::kGapS);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(worst_block_s <= 0.41);
  TEST_ASSERT_TRUE(worst_block_s < tp::kGapS / 4);

  // Everything inside the kept window reads back intact, before and after a reboot.
  for (int boot = 0; boot < 2; ++boot) {
    tp::RecordLog log(&cs, sizeof(tp::CycleRecord));
    TEST_ASSERT_TRUE(log.begin());
    TEST_ASSERT_EQUAL_UINT32(n, log.last_seq());
    TEST_ASSERT_EQUAL_UINT32(log.capacity(), log.stored());
    TEST_ASSERT_EQUAL_UINT32(0, log.corrupt());
    tp::CycleRecord got;
    for (uint32_t q = log.first_seq(); q <= log.last_seq(); ++q) {
      TEST_ASSERT_TRUE_MESSAGE(log.read_seq(q, &got), std::to_string(q).c_str());
      TEST_ASSERT_EQUAL_FLOAT(static_cast<float>(q), got.pump_on_s);
    }
    TEST_ASSERT_FALSE(log.read_seq(log.first_seq() - 1, &got));
  }

  // Day ring: same rule.
  for (uint32_t i = 1; i <= 3 * dl.slots(); ++i) {
    const uint64_t e0 = nor.erases;
    tp::DayRecord d{};
    d.day_index = static_cast<uint16_t>(i);
    TEST_ASSERT_TRUE(dl.append(&d));
    TEST_ASSERT_TRUE(nor.erases - e0 <= 1);
  }
}

// A power cut while a slot was being programmed leaves a partial record. The
// next boot must not get stuck rewriting that slot (NOR cannot reprogram it).
static void test_power_cut_mid_write_skips_the_slot() {
  tp::SimNorFlash nor(kCycleSectors * kSec);
  tp::SectorStore cs(&nor, 0, kCycleSectors * kSec);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(cl.begin());
  for (uint32_t i = 1; i <= 50; ++i) {
    tp::CycleRecord r = rec(i);
    TEST_ASSERT_TRUE(cl.append(&r));
  }
  // Half-program slot 51 (index 50): seq and a few payload bytes, no CRC.
  uint8_t partial[12];
  const uint32_t seq = 51;
  std::memcpy(partial, &seq, 4);
  std::memset(partial + 4, 0x12, sizeof partial - 4);
  TEST_ASSERT_TRUE(nor.program(50 * cl.slot_size(), partial, sizeof partial));

  tp::RecordLog after(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(after.begin());
  TEST_ASSERT_EQUAL_UINT32(50, after.last_seq());
  TEST_ASSERT_EQUAL_UINT32(1, after.corrupt());
  tp::CycleRecord r = rec(51);
  uint32_t got_seq = 0;
  TEST_ASSERT_TRUE(after.append(&r, &got_seq));
  TEST_ASSERT_EQUAL_UINT32(52, got_seq);  // seq 51 was given up
  TEST_ASSERT_EQUAL_UINT32(1, after.skipped());
  TEST_ASSERT_EQUAL_UINT32(0, after.failed_appends());
  tp::CycleRecord out;
  TEST_ASSERT_FALSE(after.read_seq(51, &out));
  TEST_ASSERT_TRUE(after.read_seq(52, &out));
  TEST_ASSERT_EQUAL_FLOAT(51.0f, out.pump_on_s);
  TEST_ASSERT_TRUE(after.read_seq(50, &out));
}

// A power cut during a sector erase leaves that sector half-erased. The next
// write into it erases it again.
static void test_power_cut_during_erase_recovers() {
  tp::SimNorFlash nor(kCycleSectors * kSec);
  tp::SectorStore cs(&nor, 0, kCycleSectors * kSec);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(cl.begin());
  // Fill exactly up to the last slot that ends inside sector 0.
  const uint32_t in_sector0 = static_cast<uint32_t>(kSec / cl.slot_size());
  for (uint32_t i = 1; i <= in_sector0; ++i) {
    tp::CycleRecord r = rec(i);
    TEST_ASSERT_TRUE(cl.append(&r));
  }
  // Sector 1 holds junk (interrupted erase).
  for (size_t i = kSec; i < 2 * kSec; ++i) nor.raw()[i] = static_cast<uint8_t>(i * 37);
  tp::RecordLog after(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(after.begin());
  TEST_ASSERT_EQUAL_UINT32(in_sector0, after.last_seq());
  for (uint32_t i = in_sector0 + 1; i <= in_sector0 + 200; ++i) {
    tp::CycleRecord r = rec(i);
    uint32_t s = 0;
    TEST_ASSERT_TRUE(after.append(&r, &s));
    TEST_ASSERT_EQUAL_UINT32(i, s);
  }
  TEST_ASSERT_EQUAL_UINT32(0, after.skipped());
  tp::CycleRecord out;
  for (uint32_t q = 1; q <= in_sector0 + 200; ++q) TEST_ASSERT_TRUE(after.read_seq(q, &out));
}

// Flash that was never erased (all zero bits) still works from the first record.
static void test_unerased_flash_works_without_format() {
  tp::SimNorFlash nor(kCycleSectors * kSec, kSec, 0x00);
  tp::SectorStore cs(&nor, 0, kCycleSectors * kSec);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(cl.begin());
  TEST_ASSERT_EQUAL_UINT32(0, cl.last_seq());
  for (uint32_t i = 1; i <= 1000; ++i) {
    tp::CycleRecord r = rec(i);
    TEST_ASSERT_TRUE(cl.append(&r));
  }
  TEST_ASSERT_EQUAL_UINT32(0, cl.skipped());
  TEST_ASSERT_TRUE(cs.format());
  tp::RecordLog fresh(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(fresh.begin());
  TEST_ASSERT_EQUAL_UINT32(0, fresh.last_seq());
}

// Flash that silently stops taking writes: appends fail, and the page must say so.
struct DeadFlash : tp::SimNorFlash {
  explicit DeadFlash(size_t n) : tp::SimNorFlash(n) {}
  bool program(size_t, const void*, size_t) override { return true; }  // claims success, writes nothing
};

static void test_failed_writes_show_storage_error() {
  DeadFlash nor((kCycleSectors + kDaySectors) * kSec);
  tp::SectorStore cs(&nor, 0, kCycleSectors * kSec), ds(&nor, kCycleSectors * kSec, kDaySectors * kSec);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord)), dl(&ds, sizeof(tp::DayRecord));
  TEST_ASSERT_TRUE(cl.begin());
  TEST_ASSERT_TRUE(dl.begin());
  tp::Monitor m(&cl, &dl);
  m.begin(1, motor_1_5(), tp::Baseline());
  Well w{WellParams()};
  Household h(3);
  Rng n(4);
  double t = 0;
  for (int i = 0; i < 30 * 36000; ++i) {  // 30 h: past the quiet night hours, so cycles happen
    t += 0.1;
    w.step(0.1, h.demand(t, 0.1) * 3.0);
    m.on_sample(t, tp::counts_for(w.pressure() + 0.1 * n.normal(), 5.15, tp::Calibration()));
  }
  TEST_ASSERT_TRUE(cl.failed_appends() > 0);
  const tp::Assessment a = m.assess(t);
  TEST_ASSERT_EQUAL_MESSAGE((int)Overall::Check, (int)a.overall, dump(a).c_str());
  TEST_ASSERT_TRUE_MESSAGE(has(a, Code::StorageError), dump(a).c_str());
  const std::string js = tp::status_json(m, t);
  TEST_ASSERT_TRUE(js.find("\"write_failures\":0") == std::string::npos);
}

// Review finding: once 7 days and 30 clean refills are reached, a baseline
// attempt that fails (cycle records unreadable) used to re-read the whole cycle
// log from flash at every 2 Hz point. Retries are now spaced 10 minutes apart,
// and a baseline still forms on the first retry once the records read back.
struct FlakyStore : tp::BlockStore {
  tp::RamStore inner;
  bool fail_reads = false;
  uint64_t reads = 0;
  explicit FlakyStore(size_t n) : inner(n) {}
  size_t size() const override { return inner.size(); }
  bool read(size_t off, void* buf, size_t len) const override {
    ++const_cast<FlakyStore*>(this)->reads;
    return !fail_reads && inner.read(off, buf, len);
  }
  bool write(size_t off, const void* buf, size_t len) override { return inner.write(off, buf, len); }
};

static void test_failed_baseline_attempt_is_not_retried_every_point() {
  FlakyStore cs(2000 * 48);
  tp::RamStore ds(64 * 64);
  tp::RecordLog cl(&cs, sizeof(tp::CycleRecord)), dl(&ds, sizeof(tp::DayRecord));
  TEST_ASSERT_TRUE(cl.begin());
  TEST_ASSERT_TRUE(dl.begin());
  tp::Monitor m(&cl, &dl);
  tp::RuleParams rp;
  rp.baseline_min_days = 0;   // reach the baseline conditions within hours
  rp.baseline_min_clean = 5;
  m.set_rule_params(rp);
  m.begin(1, motor_1_5(), tp::Baseline());
  cs.fail_reads = true;  // records are written but cannot be read back
  Well w{WellParams()};
  Household h(9);
  Rng n(10);
  double t = 6 * 3600.0;  // start the simulated day at 06:00, when water is used
  auto run = [&](double seconds) {
    const double end = t + seconds;
    while (t < end - 1e-9) {
      t += 0.1;
      w.step(0.1, h.demand(t, 0.1) * 2.0);
      m.on_sample(t, tp::counts_for(w.pressure() + 0.1 * n.normal(), 5.15, tp::Calibration()));
    }
  };
  while (m.learn_clean() < rp.baseline_min_clean && t < 30 * 3600.0) run(60);
  TEST_ASSERT_TRUE(m.learn_clean() >= rp.baseline_min_clean);
  TEST_ASSERT_FALSE(m.baseline().established);
  const uint64_t r0 = cs.reads;
  run(3600);  // one hour = 7,200 points at 2 Hz
  const uint64_t per_hour = cs.reads - r0;
  const uint64_t records = cl.last_seq();
  char msg[200];
  snprintf(msg, sizeof msg, "failed baseline attempts read %llu slots in 1 h with %llu records logged",
           static_cast<unsigned long long>(per_hour), static_cast<unsigned long long>(records));
  TEST_MESSAGE(msg);
  TEST_ASSERT_FALSE(m.baseline().established);
  // At most one attempt per 10 minutes (7 in an hour), each reading every record once.
  TEST_ASSERT_TRUE_MESSAGE(per_hour <= 7 * (records + 5), msg);
  // Once the records read back, the next retry sets the baseline within 10 minutes.
  cs.fail_reads = false;
  run(tp::kEstablishRetryS + 60);
  TEST_ASSERT_TRUE(m.baseline().established);
}

// End to end with the device's storage layout and worst-case flash timings:
// samples are dropped while each write would block loop(). The well must still
// reach its best state on days 10-14 as often as with instant storage, and no
// single write may come near the 5 s gap line.
static int best_hours(Runner* r) {
  r->begin(motor_1_5());
  int best = 0;
  for (int h = 0; h < 14 * 24; ++h) {
    r->run(3600);
    if (h >= 10 * 24 && r->assess().overall == Overall::NoChange) ++best;
  }
  return best;
}

static void test_device_storage_never_opens_a_data_gap() {
  Runner nor(WellParams(), 1, 8192, 512, true);
  Runner ram(WellParams(), 1);
  const int b_nor = best_hours(&nor);
  const int b_ram = best_hours(&ram);
  char msg[200];
  snprintf(msg, sizeof msg, "best state in %d/96 hourly checks with flash timing (longest write %.3f s), %d/96 without",
           b_nor, nor.max_block_s, b_ram);
  TEST_MESSAGE(msg);
  TEST_ASSERT_TRUE(nor.max_block_s > 0);
  TEST_ASSERT_TRUE(nor.max_block_s <= 0.41);
  TEST_ASSERT_TRUE(b_nor >= 90);
  TEST_ASSERT_TRUE(b_nor >= b_ram - 2);
  TEST_ASSERT_EQUAL_UINT32(0, nor.clog.failed_appends());
  TEST_ASSERT_TRUE(nor.mon.window(nor.uptime()).coverage_s >= kDay - 1);
}

// Reviewer probe kept as a margin check: even a 3 s stall after every cycle
// record (7x the worst-case erase) does not restart the 24 h clock.
static void test_three_second_stall_after_each_record_is_tolerated() {
  Runner r(WellParams(), 1);
  r.begin(motor_1_5());
  int best = 0;
  uint32_t seen = 0;
  double resume = -1;
  for (int h = 0; h < 14 * 24; ++h) {
    const double end = r.t + 3600;
    while (r.t < end - 1e-9) {
      r.feeding = !(resume >= 0 && r.t < resume);
      r.run(0.1);
      if (r.clog.last_seq() != seen) {
        seen = r.clog.last_seq();
        resume = r.t + 3.0;
      }
    }
    r.feeding = true;
    if (h >= 10 * 24 && r.assess().overall == Overall::NoChange) ++best;
  }
  TEST_ASSERT_TRUE_MESSAGE(best >= 90, std::to_string(best).c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_each_record_costs_at_most_one_erase);
  RUN_TEST(test_power_cut_mid_write_skips_the_slot);
  RUN_TEST(test_power_cut_during_erase_recovers);
  RUN_TEST(test_unerased_flash_works_without_format);
  RUN_TEST(test_failed_writes_show_storage_error);
  RUN_TEST(test_failed_baseline_attempt_is_not_retried_every_point);
  RUN_TEST(test_device_storage_never_opens_a_data_gap);
  RUN_TEST(test_three_second_stall_after_each_record_is_tolerated);
  return UNITY_END();
}
