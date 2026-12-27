// MeshSonar Firmware (GPL-3.0). Flash writes off the main loop (0.4).
// SPIFFS writes stall for hundreds of ms to ~2 s when the file system erases or moves pages; done on the main loop they
// froze the screen, touch and the mesh (profiled on Andy's V4: message details save 1.9 s, packet log append 1 s).
// Jobs are copied into PSRAM and written in order by one low-priority task (4 KB stack, core 0), so a log append can
// never land before an earlier one. Readers on other tasks may see a file just before or after a job; the log reader
// already treats a short last record as the end.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace MSFs {
  void begin();
  bool append(const char* path, const void* data, size_t n);   // append bytes to a file (created if missing)
  bool replace(const char* path, const void* data, size_t n);  // whole file: written to path + ".tmp", then renamed
  bool rotate(const char* path, const char* old_path);        // remove old_path, rename path to old_path
  bool remove(const char* path);                               // delete a file, in order with the other jobs
  // A text was sent: no job runs for that long, so the radio is back on receive for the answer (a job stops the whole chip).
  // A job waits 2.5 s at most; a restart does not wait.
  void hold(uint32_t ms);
  void drain(uint32_t max_ms);                                 // wait until queued jobs are written (before a restart)
  uint32_t pending();                                          // jobs waiting
  uint32_t dropped();                                          // jobs refused (queue full or no memory)
  uint32_t wroteMs();                                          // time spent writing since the start
  uint32_t slowestMs();                                        // slowest job, for "prof"
  // SPIFFS only marks deleted data. With no empty blocks left, every write first has to clean up, which held the radio for
  // seconds. So the same task cleans up while it has no jobs, one block at a time, until IDLE_FREE bytes are ready to write.
  static const uint32_t IDLE_FREE = 384 * 1024;
  void idleStats(uint32_t* ready, uint32_t* steps, uint32_t* slowest_ms);   // bytes known ready, blocks cleaned, slowest step
}
