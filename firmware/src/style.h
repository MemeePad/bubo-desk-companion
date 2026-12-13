#pragma once
#include <math.h>

#include "lgfx_bubo.h"

namespace style {

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}
struct RGB {
  uint8_t r, g, b;
};
constexpr RGB WARM_WHITE_RGB{255, 244, 228}, IRIS_RGB{70, 145, 235}, PUPIL_RGB{10, 14, 28};
constexpr RGB LOVE_RGB{255, 95, 120}, LOVE_LIGHT_RGB{255, 150, 180}, LOVE_DEEP_RGB{240, 70, 110};
constexpr RGB BLUSH_RGB{120, 40, 55}, CALM_RGB{90, 230, 140};

constexpr uint16_t WARM_WHITE = rgb565(255, 244, 228);
constexpr uint16_t IRIS = rgb565(70, 145, 235);
constexpr uint16_t PUPIL = rgb565(10, 14, 28);
constexpr uint16_t SHINE = rgb565(255, 255, 255);
constexpr uint16_t OUTLINE = rgb565(0, 0, 0);
constexpr uint16_t LOVE = rgb565(255, 95, 120);
constexpr uint16_t LOVE_LIGHT = rgb565(255, 150, 180);
constexpr uint16_t LOVE_DEEP = rgb565(240, 70, 110);
constexpr uint16_t HEART_EDGE = rgb565(40, 8, 20);
constexpr uint16_t BLUSH = rgb565(120, 40, 55);

constexpr uint32_t QUICK = 140;
constexpr uint32_t NORMAL = 260;
constexpr uint32_t SLOW = 700;
constexpr uint32_t FRAME_MS = 16;

inline float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float ease(float t) { return 0.5f - 0.5f * cosf(clamp01(t) * (float)M_PI); }
inline float pop(float t) {
  t = clamp01(t) - 1;
  constexpr float c1 = 1.70158f, c3 = c1 + 1;
  return 1 + c3 * t * t * t + c1 * t * t;
}
inline float swell(float t, float attack = 0.25f) {
  t = clamp01(t);
  return t < attack ? pop(t / attack) : 1 - ease((t - attack) / (1 - attack));
}

constexpr float OUTLINE_K = 1.25f;
constexpr float IRIS_K = 0.62f;
constexpr float SHINE_K = 0.24f;
constexpr float HAPPY_THICK = 0.355f;
constexpr float SLEEP_THICK = 0.23f;
constexpr float HEART_K = 0.90f;

enum class Shape : uint8_t { Round, Happy, Sleep, Heart };

struct Pose {
  float scale = 1;
  float pupil = 0.5f;
  float lookX = 0, lookY = 0;
  float dy = 0;
  float lid = 0;
};

inline Pose lerp(const Pose &a, const Pose &b, float t) {
  return {lerp(a.scale, b.scale, t), lerp(a.pupil, b.pupil, t), lerp(a.lookX, b.lookX, t),
          lerp(a.lookY, b.lookY, t), lerp(a.dy, b.dy, t),       lerp(a.lid, b.lid, t)};
}

inline int ri(float v) { return (int)lroundf(v); }

struct Clip {
  int x, y, w, h;
  Clip cut(int x2, int y2, int w2, int h2) const {
    const int l = max(x, x2), t = max(y, y2), r = min(x + w, x2 + w2), b = min(y + h, y2 + h2);
    return {l, t, max(0, r - l), max(0, b - t)};
  }
  void apply(LGFX_Sprite &s) const { s.setClipRect(x, y, w, h); }
};

inline void heart(LGFX_Sprite &s, float cx, float cy, float r, uint16_t col) {
  if (r < 1.5f) return;
  const float lobeR = r * 0.55f, lobeDx = r * 0.45f, lobeY = cy - r * 0.25f, tipY = cy + r;
  const float sx = lobeDx + lobeR * 0.70f, sy = lobeY + lobeR * 0.70f;
  s.fillSmoothCircle(ri(cx - lobeDx), ri(lobeY), ri(lobeR), col);
  s.fillSmoothCircle(ri(cx + lobeDx), ri(lobeY), ri(lobeR), col);
  s.fillTriangle(ri(cx - sx), ri(sy), ri(cx + sx), ri(sy), ri(cx), ri(tipY), col);
  s.fillTriangle(ri(cx - lobeDx), ri(lobeY), ri(cx + lobeDx), ri(lobeY), ri(cx), ri(tipY), col);
  if (r >= 6) {
    s.drawWideLine(ri(cx - sx), ri(sy), ri(cx), ri(tipY), 1.0f, col);
    s.drawWideLine(ri(cx + sx), ri(sy), ri(cx), ri(tipY), 1.0f, col);
  }
}

