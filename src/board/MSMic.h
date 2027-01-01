// MeshSonar Firmware (GPL-3.0). T-Deck: voice notes. The two microphones (ES7210 on I2C 0x40, I2S port 1) into PSRAM, and a
// recording out of PSRAM to the speaker (I2S port 0, the one MSBuzzer uses while it sounds). 16 kHz, 16 bit, one channel.
// The card is never touched here: the screens' loop moves the sound between PSRAM and the card, as all use of that bus does.
#pragma once
#ifdef MS_TDECK_UI
#include <stdint.h>
#include <stddef.h>
namespace MSMic {
static const int RATE = 16000, MAX_S = 60;
bool present();                      // the microphone chip answers
bool recStart(const char** why);     // false: why says what is missing
void recStop();                      // the last block may still come: recording() turns false
bool recording();
const int16_t* data(); uint32_t samples();   // what has been recorded so far (valid until free())
int  level();                        // 0..100, for the meter
bool playStart(size_t total_samples);        // takes room for that many; fill with playData()
int16_t* playBuf(); void playLoaded(uint32_t n);   // n samples are in the buffer now
void playStop(); bool playing(); uint32_t played();
void freeBuf();                      // after recording or playing
}
#endif
