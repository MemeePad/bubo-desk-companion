#pragma once
#include <Arduino.h>

#include "lgfx_bubo.h"
#include "style.h"

namespace ui {

constexpr int W = 240, H = 320;

enum class Gesture : uint8_t { Tap1, Tap2, Tap3, Caress, Hold, Hover, Leave };

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  bool empty() const { return w <= 0 || h <= 0; }
  void add(const Rect &o) {
    if (o.empty()) return;
    if (empty()) { *this = o; return; }
    const int r = max(x + w, o.x + o.w), b = max(y + h, o.y + o.h);
    x = min(x, o.x); y = min(y, o.y); w = r - x; h = b - y;
  }
};

class Page {
 public:
  virtual ~Page() = default;
  virtual const char *name() const = 0;
  virtual void renderFull(LGFX_Sprite &f, uint32_t now) = 0;
  virtual void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) = 0;
  virtual void enter() {}
  virtual void leave() {}
  virtual void love(uint32_t now) {}
};

class Hearts {
 public:
  void start(float x, float y, uint32_t now);
  bool active(uint32_t now) const { return on_ && (int32_t)(now - start_) < (int32_t)DURATION; }
  bool justEnded(uint32_t now);
  Rect region() const { return region_; }
  void draw(LGFX_Sprite &f, uint32_t now) const;
  static constexpr uint32_t DURATION = 1900;

 private:
  struct Floater { float x0, sway, phase, delay, dur, size; uint16_t col; };
  Floater fl_[7];
  float y0_ = 0;
  bool on_ = false;
  uint32_t start_ = 0;
  Rect region_;
};

Rect drawSmallTime(LGFX_Sprite &f, int daySec, int baselineY = 42);
constexpr int SMALL_TIME_H = 56;

}
