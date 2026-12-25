// MeshSonar offline journal ("outbox"), the part with no Arduino in it (host unit tests: test/test_journal).
// Design: plan/research/C-store-forward-handoff.md section 3.1. The device wrapper (MSJournal.*) adds the partition,
// the writer task and locking; everything here is single-threaded.
//
// Layout on a raw NOR partition: a ring of 4 KB sectors, always filled in physical order (0, 1, ... N-1, 0, ...).
//   sector header (16 B): u32 magic 'MSJ1', u32 gen (sector use number, rises by 1 each time a sector is opened),
//                         u32 first_seq, u32 reserved (0xFFFFFFFF)
//   records, packed, never across a sector end (29-byte header + raw bytes):
//     [0] 0xA6  [1] kind  [2] len  [3] flags  [4] u32 seq  [8] u32 ts  [12] u16 ms  [14] i32 lat  [18] i32 lon
//     [22] i8 snr4  [23] i8 rssi  [24] crc8 (bytes 0..23 + raw)  [25] region code, 3 ASCII  [28] ack
//   The last four bytes are left out of the crc: they are written again in place. NOR flash can clear bits without an
//   erase, so:
//     region 0xFF 0xFF 0xFF = "pending" (heard with no position); the code is written over it once it is known;
//     ack 0xFF = waiting; bit 0 cleared = delivered to MeshSonar; bit 2 cleared = expired, lost or rejected.
//   flags bit 0 (1 = upload): the record must reach MeshSonar (sharing was on, a packet). Records without it (GPS
//   points, packets heard with sharing off) are kept for the log download but are never counted as waiting.
// A power cut can only tear the record being written: its crc fails and the boot scan stops reading that sector there.
// When the ring is full the oldest sector is erased and reused; its waiting records are counted in lost().
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSJ {

struct Flash {                      // raw partition access; offsets are from the partition start
  virtual bool read(uint32_t off, void* dst, size_t n) = 0;
  virtual bool write(uint32_t off, const void* src, size_t n) = 0;   // NOR: only clears bits
  virtual bool erase(uint32_t sector) = 0;                             // one 4 KB sector to 0xFF
  virtual uint32_t size() = 0;
  virtual ~Flash() {}
};

enum : uint8_t { K_PACKET = 0, K_GPS = 1, K_DRIVE = 2 };
enum : uint8_t { F_UPLOAD = 0x01 };
enum : uint8_t { A_DELIVERED = 0x01, A_DROPPED = 0x04 };   // bits cleared in the ack byte

static const uint32_t SECTOR = 4096, SEC_HDR = 16, REC_HDR = 29, RAW_MAX = 184, OUT_HDR = 24;
static const uint32_t MAGIC = 0x314A534D;   // "MSJ1"

struct Rec {
  uint32_t seq, ts;
  uint16_t ms;
  int32_t lat, lon;                 // 1e-6 degrees, 0/0 = no position
  int8_t snr4, rssi;
  uint8_t kind, flags, len, ack;
  char region[4];                   // "CMH"; "" while pending (no position yet)
  uint8_t raw[RAW_MAX];
  bool waiting() const { return (flags & F_UPLOAD) && ack == 0xFF; }
  bool regionPending() const { return region[0] == 0; }
};

struct SecIdx {                     // RAM index, one per sector (rebuilt by the boot scan)
  uint32_t gen;                     // 0 = free
  uint32_t first_seq, last_seq, first_ts;
  uint16_t used;                    // bytes used, header included
  uint16_t waiting;                 // records with F_UPLOAD not yet acked
  uint16_t nopos;                   // waiting records whose region is pending
  uint16_t ver;                     // bumped on every write into the sector (read cache)
  uint16_t out;                     // bytes its records take in the log download ("mslog-v1", OUT_HDR + raw each)
};

struct RegionCount { char code[4]; uint32_t n; };

uint8_t crc8(const uint8_t* p, size_t n, uint8_t c = 0);

class Core {
public:
  // idx: room for size/SECTOR entries; buf: one SECTOR of scratch. Both owned by the caller (PSRAM on the radio).
  bool begin(Flash* f, SecIdx* idx, uint8_t* buf);
  bool ready() const { return fl != nullptr; }

  uint32_t append(Rec& r);          // gives r its seq (r.seq if that is ahead of nextSeq); 0 = flash error
  void raiseSeq(uint32_t next) { if (next > next_seq) next_seq = next; }
  uint32_t nextSeq() const { return next_seq; }

  // Clears `bits` in the ack byte of every record with seq in [a, b]; returns how many stopped waiting.
  uint32_t mark(uint32_t a, uint32_t b, uint8_t bits);
  // Writes the region of a record whose region is pending; true when it was written.
  bool setRegion(uint32_t seq, const char* code);
  // Marks waiting records heard before `cutoff_ts` as dropped (expired); returns how many.
  uint32_t expire(uint32_t cutoff_ts);

  // The first record with seq >= from that is waiting (waiting_only) or any record, and passes want (may be null).
  // Reads at most `budget` sectors: 1 found (out), 0 budget used (call again with the same from), -1 no more.
  // *resume is set to the seq to continue from on 0.
  typedef bool (*Want)(const Rec& r, void* ud);
  int next(uint32_t from, bool waiting_only, Want want, void* ud, Rec& out, int budget, uint32_t* resume);

  // the newest records first: the record with the highest seq <= from passing the filter (same return values)
  int prev(uint32_t from, bool waiting_only, Want want, void* ud, Rec& out, int budget, uint32_t* resume);

  uint32_t waiting() const;         // records waiting for MeshSonar
  uint32_t firstWaitingSeq() const; // approximate bounds (sector granularity), 0 when none
  uint32_t lastWaitingSeq() const;
  uint32_t oldestWaitingTs() const; // first record ts of the oldest sector with waiting records
  uint32_t lost() const { return lost_n; }
  uint32_t expired() const { return expired_n; }
  uint32_t sectors() const { return nsec; }
  uint32_t usedSectors() const;
  uint32_t bytesUsed() const;
  // waiting records per region; "" = region pending. Returns how many entries.
  int regionCounts(RegionCount* out, int max) const;
  uint32_t waitingIn(const char* code) const;   // "" = pending
  bool regionPendingAny() const;

  // The log download without reading flash: its size, and the sector that holds byte `off` (start = the offset of that
  // sector's first record, seq = that record or an earlier number). false past the end.
  uint32_t outSize() const;
  bool outSeek(uint32_t off, uint32_t& start, uint32_t& seq) const;

  // Raw byte stream of the journal in ring order (oldest sector first), for the log download. Each sector is SECTOR
  // bytes; free sectors are skipped. Returns the sector index of the k-th used sector, -1 past the end.
  int usedSectorAt(uint32_t k) const;

private:
  Flash* fl = nullptr;
  SecIdx* ix = nullptr;
  uint8_t* sb = nullptr;            // sector cache
  int sb_sec = -1; uint16_t sb_ver = 0;
  uint32_t nsec = 0;
  int head = -1;                    // sector being filled, -1 none yet
  uint32_t max_gen = 0, next_seq = 1;
  uint32_t lost_n = 0, expired_n = 0;
  static const int NREG = 16;
  RegionCount reg[NREG];            // reg[0] is "" (pending); "*" collects any past NREG

  bool load(int s);
  int parse(const uint8_t* p, uint32_t room, Rec& r) const;   // record length, 0 at the end, -1 torn
  void reg_add(const char* code, int d);
  int sec_of(uint32_t seq) const;
  bool open_next();
  void scan_sector(int s);
  void forget_sector(int s);
};

}  // namespace MSJ
