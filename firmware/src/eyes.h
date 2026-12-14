#pragma once
#include <Arduino.h>

#include "lgfx_bubo.h"
#include "style.h"

namespace eyes {

enum class Face : uint8_t { Neutral, Happy, Sleep, Listen, Love, Curious, Focus };
const char *name(Face f);

class Animator {
 public:
  void set(Face f, uint32_t holdMs = 0);
  void hover(bool on) { hover_ = on; }
  Face base() const { return base_; }
  Face shown() const { return to_; }
  void blinkNow() { nextBlink_ = 0; }

  bool tick(uint32_t now);
  void draw(LGFX_Sprite &s, float cx, float cy, float R, float dx, uint32_t now);
  bool moving() const { return animating_ || blinking_ || glancing_; }

 private:
  Face wanted(uint32_t now) const;
  style::Pose pose(Face f, int side) const;

  Face base_ = Face::Neutral, temp_ = Face::Neutral, to_ = Face::Neutral, from_ = Face::Neutral;
  uint32_t tempUntil_ = 0;
  bool hover_ = false;
  bool animating_ = false;
  uint32_t animStart_ = 0;
  style::Pose fromPose_[2];
  bool blinking_ = false, glancing_ = false, dirty_ = true;
  uint32_t blinkStart_ = 0, nextBlink_ = 1500, nextGlance_ = 0, glanceStart_ = 0;
  float gx0_ = 0, gy0_ = 0, gx1_ = 0, gy1_ = 0;
  float lastOpen_ = 1;
  uint32_t lastTick_ = 0;
};

}
