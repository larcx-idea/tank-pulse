// Regression tests for the review finding "flash storage can never start on the
// real board". src/main.cpp builds its storage objects at file scope, before
// setup() runs, while PartitionFlash::size() is still 0 (the partition is only
// found in setup()). SectorStore used to decide once, in its constructor, that
// the region did not fit, so format(), read() and write() refused for the life
// of the firmware: no cycle was kept, no baseline was ever learned, and the page
// showed "Storage error" forever. Every other host test built the simulated
// flash first, so none of them saw it.
//
// These tests copy main.cpp's construction order with a flash whose size() is 0
// until begin(), exactly like PartitionFlash.
#include <unity.h>

#include <cstdio>
#include <string>

#include "device_storage.h"
#include "monitor.h"
#include "record_log.h"
#include "wellsim.h"

void setUp() {}
void tearDown() {}

static const double kDay = 86400.0;
static const size_t kSpiffsPartition = 0x160000;  // "spiffs" data partition of the ESP32 default.csv table

// Behaves like src/main.cpp's PartitionFlash: nothing until begin() finds the partition.
class LateFlash : public tp::RawFlash {
 public:
  bool begin() {
    inner_ = &sim_;
    return true;
  }
  size_t size() const override { return inner_ ? inner_->size() : 0; }
  size_t sector_size() const override { return 4096; }
  bool read(size_t o, void* b, size_t l) const override { return inner_ && inner_->read(o, b, l); }
  bool program(size_t o, const void* b, size_t l) override { return inner_ && inner_->program(o, b, l); }
  bool erase_sector(size_t i) override { return inner_ && inner_->erase_sector(i); }
  tp::SimNorFlash& sim() { return sim_; }

 private:
  tp::SimNorFlash sim_{kSpiffsPartition};
  tp::SimNorFlash* inner_ = nullptr;
};

// ---- 1. The reviewer's repro, unchanged: raw SectorStores built before the flash is ready.
static LateFlash r_flash;
static tp::SectorStore r_cycle_store(&r_flash, 0, 90 * 4096);
static tp::SectorStore r_day_store(&r_flash, 90 * 4096, 9 * 4096);
static tp::RecordLog r_cycles(&r_cycle_store, sizeof(tp::CycleRecord));
static tp::RecordLog r_days(&r_day_store, sizeof(tp::DayRecord));

static void test_review_repro_sector_store_built_before_flash() {
  TEST_ASSERT_FALSE(r_cycle_store.ready());  // no flash yet: refuses, as it should
  TEST_ASSERT_TRUE(r_flash.begin());
  TEST_ASSERT_TRUE(r_flash.size() >= 99 * 4096);
  TEST_ASSERT_TRUE(r_cycle_store.ready());
  const bool fmt = r_cycle_store.format(nullptr) && r_day_store.format(nullptr);
  const bool opened = r_cycles.begin() && r_days.begin();
  char m[160];
  snprintf(m, sizeof m, "format=%d open=%d cycle_store.size=%zu capacity=%zu", fmt, opened, r_cycle_store.size(),
           r_cycles.capacity());
  TEST_MESSAGE(m);
  TEST_ASSERT_TRUE_MESSAGE(fmt, "format() refused: SectorStore validity was fixed while flash size() was 0");
  TEST_ASSERT_TRUE(opened);
  TEST_ASSERT_TRUE(r_cycles.capacity() >= tp::kMinCycleRecords);
}

// ---- 2. The firmware's own objects, in src/main.cpp's order.
static LateFlash g_flash;
static tp::DeviceStorage g_storage(&g_flash);
static tp::Monitor g_mon(g_storage.cycles(), g_storage.days());

static bool has(const tp::Assessment& a, tp::Code c) {
  for (const auto& f : a.findings)
    if (f.code == c) return true;
  return false;
}
static std::string dump(const tp::Assessment& a) {
  std::string s = std::string(tp::overall_code(a.overall)) + " | " + a.headline;
  for (const auto& f : a.findings) s += "\n  [" + std::string(tp::level_code(f.level)) + "] " + tp::finding_code(f.code) + ": " + f.msg;
  return s;
}

// Steps a simulated well into g_mon at 10 Hz, like loop() does on the board.
struct Feed {
  wellsim::Well well{wellsim::WellParams()};
  wellsim::Household house{17};
  wellsim::Rng noise{29};
  double t = 0;
  void run(tp::Monitor* m, double seconds) {
    const double end = t + seconds;
    while (t < end - 1e-9) {
      t += 0.1;
      well.step(0.1, house.demand(t, 0.1));
      const double p = well.pressure() + 0.1 * noise.normal();
      m->on_sample(t, tp::counts_for(p, 5.15 + 0.003 * noise.normal(), m->settings().cal));
    }
  }
};

static void test_device_storage_refuses_until_flash_is_ready() {
  // Before setup() has found the partition: open() must fail and the page must say so.
  bool formatted = true;
  TEST_ASSERT_FALSE(g_storage.open(true, nullptr, &formatted));
  TEST_ASSERT_FALSE(formatted);
  tp::Settings s;
  s.motor = tp::MotorClass::OnePhase1To5_5;
  g_mon.begin(1, s, tp::Baseline());
  const tp::Assessment a = g_mon.assess(0.0);
  TEST_ASSERT_TRUE_MESSAGE(has(a, tp::Code::StorageError), dump(a).c_str());
  TEST_ASSERT_TRUE(a.overall != tp::Overall::NoChange);
}

