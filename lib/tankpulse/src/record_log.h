// Fixed-size record ring buffer on top of a raw byte store (a raw flash
// partition on the device, RAM in host tests). Each slot holds
// [seq u32][payload][crc16]. The newest record is found at boot by scanning for
// the highest valid seq, so there is no header to corrupt. When full, the oldest
// record is overwritten; overwritten() reports how many, so nothing is dropped
// silently.
//
// On the device the store is raw NOR flash (SectorStore), not a file system.
// Records are written strictly in order, so each record costs at most one 4 KB
// sector erase plus a ~48-byte program. A file system that rewrites the rest of
// a file on every flush (LittleFS, mid-file writes) can block the 10 Hz sampling
// loop for seconds per record; this layout cannot.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tp {

class BlockStore {
 public:
  virtual ~BlockStore() {}
  virtual size_t size() const = 0;
  virtual bool read(size_t off, void* buf, size_t len) const = 0;
  virtual bool write(size_t off, const void* buf, size_t len) = 0;
  // Bytes destroyed ahead of the write position when a write erases (0 = none).
  virtual size_t erase_unit() const { return 0; }
};

class RamStore : public BlockStore {
 public:
  explicit RamStore(size_t n) : data_(n, 0xFF) {}
  size_t size() const override { return data_.size(); }
  bool read(size_t off, void* buf, size_t len) const override;
  bool write(size_t off, const void* buf, size_t len) override;
  std::vector<uint8_t>& raw() { return data_; }

 private:
  std::vector<uint8_t> data_;
};

// Raw NOR flash: program can only turn bits from 1 to 0; erase sets a whole
// sector back to 0xFF. The device implements it with esp_partition_*; host tests
// use SimNorFlash, which enforces the same rules and counts the work done.
class RawFlash {
 public:
  virtual ~RawFlash() {}
  virtual size_t size() const = 0;
  virtual size_t sector_size() const = 0;
  virtual bool read(size_t off, void* buf, size_t len) const = 0;
  virtual bool program(size_t off, const void* buf, size_t len) = 0;
  virtual bool erase_sector(size_t sector_index) = 0;
};

class SimNorFlash : public RawFlash {
 public:
  SimNorFlash(size_t bytes, size_t sector = 4096, uint8_t fill = 0xFF) : data_(bytes, fill), sector_(sector) {}
  size_t size() const override { return data_.size(); }
  size_t sector_size() const override { return sector_; }
  bool read(size_t off, void* buf, size_t len) const override;
  bool program(size_t off, const void* buf, size_t len) override;  // AND semantics, like real NOR
  bool erase_sector(size_t sector_index) override;
  std::vector<uint8_t>& raw() { return data_; }
  uint64_t erases = 0;
  uint64_t programs = 0;
  uint64_t program_pages = 0;  // 256-byte program pages touched (each is one flash page-program operation)

 private:
  std::vector<uint8_t> data_;
  size_t sector_;
};

// A BlockStore on a sector-aligned region of raw flash, for writers that write
// in order (RecordLog). A write that covers the first byte of a sector erases
// that sector first, so every write costs at most one erase per sector it
// enters. Each write is read back; a mismatch (for example a slot left half
// programmed by a power cut) returns false.
//
// The region is checked against the flash on every call, not once in the
// constructor, so a store may be built before its flash is ready (the device
// finds its flash partition in setup(), after file-scope objects are built).
class SectorStore : public BlockStore {
 public:
  SectorStore(RawFlash* flash, size_t base, size_t bytes);
  // True when the flash is ready and the region fits it, sector-aligned.
  bool ready() const;
  size_t size() const override { return ready() ? bytes_ : 0; }
  bool read(size_t off, void* buf, size_t len) const override;
  bool write(size_t off, const void* buf, size_t len) override;
  size_t erase_unit() const override { return ready() ? flash_->sector_size() : 0; }
  // Erase the whole region (first boot of this storage layout).
  bool format(void (*between_sectors)() = nullptr);
  uint32_t last_write_erases() const { return last_write_erases_; }

 private:
  RawFlash* flash_;
  size_t base_;
  size_t bytes_;
  uint32_t last_write_erases_ = 0;
  std::vector<uint8_t> check_;
};

uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t crc = 0xFFFF);

class RecordLog {
 public:
  RecordLog(BlockStore* store, size_t payload_size);
  // Scan the store. Returns false if the store is too small to keep any record.
  bool begin();
  // Writes the next record. If the slot cannot be written (it fails to read back),
  // that seq is given up and the next slot is tried once. Returns false only if
  // both fail; failed_appends() counts those so the page can show a storage error.
  bool append(const void* payload, uint32_t* seq_out = nullptr);
  bool read_seq(uint32_t seq, void* payload) const;
  // Stop using the store: capacity() becomes 0, appends and reads are refused,
  // and the Monitor reports a storage error. begin() opens it again.
  void close();

  // Records that are always kept: the ring's slots minus the slots that an erase
  // ahead of the write position may already have wiped.
  size_t capacity() const { return slots_ > reserve_ ? slots_ - reserve_ : 0; }
  size_t slots() const { return slots_; }
  size_t slot_size() const { return slot_size_; }
  uint32_t last_seq() const { return last_seq_; }   // 0 = empty
  uint32_t first_seq() const;                        // oldest seq that is still kept
  uint32_t stored() const { return stored_; }        // valid records currently held
  uint32_t overwritten() const;                      // records lost to wrap-around
  uint32_t corrupt() const { return corrupt_; }      // slots that failed CRC at boot
  uint32_t skipped() const { return skipped_; }      // seqs given up after a failed write (this boot)
  uint32_t failed_appends() const { return failed_; }

 private:
  bool write_slot(uint32_t seq, const void* payload);

  BlockStore* store_;
  size_t payload_size_;
  size_t slot_size_;
  size_t slots_ = 0;
  size_t reserve_ = 0;
  uint32_t last_seq_ = 0;
  uint32_t stored_ = 0;
  uint32_t corrupt_ = 0;
  uint32_t skipped_ = 0;
  uint32_t failed_ = 0;
  std::vector<uint8_t> buf_;
};

}  // namespace tp
