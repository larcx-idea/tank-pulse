// The device's history storage: two record rings on the raw "spiffs" data
// partition of the default ESP32 partition table (no file system is mounted).
// src/main.cpp builds one DeviceStorage at file scope, before setup() has found
// the partition, and calls open() from setup(). Host tests build it the same
// way (test/test_boot_storage), so the board's start-up order is tested too.
// Untested design: nobody has built this yet.
#pragma once

#include <cstddef>
#include <cstdint>

#include "record_log.h"

namespace tp {

constexpr size_t kFlashSector = 4096;
constexpr size_t kCycleSectors = 90;  // 8,378 slots of 44 bytes; at least 8,192 always kept
constexpr size_t kDaySectors = 9;     // 614 slots of 60 bytes; at least 512 always kept
constexpr size_t kStorageBytes = (kCycleSectors + kDaySectors) * kFlashSector;
// What the README and install guide promise. open() fails unless both hold.
constexpr size_t kMinCycleRecords = 8192;
constexpr size_t kMinDayRecords = 512;

class DeviceStorage {
 public:
  // Safe to build before the flash is ready: nothing is checked until open().
  explicit DeviceStorage(RawFlash* flash);

  // Call once the flash is ready. format_first erases both rings first (the
  // first start with a new storage layout); *formatted says whether that ran.
  // Returns true only when both rings are usable and keep at least
  // kMinCycleRecords cycles and kMinDayRecords day summaries. Otherwise both
  // logs are left closed (capacity 0), so the Monitor reports a storage error.
  bool open(bool format_first, void (*between_sectors)() = nullptr, bool* formatted = nullptr);

  RecordLog* cycles() { return &cycles_; }
  RecordLog* days() { return &days_; }

 private:
  RawFlash* flash_;
  SectorStore cycle_store_;
  SectorStore day_store_;
  RecordLog cycles_;
  RecordLog days_;
};

}  // namespace tp
