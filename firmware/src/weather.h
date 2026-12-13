#pragma once
#include <Arduino.h>

#include "lgfx_bubo.h"

namespace weather {

struct Data {
  bool ok = false;
  float temp = 0, feels = 0, tmax = 0, tmin = 0;
  int code = 0;
  bool day = true;
  int rainPct = 0;
  uint32_t version = 0;
};

void begin(float lat, float lon, const char *city);
bool get(Data &d);
void refreshNow();
const char *city();
const char *words(int code);
void drawIcon(LGFX_Sprite &s, float cx, float cy, float size, int code, bool day, uint32_t t);
bool animated(int code);
void eyeSpot(int code, bool day, float cx, float cy, float size, float &ex, float &ey, float &r, float &dx);
void demo(int code, bool day);
void demoOff();

}
