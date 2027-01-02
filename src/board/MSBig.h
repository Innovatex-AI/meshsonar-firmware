// MeshSonar Firmware (GPL-3.0). Large scratch arrays: on the T-Deck they live in PSRAM, so internal memory stays free for
// Bluetooth and Wi-Fi. Other boards keep them as plain statics. MS_BIG(char, text, [1400]);
#pragma once
#ifdef MS_TDECK_UI
#include <esp_heap_caps.h>
inline void* ms_big(size_t n) { void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); return p ? p : calloc(1, n); }
#define MS_BIG(T, name, dims) static T (&name) dims = *(T(*) dims) ms_big(sizeof(T dims))
#else
#define MS_BIG(T, name, dims) static T name dims
#endif
