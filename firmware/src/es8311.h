#pragma once
#include <Arduino.h>
#include <Wire.h>

// ES8311 register sequence ported from Espressif's es8311 codec component (Apache-2.0).
namespace es8311 {

bool begin(TwoWire &wire, uint8_t addr);
bool setVolume(int percent);
bool setMute(bool mute);
bool setMicGain(uint8_t step);
uint16_t chipId();

}
