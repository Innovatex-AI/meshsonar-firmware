// MeshSonar offline journal, device side: see MSJournal.h.
#include "MSJournal.h"
#include <Arduino.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

namespace MSJournal {

using MSJ::Rec;

class PartFlash : public MSJ::Flash {
public:
  const esp_partition_t* p = nullptr;
  bool read(uint32_t off, void* d, size_t n) override { return esp_partition_read(p, off, d, n) == ESP_OK; }
  bool write(uint32_t off, const void* s, size_t n) override { return esp_partition_write(p, off, s, n) == ESP_OK; }
  bool erase(uint32_t s) override { return esp_partition_erase_range(p, s * MSJ::SECTOR, MSJ::SECTOR) == ESP_OK; }
  uint32_t size() override { return p->size; }
};

static PartFlash pf;
static MSJ::Core core;
static SemaphoreHandle_t lock = nullptr;
static TaskHandle_t task_h = nullptr;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static bool ok = false;

// RAM queues (PSRAM), filled by any task, emptied by the journal task
static const int QN = 192;
static Rec* q = nullptr; static volatile int q_r = 0, q_w = 0;
struct Mark { uint32_t a, b; uint8_t bits; };
static const int MN = 64;
static Mark marks[MN]; static volatile int m_r = 0, m_w = 0;
struct RegFix { uint32_t seq; char code[4]; };
static const int RN = 256;
static RegFix fixes[RN]; static volatile int r_r = 0, r_w = 0;
static volatile uint32_t next_seq = 1, ram_lost = 0;
static volatile uint32_t expire_cut = 0;

static void* ps(size_t n) { void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return p ? p : calloc(1, n); }

static bool queued_done(uint32_t seq) {   // a mark not yet written
  bool d = false;
  portENTER_CRITICAL(&mux);
  for (int i = m_r; i != m_w; i = (i + 1) % MN) if (seq >= marks[i].a && seq <= marks[i].b) { d = true; break; }
  portEXIT_CRITICAL(&mux);
  return d;
}

static void work() {   // journal task, lock held
  for (;;) {   // records first, so a mark that arrives right behind its record finds it
    Rec* r = nullptr;
    portENTER_CRITICAL(&mux);
    if (q_r != q_w) r = &q[q_r];
    portEXIT_CRITICAL(&mux);
    if (!r) break;
    core.append(*r);
    portENTER_CRITICAL(&mux); q_r = (q_r + 1) % QN; portEXIT_CRITICAL(&mux);
  }
  for (;;) {
    Mark m; bool have = false;
    portENTER_CRITICAL(&mux);
    if (m_r != m_w) { m = marks[m_r]; have = true; }
    portEXIT_CRITICAL(&mux);
    if (!have) break;
    core.mark(m.a, m.b, m.bits);
    portENTER_CRITICAL(&mux); m_r = (m_r + 1) % MN; portEXIT_CRITICAL(&mux);
  }
  for (;;) {
    RegFix f; bool have = false;
    portENTER_CRITICAL(&mux);
    if (r_r != r_w) { f = fixes[r_r]; have = true; }
    portEXIT_CRITICAL(&mux);
    if (!have) break;
    core.setRegion(f.seq, f.code);
    portENTER_CRITICAL(&mux); r_r = (r_r + 1) % RN; portEXIT_CRITICAL(&mux);
  }
  if (expire_cut) {
    uint32_t c = expire_cut; expire_cut = 0;
    uint32_t n = core.expire(c);
    if (n) Serial.printf("JOURNAL %lu record(s) expired (older than the server takes)\n", (unsigned long)n);
  }
}

static void task(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));   // every 2 s, or at once when asked (marks, a phone read)
    xSemaphoreTake(lock, portMAX_DELAY);
    work();
    xSemaphoreGive(lock);
  }
}

