#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
extern unsigned long g_millis;
static inline unsigned long millis() { return g_millis; }
