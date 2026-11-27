#pragma once
// test stand-in: a counting allocator with a hard cap (the real one is ESP-IDF's multi_heap on a PSRAM arena)
#include <stdlib.h>
#include <malloc/malloc.h>
typedef struct th { size_t cap, used, minfree; } *multi_heap_handle_t;
static inline multi_heap_handle_t multi_heap_register(void* start, size_t size) { multi_heap_handle_t h = (multi_heap_handle_t)start; h->cap = size - 64; h->used = 0; h->minfree = h->cap; return h; }
static inline void* multi_heap_malloc(multi_heap_handle_t h, size_t n) { if (h->used + n + 8 > h->cap) return 0; void* p = malloc(n); h->used += malloc_size(p) + 8; if (h->cap - h->used < h->minfree) h->minfree = h->cap - h->used; return p; }
static inline void multi_heap_free(multi_heap_handle_t h, void* p) { if (p) { h->used -= malloc_size(p) + 8; free(p); } }
static inline void* multi_heap_realloc(multi_heap_handle_t h, void* p, size_t n) { size_t old = p ? malloc_size(p) + 8 : 0; if (h->used - old + n + 8 > h->cap) return 0; void* q = realloc(p, n); if (!q) return 0; h->used = h->used - old + malloc_size(q) + 8; if (h->cap - h->used < h->minfree) h->minfree = h->cap - h->used; return q; }
static inline size_t multi_heap_free_size(multi_heap_handle_t h) { return h->cap - h->used; }
static inline size_t multi_heap_minimum_free_size(multi_heap_handle_t h) { return h->minfree; }