bool begin() {
  if (ok) return true;
  pf.p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x41, "mslog");
  if (!pf.p) { Serial.println("JOURNAL no mslog partition (flash the v2 partition table over USB)"); return false; }
  uint32_t ns = pf.p->size / MSJ::SECTOR;
  MSJ::SecIdx* ix = (MSJ::SecIdx*) ps(sizeof(MSJ::SecIdx) * ns);
  uint8_t* sb = (uint8_t*) ps(MSJ::SECTOR);
  q = (Rec*) ps(sizeof(Rec) * QN);
  lock = xSemaphoreCreateMutex();
  if (!ix || !sb || !q || !lock) { Serial.println("JOURNAL out of memory"); return false; }
  uint32_t t0 = millis();
  core.begin(&pf, ix, sb);
  next_seq = core.nextSeq();
  ok = true;
  xTaskCreatePinnedToCore(task, "msjrnl", 4096, nullptr, 1, &task_h, 0);
  Serial.printf("JOURNAL %lu KB, %lu sectors used, %lu waiting, next seq %lu (scan %lu ms)\n", (unsigned long)(pf.p->size / 1024),
                (unsigned long)core.usedSectors(), (unsigned long)core.waiting(), (unsigned long)next_seq, (unsigned long)(millis() - t0));
  return true;
}
bool ready() { return ok; }

uint32_t add(Rec& r) {
  if (!ok) { r.seq = 0; return 0; }
  uint32_t s = 0;
  portENTER_CRITICAL(&mux);
  int nw = (q_w + 1) % QN;
  if (nw != q_r) { r.seq = next_seq++; q[q_w] = r; q_w = nw; s = r.seq; }
  else ram_lost++;
  portEXIT_CRITICAL(&mux);
  if (!s) r.seq = 0;
  else if (((q_w - q_r + QN) % QN) >= 32 && task_h) xTaskNotifyGive(task_h);
  return s;
}

void mark(uint32_t a, uint32_t b, uint8_t bits) {
  if (!ok || b < a) return;
  bool full = false;
  for (;;) {
    portENTER_CRITICAL(&mux);
    int nw = (m_w + 1) % MN;
    full = nw == m_r;
    if (!full) { marks[m_w] = { a, b, bits }; m_w = nw; }
    portEXIT_CRITICAL(&mux);
    if (!full) break;
    if (task_h) xTaskNotifyGive(task_h);
    delay(2);   // 64 queued marks: the task is a few ms behind
  }
  if (task_h) xTaskNotifyGive(task_h);
}

void setRegion(uint32_t seq, const char* code) {
  if (!ok || !code || strlen(code) != 3) return;
  portENTER_CRITICAL(&mux);
  int nw = (r_w + 1) % RN;
  if (nw != r_r) { fixes[r_w].seq = seq; memcpy(fixes[r_w].code, code, 4); r_w = nw; }
  portEXIT_CRITICAL(&mux);
}

void flushSoon() { if (task_h) xTaskNotifyGive(task_h); }

struct Skip { MSJ::Core::Want want; void* ud; };
static bool skip_marked(const Rec& r, void* ud) {
  Skip* s = (Skip*)ud;
  if (r.waiting() && queued_done(r.seq)) return false;
  return !s->want || s->want(r, s->ud);
}

int next(uint32_t from, bool waiting_only, MSJ::Core::Want want, void* ud, Rec& out, int budget, uint32_t* resume) {
  if (resume) *resume = from;
  if (!ok) return -1;
  if (xSemaphoreTake(lock, 0) != pdTRUE) return 0;
  Skip s = { want, ud };
  int k = core.next(from, waiting_only, skip_marked, &s, out, budget, resume);
  xSemaphoreGive(lock);
  return k;
}

int prev(uint32_t from, bool waiting_only, MSJ::Core::Want want, void* ud, Rec& out, int budget, uint32_t* resume) {
  if (resume) *resume = from;
  if (!ok) return -1;
  if (xSemaphoreTake(lock, 0) != pdTRUE) return 0;
  Skip s = { want, ud };
  int k = core.prev(from, waiting_only, skip_marked, &s, out, budget, resume);
  xSemaphoreGive(lock);
  return k;
}

