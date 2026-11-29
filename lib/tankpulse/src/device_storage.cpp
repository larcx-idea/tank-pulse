#include "device_storage.h"

#include "monitor.h"

namespace tp {

DeviceStorage::DeviceStorage(RawFlash* flash)
    : flash_(flash),
      cycle_store_(flash, 0, kCycleSectors * kFlashSector),
      day_store_(flash, kCycleSectors * kFlashSector, kDaySectors * kFlashSector),
      cycles_(&cycle_store_, sizeof(CycleRecord)),
      days_(&day_store_, sizeof(DayRecord)) {}

bool DeviceStorage::open(bool format_first, void (*between_sectors)(), bool* formatted) {
  if (formatted) *formatted = false;
  if (!flash_ || flash_->sector_size() != kFlashSector || flash_->size() < kStorageBytes) return false;
  if (!cycle_store_.ready() || !day_store_.ready()) return false;
  if (format_first) {
    if (!cycle_store_.format(between_sectors) || !day_store_.format(between_sectors)) return false;
    if (formatted) *formatted = true;
  }
  const bool ok = cycles_.begin() && days_.begin() && cycles_.capacity() >= kMinCycleRecords &&
                  days_.capacity() >= kMinDayRecords;
  if (!ok) {
    // Never run on a history smaller than promised: the page then shows the
    // storage error as a CHECK instead of quietly keeping less.
    cycles_.close();
    days_.close();
  }
  return ok;
}

}  // namespace tp
