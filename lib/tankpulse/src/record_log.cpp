#include "record_log.h"

#include <cstring>

namespace tp {

bool RamStore::read(size_t off, void* buf, size_t len) const {
  if (off + len > data_.size()) return false;
  std::memcpy(buf, data_.data() + off, len);
  return true;
}

bool RamStore::write(size_t off, const void* buf, size_t len) {
  if (off + len > data_.size()) return false;
  std::memcpy(data_.data() + off, buf, len);
  return true;
}

// ---------------------------------------------------------------- simulated NOR flash
bool SimNorFlash::read(size_t off, void* buf, size_t len) const {
  if (off + len > data_.size()) return false;
  std::memcpy(buf, data_.data() + off, len);
  return true;
}

bool SimNorFlash::program(size_t off, const void* buf, size_t len) {
  if (len == 0 || off + len > data_.size()) return false;
  const uint8_t* b = static_cast<const uint8_t*>(buf);
  for (size_t i = 0; i < len; ++i) data_[off + i] &= b[i];  // NOR: 1 -> 0 only
  ++programs;
  program_pages += (off + len - 1) / 256 - off / 256 + 1;
  return true;
}

bool SimNorFlash::erase_sector(size_t sector_index) {
  const size_t off = sector_index * sector_;
  if (off + sector_ > data_.size()) return false;
  std::memset(data_.data() + off, 0xFF, sector_);
  ++erases;
  return true;
}

// ---------------------------------------------------------------- sector store
SectorStore::SectorStore(RawFlash* flash, size_t base, size_t bytes) : flash_(flash), base_(base), bytes_(bytes) {}

// Checked on every call, never cached at construction. On the device the stores
// are file-scope objects built before setup(), while the flash partition is only
// found in setup(): a check made in the constructor saw size() == 0 and refused
// every format, read and write for the life of the firmware (review finding).
bool SectorStore::ready() const {
  if (!flash_) return false;
  const size_t s = flash_->sector_size();
  const size_t total = flash_->size();
  return s > 0 && bytes_ > 0 && base_ % s == 0 && bytes_ % s == 0 && bytes_ <= total && base_ <= total - bytes_;
}

bool SectorStore::read(size_t off, void* buf, size_t len) const {
  if (!ready() || off + len > bytes_) return false;
  return flash_->read(base_ + off, buf, len);
}

bool SectorStore::write(size_t off, const void* buf, size_t len) {
  last_write_erases_ = 0;
  if (!ready() || len == 0 || off + len > bytes_) return false;
  const size_t sec = flash_->sector_size();
  // Writes arrive in order, so a write that covers a sector's first byte is the
  // first write into that sector on this pass of the ring: erase it first. A
  // write that starts inside a sector lands on bytes erased when it was entered.
  for (size_t s = off / sec; s <= (off + len - 1) / sec; ++s) {
    if (s * sec >= off) {
      if (!flash_->erase_sector((base_ + s * sec) / sec)) return false;
      ++last_write_erases_;
    }
  }
  if (!flash_->program(base_ + off, buf, len)) return false;
  check_.resize(len);
  if (!flash_->read(base_ + off, check_.data(), len)) return false;
  return std::memcmp(check_.data(), buf, len) == 0;
}

bool SectorStore::format(void (*between_sectors)()) {
  if (!ready()) return false;
  const size_t sec = flash_->sector_size();
  for (size_t s = 0; s < bytes_ / sec; ++s) {
    if (!flash_->erase_sector((base_ + s * sec) / sec)) return false;
    if (between_sectors) between_sectors();
  }
  return true;
}

// ---------------------------------------------------------------- record log
uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t crc) {
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8;
    for (int b = 0; b < 8; ++b) crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
  }
  return crc;
}

RecordLog::RecordLog(BlockStore* store, size_t payload_size) : store_(store), payload_size_(payload_size) {
  slot_size_ = (4 + payload_size_ + 2 + 3) & ~static_cast<size_t>(3);
  buf_.resize(slot_size_);
}

static bool valid_seq(uint32_t s) { return s != 0 && s != 0xFFFFFFFFu; }

