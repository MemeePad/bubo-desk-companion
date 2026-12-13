#include "audio.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <math.h>

namespace audio {
namespace {

constexpr float C5 = 523.25f, D5 = 587.33f, E5 = 659.25f, G5 = 783.99f, A5 = 880.0f;
constexpr float C6 = 1046.5f, D6 = 1174.66f, E6 = 1318.51f, G6 = 1567.98f, A6 = 1760.0f, C7 = 2093.0f;

struct Item {
  Sound s;
  float gain;
  float hz;
  uint16_t ms;
  bool isTone;
  bool isVoice = false;
};

I2SClass *out = nullptr;
uint32_t rate = 16000;
QueueHandle_t q = nullptr;
volatile bool playing = false;
const int16_t *volatile voicePcm = nullptr;
volatile size_t voiceLen = 0, voicePos = 0;
volatile float voiceGain = 1;
volatile bool voiceStop = false;
float phase = 0;

void note(float f0, float f1, uint32_t ms, float amp) {
  const int N = 256;
  int16_t buf[N];
  const uint32_t total = rate * ms / 1000;
  const uint32_t att = rate * 6 / 1000;
  const uint32_t rel = min<uint32_t>(total / 3, rate * 40 / 1000);
  uint32_t i = 0;
  while (i < total) {
    const int n = min<uint32_t>(N, total - i);
    for (int k = 0; k < n; k++, i++) {
      const float t = (float)i / total;
      const float f = f0 * powf(f1 / f0, t);
      float env = 1;
      if (i < att) env = (float)i / att;
      else if (total - i < rel) env = (float)(total - i) / rel;
      env = env * env * (3 - 2 * env);
      buf[k] = (int16_t)(sinf(phase) * amp * env * 32767.0f);
      phase += 2.0f * (float)M_PI * f / rate;
      if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
    }
    out->write((uint8_t *)buf, n * sizeof(int16_t));
  }
}

void rest(uint32_t ms) {
  int16_t z[128] = {0};
  uint32_t total = rate * ms / 1000;
  while (total) {
    const uint32_t n = min<uint32_t>(128, total);
    out->write((uint8_t *)z, n * 2);
    total -= n;
  }
}

void render(Sound s, float g) {
  const float A = 0.32f * g;
  switch (s) {
    case Sound::Chirp: note(E5, G5, 70, A); note(A5, C6, 90, A); break;
    case Sound::Curious: note(C5, C5, 60, A * 0.6f); note(C5, G5, 110, A * 0.7f); break;
    case Sound::Tap: note(G5, G5, 35, A * 0.45f); break;
    case Sound::Sleep: note(C6, C5, 300, A * 0.8f); break;
    case Sound::Wake: note(C5, C6, 240, A * 0.8f); break;
    case Sound::PomoStart: note(G5, G5, 80, A); rest(40); note(D6, D6, 120, A); break;
    case Sound::PomoStop: note(G5, C5, 200, A * 0.8f); break;
    case Sound::PomoPause: note(E5, E5, 90, A * 0.7f); break;
    case Sound::Chime:
      for (float f : {C6, E6, G6}) { note(f, f, 140, A); rest(50); }
      note(C7, C7, 280, A * 0.7f);
      break;
    case Sound::BreakOver: note(G5, G5, 120, A); rest(60); note(C6, C6, 200, A); break;
    case Sound::Love:
      for (float f : {E6, G6, A6}) { note(f, f, 110, A * 0.8f); rest(30); }
      note(C7, C7, 320, A * 0.6f);
      break;
    case Sound::Skip: note(D6, A6, 70, A * 0.6f); break;
  }
  rest(20);
}

void voice() {
  const int N = 256;
  int16_t buf[N];
  const uint32_t fade = rate / 100;
  while (voicePos < voiceLen && !voiceStop) {
    const size_t n = min<size_t>(N, voiceLen - voicePos);
    for (size_t k = 0; k < n; k++) {
      const size_t i = voicePos + k;
      float g = voiceGain;
      if (i < fade) g *= (float)i / fade;
      if (voiceLen - i < fade) g *= (float)(voiceLen - i) / fade;
      buf[k] = (int16_t)(voicePcm[i] * g);
    }
    out->write((uint8_t *)buf, n * 2);
    voicePos += n;
  }
  voiceLen = 0;
  voiceStop = false;
  rest(20);
}

void task(void *) {
  Item it;
  for (;;) {
    if (xQueueReceive(q, &it, portMAX_DELAY) != pdTRUE) continue;
    playing = true;
    if (it.isVoice) voice();
    else if (it.isTone) { note(it.hz, it.hz, it.ms, 0.4f * it.gain); rest(20); }
    else render(it.s, it.gain);
    playing = uxQueueMessagesWaiting(q) > 0;
  }
}

}

void begin(I2SClass &i2s, uint32_t sampleRate) {
  out = &i2s;
  rate = sampleRate;
  q = xQueueCreate(6, sizeof(Item));
  xTaskCreatePinnedToCore(task, "audio", 4096, nullptr, 3, nullptr, 0);
}

void play(Sound s, float gain) {
  if (!q || gain <= 0.01f) return;
  Item it{s, gain, 0, 0, false};
  xQueueSend(q, &it, 0);
}

void tone(float hz, uint32_t ms, float gain) {
  if (!q) return;
  Item it{Sound::Tap, gain, hz, (uint16_t)min<uint32_t>(ms, 5000), true};
  xQueueSend(q, &it, 0);
}

bool busy() { return playing || (q && uxQueueMessagesWaiting(q) > 0); }

void playVoice(const int16_t *pcm, size_t samples, float gain) {
  if (!q || !pcm || !samples) return;
  stopVoice();
  voicePcm = pcm;
  voicePos = 0;
  voiceGain = gain;
  voiceLen = samples;
  Item it{Sound::Tap, gain, 0, 0, false, true};
  xQueueSend(q, &it, pdMS_TO_TICKS(50));
}

void stopVoice() {
  if (!voiceLen) return;
  voiceStop = true;
  for (int i = 0; i < 50 && voiceLen; i++) delay(2);
}

bool voicePlaying() { return voiceLen > 0; }
float voiceProgress() { return voiceLen ? (float)voicePos / voiceLen : 0; }

size_t readMic(int16_t *buf, size_t maxSamples) {
  if (!out) return 0;
  return out->readBytes((char *)buf, maxSamples * 2) / 2;
}

}
