#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <time.h>
#include <ctype.h>
#include <math.h>
#include <sys/time.h>
#define MS_FW_VERSION "0.1.0"
static inline time_t ms_fake_time() { return time(0); }
extern uint32_t g_ms_offset;   // the test moves the clock forward between calls (timers, packet ages)
static inline uint32_t millis() { struct timeval tv; gettimeofday(&tv, 0); return (uint32_t)(tv.tv_sec * 1000ULL + tv.tv_usec / 1000) + g_ms_offset; }
struct SerialT { void printf(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); } void println(const char* s) { puts(s); } void flush() { fflush(stdout); } };
static SerialT Serial;
// FreeRTOS stand-ins for the stack check: the test sets a pretend stack bottom
extern uint8_t* g_stack_base;
static inline uint8_t* pxTaskGetStackStart(void*) { return g_stack_base; }
