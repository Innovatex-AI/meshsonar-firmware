#include "MSImu.h"

// DA217 registers (MiraMEMS datasheet): 0x01 chip ID (0x13), 0x02..0x07 X/Y/Z LSB+MSB (14-bit, left aligned),
// 0x0F range/resolution, 0x10 ODR/axis enable, 0x11 power mode (bit 7 = suspend).
bool MSImu::writeReg(uint8_t r, uint8_t v) {
  Wire.beginTransmission(_addr); Wire.write(r); Wire.write(v);
  return Wire.endTransmission() == 0;
}

bool MSImu::readRegs(uint8_t r, uint8_t* out, int n) {
  Wire.beginTransmission(_addr); Wire.write(r);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)_addr, n) != n) return false;
  for (int i = 0; i < n; i++) out[i] = Wire.read();
  return true;
}

bool MSImu::begin() {
  static const uint8_t addrs[] = { 0x26, 0x27 };
  for (uint8_t a : addrs) {
    _addr = a;
    uint8_t id = 0;
    if (readRegs(0x01, &id, 1) && id == 0x13) {
      writeReg(0x0F, 0x40);   // +/-2 g, 14-bit (value read back from the part at power-up)
      writeReg(0x10, 0x06);   // 62.5 Hz, all axes on
      writeReg(0x11, 0x1E);   // normal mode (clear suspend bit)
      delay(5);
      _ok = true;
      return true;
    }
  }
  _addr = 0;
  return false;
}

bool MSImu::read(int& x, int& y, int& z) {
  if (!_ok) return false;
  uint8_t b[6];
  if (!readRegs(0x02, b, 6)) return false;
  // 14-bit two's complement, left aligned: shift right 2 gives about 4096 counts per g at +/-2 g; scale to ~1000/g
  x = ((int16_t)((b[1] << 8) | b[0]) >> 2) / 4;
  y = ((int16_t)((b[3] << 8) | b[2]) >> 2) / 4;
  z = ((int16_t)((b[5] << 8) | b[4]) >> 2) / 4;
  return true;
}
