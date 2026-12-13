#pragma once
#include <Arduino.h>
#include "lgfx_bubo.h"
#include <ESP_I2S.h>

namespace audio {

enum class Sound : uint8_t {
  Chirp,
  Curious,
  Tap,
  Sleep,
  Wake,
  PomoStart,
  PomoStop,
  PomoPause,
  Chime,
  BreakOver,
  Love,
  Skip,
};

void begin(I2SClass &i2s, uint32_t sampleRate);
void play(Sound s, float gain = 1);
void tone(float hz, uint32_t ms, float gain = 1);
bool busy();

void playVoice(const int16_t *pcm, size_t samples, float gain = 1);
void stopVoice();
bool voicePlaying();
float voiceProgress();

size_t readMic(int16_t *buf, size_t maxSamples);

}
