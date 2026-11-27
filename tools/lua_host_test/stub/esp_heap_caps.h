#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
static inline void* heap_caps_malloc(size_t n, int c) { (void)c; return malloc(n); }
static inline void* heap_caps_calloc(size_t n, size_t s, int c) { (void)c; return calloc(n, s); }
static inline void heap_caps_free(void* p) { free(p); }
static inline size_t heap_caps_get_largest_free_block(int c) { (void)c; return 200 * 1024; }
static inline size_t heap_caps_get_free_size(int c) { (void)c; return 200 * 1024; }
