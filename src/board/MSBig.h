// MeshSonar Firmware (GPL-3.0). Large scratch arrays: they live in PSRAM, so internal memory stays free for
// Bluetooth, Wi-Fi and TLS. MS_BIG(char, text, [1400]);
#pragma once
#include <esp_heap_caps.h>
inline void* ms_big(size_t n) { void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return p ? p : calloc(1, n); }
#define MS_BIG(T, name, dims) static T (&name) dims = *(T(*) dims) ms_big(sizeof(T dims))
