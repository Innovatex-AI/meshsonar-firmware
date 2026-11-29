// Drive engine (placeholder until the engine lands: no drive, no points).
#include "MSDrive.h"
namespace MSDrive {
State state() { return IDLE; }
uint32_t startedAt() { return 0; }
int pointCount() { return 0; }
bool point(int, Point&) { return false; }
uint32_t version() { return 0; }
}  // namespace MSDrive
