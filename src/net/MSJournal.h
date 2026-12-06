// MeshSonar offline journal on the radio: the "mslog" partition (data, subtype 0x41, 1.5 MiB) as a ring of 4 KB
// sectors (format and rules: MSJournalCore.h; design: plan/research/C-store-forward-handoff.md 3.1).
//
// Threads. Everything that writes or erases flash runs in one low-priority task ("msjrnl", core 0): appends, the
// delivered marks, region fixes and expiry. The main loop only queues them (RAM, no flash) and reads. A read takes the
// journal lock without waiting: while the task holds it (an erase takes up to ~50 ms) a read answers "busy, call
// again" (0), so the main loop never waits on flash. Records are numbered (seq) when they are queued, so the live
// push to the phone can use the seq at once; they are readable from flash about 2 s later.
#pragma once
#include <stdint.h>
#include "MSJournalCore.h"

namespace MSJournal {
  bool begin();                       // setup(): find the partition, scan it (about 0.2 s), start the task
  bool ready();

  // Queue a record (any task). r.seq is set; returns it, 0 when the RAM queue is full (counted in lost()).
  uint32_t add(MSJ::Rec& r);
  // Queue "delivered" (or dropped) for seqs a..b inclusive. Readers skip them at once.
  void mark(uint32_t a, uint32_t b, uint8_t bits = MSJ::A_DELIVERED);
  // Queue a region for a record heard with none.
  void setRegion(uint32_t seq, const char* code);
  void flushSoon();                   // write queued records now (before a phone reads the backlog)
  void expireBefore(uint32_t cutoff_ts);   // queue: waiting records heard before this are dropped (counted in expired())

  // Reads (main loop). Same values as MSJ::Core::next/prev; records queued as delivered are skipped.
  int next(uint32_t from, bool waiting_only, MSJ::Core::Want want, void* ud, MSJ::Rec& out, int budget, uint32_t* resume);
  int prev(uint32_t from, bool waiting_only, MSJ::Core::Want want, void* ud, MSJ::Rec& out, int budget, uint32_t* resume);

  uint32_t waiting();                 // records waiting for MeshSonar (approximate while marks are queued)
  uint32_t waitingIn(const char* code);   // "" = region pending
  int regionCounts(MSJ::RegionCount* out, int max);
  uint32_t firstWaitingSeq();
  uint32_t lastWaitingSeq();
  uint32_t oldestWaitingTs();
  uint32_t nextSeq();
  void raiseSeq(uint32_t next);       // number new records from at least this (setup)
  uint32_t lost();                    // RAM queue full + waiting records in a sector the ring reused
  uint32_t expired();
  uint32_t bytesUsed();
  uint32_t capacity();
  uint32_t queued();                  // records in the RAM queue

  // Log download in the old "mslog-v1" byte format (24-byte header + raw per record, oldest first) so the app's and
  // the web page's analyzers keep working. exportBegin returns the total size (one pass over the journal);
  // exportRead fills up to n bytes at off (any order; a jump back restarts the walk). -1: busy, call again.
  uint32_t exportBegin();
  int exportRead(uint32_t off, uint8_t* dst, uint32_t n);
}
