// Just enough Arduino to run src/board/MSTouch.cpp on a computer: time that the test moves, pins, a silent Serial.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define FALLING 2
#define IRAM_ATTR
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
inline uint32_t host_ms = 1000;
inline uint32_t millis() { return host_ms; }
inline void delay(uint32_t ms) { host_ms += ms; }
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalPinToInterrupt(int p) { return p; }
inline void attachInterrupt(int, void (*)(), int) {}
struct HostSerial { template <typename... A> int printf(const char*, A...) { return 0; } };
inline HostSerial Serial;
