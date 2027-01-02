// MeshSonar Firmware (GPL-3.0). The ThinkNode M9's keyboard: its own chip on its own I2C bus (GPIO20 data, GPIO21 clock).
// Read by a small task, because the chip keeps only the last key and the main loop can be busy for a second.
// MSKbd::poll() (src/ui/MSKeyboard.h) hands the keys to MSUI::keyInput.
#pragma once
#include <stdint.h>

namespace MSKeysM9 {
void begin();             // waits up to 1.5 s for the chip, which starts slower than the radio
uint8_t address();        // 0x6C = older hardware, 0x6D = newer, 0 = no answer yet
uint8_t lastCode();       // as the chip sent it (Device info)
uint32_t count();
void keyLight(uint8_t v);  // 0..255; the chip lights its keys by itself for a while after a press
}
