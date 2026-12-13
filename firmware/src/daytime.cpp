#include "daytime.h"

#include <time.h>

namespace daytime {
namespace {

constexpr uint8_t PAL[24][4][3] = {
    {{70, 60, 170}, {120, 90, 200}, {60, 100, 190}, {150, 110, 210}},
    {{60, 55, 160}, {110, 80, 190}, {55, 90, 180}, {130, 95, 200}},
    {{55, 50, 150}, {100, 70, 180}, {50, 85, 170}, {120, 85, 190}},
    {{60, 50, 150}, {110, 70, 170}, {60, 80, 170}, {130, 80, 180}},
    {{80, 60, 160}, {140, 80, 170}, {70, 90, 180}, {160, 90, 170}},
    {{120, 80, 190}, {220, 120, 170}, {110, 110, 210}, {240, 150, 160}},
    {{200, 110, 170}, {255, 160, 140}, {170, 130, 220}, {255, 190, 150}},
    {{255, 140, 110}, {255, 200, 110}, {240, 120, 150}, {255, 220, 140}},
    {{255, 160, 80}, {255, 215, 90}, {250, 130, 110}, {255, 235, 130}},
    {{255, 180, 60}, {140, 220, 120}, {255, 140, 90}, {250, 230, 110}},
    {{60, 170, 240}, {150, 230, 140}, {255, 200, 90}, {110, 210, 170}},
    {{0x2F, 0x80, 0xE8}, {0x8F, 0xE0, 0xA6}, {0x96, 0xD0, 0xF2}, {0x1F, 0x9A, 0x5A}},
    {{40, 140, 235}, {120, 230, 170}, {140, 220, 245}, {40, 170, 110}},
    {{30, 180, 220}, {100, 235, 200}, {120, 200, 255}, {30, 150, 170}},
    {{40, 200, 200}, {170, 240, 150}, {80, 170, 250}, {60, 190, 140}},
    {{80, 210, 160}, {230, 230, 110}, {70, 180, 230}, {120, 210, 100}},
    {{250, 200, 70}, {255, 150, 80}, {120, 200, 140}, {255, 220, 120}},
    {{255, 170, 60}, {255, 120, 90}, {255, 210, 100}, {240, 110, 130}},
    {{255, 130, 70}, {255, 90, 120}, {255, 180, 80}, {200, 90, 190}},
    {{250, 100, 110}, {220, 80, 180}, {255, 150, 90}, {160, 90, 220}},
    {{200, 90, 200}, {130, 100, 240}, {240, 110, 160}, {100, 130, 240}},
    {{150, 90, 220}, {90, 120, 240}, {200, 100, 200}, {80, 150, 230}},
    {{100, 80, 210}, {70, 120, 220}, {150, 90, 210}, {80, 140, 210}},
    {{80, 65, 190}, {110, 90, 210}, {60, 110, 200}, {140, 100, 210}},
};

struct Key { float h, v; };
float curve(const Key *k, int n, float h) {
  for (int i = 0; i < n - 1; i++)
    if (h >= k[i].h && h <= k[i + 1].h)
      return style::lerp(k[i].v, k[i + 1].v, style::ease((h - k[i].h) / (k[i + 1].h - k[i].h)));
  return k[n - 1].v;
}
constexpr float SLEEP_FROM_H = 23.5f, SLEEP_TO_H = 9.0f;
constexpr Key SCREEN[] = {{0, 0.30f}, {8.5f, 0.30f}, {9.5f, 1}, {20, 1}, {22, 0.6f}, {23.5f, 0.30f}, {24, 0.30f}};
constexpr Key RING[] = {{0, 0.15f}, {8.5f, 0.15f}, {9.5f, 1}, {20, 1}, {22, 0.5f}, {23.5f, 0.15f}, {24, 0.15f}};
constexpr Key SOUND[] = {{0, 0.6f}, {21, 1}, {22, 0.6f}, {24, 0.6f}};

}

bool valid() { return time(nullptr) > 1700000000; }

int daySec() {
  if (!valid()) return -1;
  time_t t = time(nullptr);
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec;
}

void hhmm(char out[5]) {
  const int s = daySec();
  if (s < 0) { strcpy(out, "----"); return; }
  snprintf(out, 5, "%02d%02d", s / 3600, (s / 60) % 60);
}

void digitColors(int ds, float out[4][3]) {
  const int hr = ds >= 0 ? (ds / 3600) % 24 : 11;
  const float f = ds >= 0 ? (ds % 3600) / 3600.0f : 0;
  for (int i = 0; i < 4; i++)
    for (int c = 0; c < 3; c++) out[i][c] = style::lerp(PAL[hr][i][c], PAL[(hr + 1) % 24][i][c], f);
}

style::RGB accent(int ds) {
  float c[4][3];
  digitColors(ds, c);
  float m[3] = {0, 0, 0};
  for (int i = 0; i < 4; i++)
    for (int k = 0; k < 3; k++) m[k] += c[i][k] / 4;
  const float mx = max(m[0], max(m[1], m[2]));
  const float s = mx > 0 ? 255.0f / mx : 1;
  return {(uint8_t)(m[0] * s), (uint8_t)(m[1] * s), (uint8_t)(m[2] * s)};
}

float screenLevel(int ds) { return ds < 0 ? 1 : curve(SCREEN, 7, ds / 3600.0f); }
float ringLevel(int ds) { return ds < 0 ? 1 : curve(RING, 7, ds / 3600.0f); }
bool sleepTime(int ds) { return ds >= 0 && (ds < SLEEP_TO_H * 3600 || ds >= SLEEP_FROM_H * 3600); }
bool quiet(int ds) { return sleepTime(ds); }
float soundGain(int ds, bool alarm) {
  if (ds < 0) return 1;
  if (quiet(ds)) return alarm ? 0.4f : 0;
  float h = ds / 3600.0f;
  return h < 21 ? 1 : curve(SOUND, 4, h);
}

}
