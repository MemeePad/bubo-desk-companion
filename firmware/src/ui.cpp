#include "ui.h"

#include "pages.h"

#include "daytime.h"
#include "type.h"

namespace ui {

void Hearts::start(float x, float y, uint32_t now) {
  const uint16_t cols[3] = {style::LOVE, style::LOVE_LIGHT, style::LOVE_DEEP};
  for (int i = 0; i < 7; i++) {
    fl_[i].x0 = x + random(-30, 31);
    fl_[i].sway = random(4, 11) * (random(2) ? 1 : -1);
    fl_[i].phase = random(0, 628) / 100.0f;
    fl_[i].delay = i * 100 + random(0, 80);
    fl_[i].dur = random(950, 1300);
    fl_[i].size = random(5, 10);
    fl_[i].col = cols[i % 3];
  }
  y0_ = y;
  on_ = true;
  start_ = now;
  const int x0 = max(0, (int)x - 60), y1 = min(H, (int)y + 14), yTop = max(0, (int)y - 130);
  region_ = {x0, yTop, min(W, (int)x + 60) - x0, y1 - yTop};
}

bool Hearts::justEnded(uint32_t now) {
  if (on_ && (int32_t)(now - start_) >= (int32_t)DURATION) { on_ = false; return true; }
  return false;
}

void Hearts::draw(LGFX_Sprite &f, uint32_t now) const {
  if (!on_) return;
  const float el = (float)(int32_t)(now - start_);
  for (const auto &h : fl_) {
    const float p = (el - h.delay) / h.dur;
    if (p <= 0 || p >= 1) continue;
    const float y = y0_ - p * 110;
    const float x = h.x0 + h.sway * sinf(h.phase + p * 5.0f);
    const float r = h.size * (p < 0.2f ? style::ease(p / 0.2f) : p > 0.7f ? 1 - style::ease((p - 0.7f) / 0.3f) : 1.0f);
    style::heartOutlined(f, x, y, r, h.col);
  }
}

Rect drawSmallTime(LGFX_Sprite &f, int daySec, int baselineY) {
  f.fillRect(0, 0, W, SMALL_TIME_H, TFT_BLACK);
  char d[5];
  if (daySec < 0) strcpy(d, "----");
  else snprintf(d, 5, "%02d%02d", daySec / 3600, (daySec / 60) % 60);
  float cols[4][3];
  daytime::digitColors(daySec, cols);

  const GlyphSet &F = FONT_TIME;
  constexpr float LEAN = 0.6f, OVERLAP = 0.18f;
  const float ov = OVERLAP * F.px;
  const Glyph *colon = type::find(F, ':');
  const float colonW = colon ? colon->advance + 3 : 0;
  float pairW[2];
  for (int r = 0; r < 2; r++) pairW[r] = type::find(F, d[r * 2])->advance + type::find(F, d[r * 2 + 1])->advance - ov;
  const double t = pages::tiltClock();
  float x = (W - (pairW[0] + colonW + pairW[1])) / 2;
  for (int r = 0; r < 2; r++) {
    for (int k = 0; k < 2; k++) {
      const Glyph *g = type::find(F, d[r * 2 + k]);
      type::drawRotated(f, g, F, x, baselineY, LEAN * pages::tilt(r, k, t), cols[r * 2 + k], 0.92f);
      x += g->advance - (k == 0 ? ov : 0);
    }
    if (r == 0 && colon) {
      const style::RGB c{(uint8_t)((cols[1][0] + cols[2][0]) / 2), (uint8_t)((cols[1][1] + cols[2][1]) / 2),
                         (uint8_t)((cols[1][2] + cols[2][2]) / 2)};
      type::draw(f, F, ":", x + 1.5f, baselineY - 2, c, type::Align::Left, 0.7f);
      x += colonW;
    }
  }
  return {0, 0, W, SMALL_TIME_H};
}

}