bool RecordLog::begin() {
  slots_ = store_ ? store_->size() / slot_size_ : 0;
  // An erase that enters a new sector wipes the rest of that sector: every slot
  // with a byte in it, one of which may straddle into the next sector.
  const size_t eu = store_ ? store_->erase_unit() : 0;
  reserve_ = eu ? (eu + slot_size_ - 1) / slot_size_ + 1 : 0;
  last_seq_ = 0;
  stored_ = 0;
  corrupt_ = 0;
  skipped_ = 0;
  failed_ = 0;
  if (capacity() == 0) return false;
  std::vector<uint32_t> seqs(slots_, 0);
  for (size_t i = 0; i < slots_; ++i) {
    if (!store_->read(i * slot_size_, buf_.data(), slot_size_)) continue;
    uint32_t seq;
    std::memcpy(&seq, buf_.data(), 4);
    if (!valid_seq(seq)) continue;
    uint16_t crc;
    std::memcpy(&crc, buf_.data() + 4 + payload_size_, 2);
    if (crc != crc16_ccitt(buf_.data(), 4 + payload_size_) || (seq - 1) % slots_ != i) {
      ++corrupt_;
      continue;
    }
    seqs[i] = seq;
    if (seq > last_seq_) last_seq_ = seq;
  }
  const uint32_t lo = first_seq();
  for (uint32_t s : seqs)
    if (s != 0 && s >= lo && s <= last_seq_) ++stored_;
  return true;
}

void RecordLog::close() {
  slots_ = 0;
  reserve_ = 0;
  last_seq_ = 0;
  stored_ = 0;
}

uint32_t RecordLog::first_seq() const {
  const size_t cap = capacity();
  if (last_seq_ == 0 || cap == 0) return 1;
  return last_seq_ >= cap ? static_cast<uint32_t>(last_seq_ - cap + 1) : 1;
}

uint32_t RecordLog::overwritten() const {
  const size_t cap = capacity();
  return last_seq_ > cap ? static_cast<uint32_t>(last_seq_ - cap) : 0;
}

bool RecordLog::write_slot(uint32_t seq, const void* payload) {
  std::memset(buf_.data(), 0, slot_size_);
  std::memcpy(buf_.data(), &seq, 4);
  std::memcpy(buf_.data() + 4, payload, payload_size_);
  const uint16_t crc = crc16_ccitt(buf_.data(), 4 + payload_size_);
  std::memcpy(buf_.data() + 4 + payload_size_, &crc, 2);
  const size_t idx = (seq - 1) % slots_;
  return store_->write(idx * slot_size_, buf_.data(), slot_size_);
}

bool RecordLog::append(const void* payload, uint32_t* seq_out) {
  if (capacity() == 0) return false;
  for (int attempt = 0; attempt < 2; ++attempt) {
    const uint32_t seq = last_seq_ + 1;
    if (!valid_seq(seq)) break;
    const bool was_full = last_seq_ >= capacity();
    const bool ok = write_slot(seq, payload);
    // On failure the slot may hold a partial record, so that seq is given up
    // (reads of it fail the CRC) and the next record goes to a fresh slot.
    last_seq_ = seq;
    if (ok) {
      if (!was_full && stored_ < capacity()) ++stored_;
      if (seq_out) *seq_out = seq;
      return true;
    }
    ++skipped_;
    if (was_full && stored_ > 0) --stored_;
  }
  ++failed_;
  return false;
}

bool RecordLog::read_seq(uint32_t seq, void* payload) const {
  if (capacity() == 0 || !valid_seq(seq) || seq > last_seq_ || seq < first_seq()) return false;
  std::vector<uint8_t> b(slot_size_);
  const size_t idx = (seq - 1) % slots_;
  if (!store_->read(idx * slot_size_, b.data(), slot_size_)) return false;
  uint32_t s;
  std::memcpy(&s, b.data(), 4);
  if (s != seq) return false;
  uint16_t crc;
  std::memcpy(&crc, b.data() + 4 + payload_size_, 2);
  if (crc != crc16_ccitt(b.data(), 4 + payload_size_)) return false;
  std::memcpy(payload, b.data() + 4, payload_size_);
  return true;
}

}  // namespace tp
