#pragma once
#include "eyes.h"
#include "ui.h"

namespace pages {

struct PomoInfo {
  uint8_t phase = 0;
  bool paused = false;
  bool done = false;
  uint32_t leftS = 0, totalS = 1;
};
PomoInfo pomoInfo();

extern eyes::Animator bigEyes;

void begin(LGFX_Device &lcd);
double tiltClock();
float tilt(int row, int k, double t);
void hover(bool on);

ui::Page &bubo();
ui::Page &clock();
ui::Page &weather();
ui::Page &pomodoro();
ui::Page &calendar();
ui::Page &simple();

}
