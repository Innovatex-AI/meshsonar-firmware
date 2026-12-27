// MeshSonar Firmware (GPL-3.0). The ThinkNode M9's keyboard: its own chip on its own I2C bus (GPIO20 data, GPIO21 clock).
// Read by a small task, because the chip keeps only the last key and the main loop can be busy for a second.
#pragma once
#include <stdint.h>

namespace MSKeysM9 {
void begin();             // waits up to 1.5 s for the chip, which starts slower than the radio
void poll();              // from the UI loop: hands the waiting keys to MSUI::keyInput
uint8_t address();        // 0x6C = older hardware, 0x6D = newer, 0 = no answer yet
uint8_t lastCode();       // as the chip sent it (hardware check)
uint32_t count();
}