// The README's storage claims, on the board's start-up order: at least 8,192
// cycles and 512 days kept, a baseline after 7 days and 30 clean refills, then
// "No change seen", and the records survive a restart.
static void test_device_start_order_keeps_history_and_learns_baseline() {
  TEST_ASSERT_TRUE(g_flash.begin());
  bool formatted = false;
  TEST_ASSERT_TRUE_MESSAGE(g_storage.open(true, nullptr, &formatted), "open() failed after the flash was ready");
  TEST_ASSERT_TRUE(formatted);
  TEST_ASSERT_TRUE(g_storage.cycles()->capacity() >= tp::kMinCycleRecords);
  TEST_ASSERT_TRUE(g_storage.days()->capacity() >= tp::kMinDayRecords);

  tp::Settings s;
  s.motor = tp::MotorClass::OnePhase1To5_5;
  g_mon.begin(1, s, tp::Baseline());
  g_mon.rebaseline(0);  // what setup() does after a format
  Feed feed;
  feed.run(&g_mon, 6 * kDay);
  TEST_ASSERT_FALSE(g_mon.baseline().established);
  TEST_ASSERT_TRUE(g_storage.cycles()->last_seq() > 30);
  feed.run(&g_mon, 4 * kDay);
  const tp::Assessment a = g_mon.assess(feed.t);
  char m[200];
  snprintf(m, sizeof m, "after 10 days: %u cycles and %u days stored, learn_days %d, baseline %d",
           static_cast<unsigned>(g_storage.cycles()->stored()), static_cast<unsigned>(g_storage.days()->stored()),
           g_mon.learn_days(), g_mon.baseline().established);
  TEST_MESSAGE(m);
  TEST_ASSERT_TRUE_MESSAGE(g_mon.baseline().established, dump(a).c_str());
  TEST_ASSERT_TRUE(g_mon.learn_days() >= 7);
  TEST_ASSERT_FALSE_MESSAGE(has(a, tp::Code::StorageError), dump(a).c_str());
  TEST_ASSERT_EQUAL_MESSAGE((int)tp::Overall::NoChange, (int)a.overall, dump(a).c_str());
  TEST_ASSERT_EQUAL_UINT32(0, g_storage.cycles()->failed_appends());

  // Restart: a second DeviceStorage on the same flash (no format) finds every record.
  const uint32_t last = g_storage.cycles()->last_seq();
  tp::DeviceStorage again(&g_flash);
  TEST_ASSERT_TRUE(again.open(false, nullptr, &formatted));
  TEST_ASSERT_FALSE(formatted);
  TEST_ASSERT_EQUAL_UINT32(last, again.cycles()->last_seq());
  TEST_ASSERT_EQUAL_UINT32(0, again.cycles()->corrupt());
  tp::CycleRecord rec;
  TEST_ASSERT_TRUE(again.cycles()->read_seq(last, &rec));
}

// A partition too small for the promised history is refused, not silently shrunk.
static void test_too_small_flash_is_refused() {
  tp::SimNorFlash small((tp::kCycleSectors + tp::kDaySectors - 1) * 4096);
  tp::DeviceStorage st(&small);
  TEST_ASSERT_FALSE(st.open(true));
  tp::Monitor m(st.cycles(), st.days());
  m.begin(1, tp::Settings(), tp::Baseline());
  const tp::Assessment a = m.assess(0.0);
  TEST_ASSERT_TRUE_MESSAGE(has(a, tp::Code::StorageError), dump(a).c_str());
}

// A log that was opened and then closed refuses everything, so a failed open()
// can never leave a smaller-than-promised history quietly in use.
static void test_closed_log_refuses_and_reports() {
  tp::SimNorFlash nor(tp::kStorageBytes);
  tp::SectorStore cs(&nor, 0, tp::kCycleSectors * 4096);
  tp::RecordLog log(&cs, sizeof(tp::CycleRecord));
  TEST_ASSERT_TRUE(log.begin());
  tp::CycleRecord r{};
  TEST_ASSERT_TRUE(log.append(&r));
  log.close();
  TEST_ASSERT_EQUAL(0, (int)log.capacity());
  TEST_ASSERT_FALSE(log.append(&r));
  TEST_ASSERT_FALSE(log.read_seq(1, &r));
  TEST_ASSERT_TRUE(log.begin());  // reopening finds the record again
  TEST_ASSERT_EQUAL_UINT32(1, log.last_seq());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_review_repro_sector_store_built_before_flash);
  RUN_TEST(test_device_storage_refuses_until_flash_is_ready);
  RUN_TEST(test_device_start_order_keeps_history_and_learns_baseline);
  RUN_TEST(test_too_small_flash_is_refused);
  RUN_TEST(test_closed_log_refuses_and_reports);
  return UNITY_END();
}