inline void heartOutlined(LGFX_Sprite &s, float cx, float cy, float r, uint16_t col) {
  heart(s, cx, cy, r + 1.6f, HEART_EDGE);
  heart(s, cx, cy, r, col);
}

inline void cheeks(LGFX_Sprite &s, float cxL, float cxR, float y, float R) {
  s.fillSmoothCircle(ri(cxL - 0.45f * R), ri(y), ri(0.355f * R), BLUSH);
  s.fillSmoothCircle(ri(cxR + 0.45f * R), ri(y), ri(0.355f * R), BLUSH);
}

inline void eye(LGFX_Sprite &s, float cx, float cy, float R, Shape shape, const Pose &p, float open,
                bool outline = true) {
  const float r = R * p.scale;
  cy += p.dy * R;
  if (outline) s.fillSmoothCircle(ri(cx), ri(cy), ri(r * OUTLINE_K), OUTLINE);
  open = clamp01(open);
  if (open <= 0.02f) return;

  const float shapeCy = shape == Shape::Happy ? cy + 0.26f * R : shape == Shape::Sleep ? cy - 0.20f * R : cy;
  const int bandH = max(3, ri((2 * r + 4) * open));
  const Clip band{ri(cx - r * 1.3f), ri(shapeCy - bandH / 2.0f), ri(r * 2.6f) + 1, bandH};

  switch (shape) {
    case Shape::Round: {
      band.apply(s);
      const float ir = r * IRIS_K, ix = cx + p.lookX * R, iy = cy + p.lookY * R;
      s.fillSmoothCircle(ri(cx), ri(cy), ri(r), WARM_WHITE);
      s.fillSmoothCircle(ri(ix), ri(iy), ri(ir), IRIS);
      s.fillSmoothCircle(ri(ix), ri(iy), max(2, ri(ir * p.pupil)), PUPIL);
      s.fillSmoothCircle(ri(ix - ir * 0.40f), ri(iy - ir * 0.42f), max(1, ri(ir * SHINE_K)), SHINE);
      s.clearClipRect();
      if (p.lid > 0.01f) {
        const bool left = cx < s.width() / 2;
        const float xo = left ? cx - r - 3 : cx + r + 3, xi = left ? cx + r + 3 : cx - r - 3;
        const float top = cy - r - 3;
        const float yo = lerp(top, cy - r * 0.50f, p.lid), yi = lerp(top, cy - r * 0.22f, p.lid);
        s.fillRect(ri(min(xo, xi)), ri(top), ri(2 * r + 7), max(0, ri(yo - top)), OUTLINE);
        s.fillTriangle(ri(xo), ri(yo), ri(xi), ri(yo), ri(xi), ri(yi), OUTLINE);
        s.drawWideLine(ri(xo), ri(yo), ri(xi), ri(yi), 1.0f, OUTLINE);
      }
      break;
    }
    case Shape::Happy:
    case Shape::Sleep: {
      const bool up = shape == Shape::Happy;
      const float ar = up ? r : r * 0.9f, th = (up ? HAPPY_THICK : SLEEP_THICK) * R * p.scale;
      const Clip half = up ? Clip{ri(cx - ar - 2), ri(shapeCy - ar - 2), ri(2 * ar) + 5, ri(ar) + 2}
                           : Clip{ri(cx - ar - 2), ri(shapeCy), ri(2 * ar) + 5, ri(ar) + 3};
      band.cut(half.x, half.y, half.w, half.h).apply(s);
      s.fillSmoothCircle(ri(cx), ri(shapeCy), ri(ar), WARM_WHITE);
      s.fillSmoothCircle(ri(cx), ri(shapeCy), ri(ar - th), OUTLINE);
      s.clearClipRect();
      band.apply(s);
      const float capX = ar - th / 2;
      s.fillSmoothCircle(ri(cx - capX), ri(shapeCy), max(1, ri(th / 2)), WARM_WHITE);
      s.fillSmoothCircle(ri(cx + capX), ri(shapeCy), max(1, ri(th / 2)), WARM_WHITE);
      s.clearClipRect();
      break;
    }
    case Shape::Heart:
      band.apply(s);
      heart(s, cx, cy + 0.04f * R, r * HEART_K, LOVE);
      s.clearClipRect();
      break;
  }
}

}
