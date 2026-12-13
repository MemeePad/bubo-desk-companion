#include "es8311.h"

namespace es8311 {
namespace {
TwoWire *bus = nullptr;
uint8_t address = 0x18;

bool wr(uint8_t reg, uint8_t val) {
  bus->beginTransmission(address);
  bus->write(reg);
  bus->write(val);
  return bus->endTransmission() == 0;
}

bool rd(uint8_t reg, uint8_t &val) {
  bus->beginTransmission(address);
  bus->write(reg);
  if (bus->endTransmission(false) != 0) return false;
  if (bus->requestFrom(address, (uint8_t)1) != 1) return false;
  val = bus->read();
  return true;
}

bool rmw(uint8_t reg, uint8_t keepMask, uint8_t setBits) {
  uint8_t v;
  if (!rd(reg, v)) return false;
  return wr(reg, (v & keepMask) | setBits);
}
}

bool begin(TwoWire &wire, uint8_t addr) {
  bus = &wire;
  address = addr;
  bool ok = true;

  ok &= wr(0x00, 0x1F);
  delay(20);
  ok &= wr(0x00, 0x00);
  ok &= wr(0x00, 0x80);

  ok &= wr(0x01, 0x3F);
  ok &= rmw(0x06, ~(1 << 5), 0);

  ok &= rmw(0x02, 0x07, 0x00);
  ok &= wr(0x03, 0x10);
  ok &= wr(0x04, 0x10);
  ok &= wr(0x05, 0x00);
  ok &= rmw(0x06, 0xE0, 4 - 1);
  ok &= rmw(0x07, 0xC0, 0x00);
  ok &= wr(0x08, 0xFF);

  ok &= rmw(0x00, 0xBF, 0);
  ok &= wr(0x09, 0x0C);
  ok &= wr(0x0A, 0x0C);

  ok &= wr(0x0D, 0x01);
  ok &= wr(0x0E, 0x02);
  ok &= wr(0x12, 0x00);
  ok &= wr(0x13, 0x10);
  ok &= wr(0x1C, 0x6A);
  ok &= wr(0x37, 0x08);

  ok &= wr(0x17, 0xC8);
  ok &= wr(0x14, 0x1A);

  return ok;
}

bool setVolume(int percent) {
  percent = constrain(percent, 0, 100);
  uint8_t reg = percent == 0 ? 0 : (uint8_t)(percent * 256 / 100 - 1);
  return wr(0x32, reg);
}

bool setMute(bool mute) { return rmw(0x31, ~((1 << 6) | (1 << 5)), mute ? ((1 << 6) | (1 << 5)) : 0); }

bool setMicGain(uint8_t step) { return wr(0x16, step > 7 ? 7 : step); }

uint16_t chipId() {
  uint8_t hi = 0, lo = 0;
  if (!rd(0xFD, hi) || !rd(0xFE, lo)) return 0;
  return (hi << 8) | lo;
}

}