uint32_t waiting() { return ok ? core.waiting() : 0; }
uint32_t waitingIn(const char* code) { return ok ? core.waitingIn(code) : 0; }
int regionCounts(MSJ::RegionCount* out, int max) { return ok ? core.regionCounts(out, max) : 0; }
uint32_t firstWaitingSeq() { return ok ? core.firstWaitingSeq() : 0; }
uint32_t lastWaitingSeq() { return ok ? core.lastWaitingSeq() : 0; }
uint32_t oldestWaitingTs() { return ok ? core.oldestWaitingTs() : 0; }
uint32_t nextSeq() { return next_seq; }
void raiseSeq(uint32_t n) { portENTER_CRITICAL(&mux); if (n > next_seq) next_seq = n; portEXIT_CRITICAL(&mux); }
uint32_t lost() { return ram_lost + (ok ? core.lost() : 0); }
uint32_t expired() { return ok ? core.expired() : 0; }
uint32_t bytesUsed() { return ok ? core.bytesUsed() : 0; }
uint32_t capacity() { return ok ? pf.p->size : 0; }
uint32_t queued() { return (q_w - q_r + QN) % QN; }

void expireBefore(uint32_t cutoff) { expire_cut = cutoff; if (task_h) xTaskNotifyGive(task_h); }

// ------------------------------------------------------------------ log download, "mslog-v1" bytes
static uint32_t ex_total = 0, ex_off = 0, ex_seq = 0;   // the walk: byte offset ex_off is the start of record ex_seq
static uint8_t ex_rec[24 + MSJ::RAW_MAX]; static uint32_t ex_rec_n = 0, ex_rec_at = 0; static bool ex_have = false;

static uint32_t v1_bytes(const Rec& r, uint8_t* h) {
  h[0] = 0xA5; h[1] = r.kind; h[2] = r.len; h[3] = (uint8_t)r.snr4;
  memcpy(h + 4, &r.seq, 4); memcpy(h + 8, &r.ts, 4); memcpy(h + 12, &r.ms, 2);
  h[14] = (uint8_t)r.rssi; h[15] = (uint8_t)(0x80 | ((r.flags & MSJ::F_UPLOAD) ? 1 : 0));
  memcpy(h + 16, &r.lat, 4); memcpy(h + 20, &r.lon, 4);
  memcpy(h + 24, r.raw, r.len);
  return 24 + r.len;
}

uint32_t exportBegin() {
  if (!ok) return 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  work();   // queued records first
  uint32_t total = core.outSize();   // from the index: reading a full journal here took seconds and restarted the radio
  xSemaphoreGive(lock);
  ex_total = total; ex_off = 0; ex_seq = 0; ex_have = false;
  return total;
}

int exportRead(uint32_t off, uint8_t* dst, uint32_t n) {
  if (!ok) return 0;
  if (xSemaphoreTake(lock, pdMS_TO_TICKS(200)) != pdTRUE) return -1;
  if (off < (ex_have ? ex_rec_at : ex_off) || off > (ex_have ? ex_rec_at + ex_rec_n : ex_off)) {   // a jump: start at its sector
    ex_have = false; ex_off = ex_seq = 0;
    if (!core.outSeek(off, ex_off, ex_seq)) { xSemaphoreGive(lock); return 0; }
  }
  uint32_t done = 0;
  while (done < n && off + done < ex_total) {
    uint32_t want = off + done;
    if (!ex_have || want >= ex_rec_at + ex_rec_n) {
      if (ex_have) { ex_off = ex_rec_at + ex_rec_n; ex_have = false; }
      Rec r; uint32_t res;
      if (core.next(ex_seq, false, nullptr, nullptr, r, 1 << 20, &res) != 1) break;
      ex_rec_n = v1_bytes(r, ex_rec); ex_rec_at = ex_off; ex_seq = r.seq + 1; ex_have = true;
      continue;
    }
    uint32_t k = ex_rec_at + ex_rec_n - want; if (k > n - done) k = n - done;
    memcpy(dst + done, ex_rec + (want - ex_rec_at), k);
    done += k;
  }
  xSemaphoreGive(lock);
  return (int)done;
}

}  // namespace MSJournal
