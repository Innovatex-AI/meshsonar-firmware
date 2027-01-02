// MeshSonar Firmware (GPL-3.0).
// The list of file names in the radio's storage, read once at start.
//
// SPIFFS has no directory: to say that a file is not there it reads through the whole 3.4 MB. The start asks for dozens of
// files that usually don't exist (.tmp and .new copies left by a power cut), and that made it take more than 30 seconds on
// a T-Deck. With this list the answer "not there" costs nothing.
#pragma once
#include <Print.h>

namespace MSFsNames {
void begin();               // right after the storage is mounted, before other tasks use it
void report(Print& out);
}
