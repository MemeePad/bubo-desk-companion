#include "type.h"

#include <math.h>

namespace type {
namespace {

bool swapped = true;

inline uint32_t nextCp(const char *&p) {
  const uint8_t c = *p++;
  if (c < 0x80) return c;
  int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
  uint32_t cp = c & (0x3F >> n);
  while (n-- && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 0x3F);
  return cp;
}

inline void blend(uint16_t *px, float k, const float rgb[3]) {
  uint16_t d = *px;
  if (swapped) d = (d >> 8) | (d << 8);
  const float dr = ((d >> 11) & 0x1F) * (255.0f / 31), dg = ((d >> 5) & 0x3F) * (255.0f / 63),
              db = (d & 0x1F) * (255.0f / 31);
  const uint16_t o = lgfx::color565(dr + (rgb[0] - dr) * k, dg + (rgb[1] - dg) * k, db + (rgb[2] - db) * k);
  *px = swapped ? (uint16_t)((o >> 8) | (o << 8)) : o;
}

inline uint8_t alphaAt(const GlyphSet &f, const Glyph *g, int x, int y) {
  return (x < 0 || y < 0 || x >= g->w || y >= g->h) ? 0 : f.alpha[g->off + y * g->w + x];
}

void drawStraight(LGFX_Sprite &spr, const GlyphSet &f, const Glyph *g, int penX, int baseline, const float rgb[3],
                  float opacity) {
  const int W = spr.width(), H = spr.height();
  uint16_t *buf = (uint16_t *)spr.getBuffer();
  if (!buf) return;
  for (int y = 0; y < g->h; y++) {
    const int sy = baseline + g->offY + y;
    if (sy < 0 || sy >= H) continue;
    const uint8_t *row = f.alpha + g->off + y * g->w;
    for (int x = 0; x < g->w; x++) {
      const uint8_t a = row[x];
      if (!a) continue;
      const int sx = penX + g->offX + x;
      if (sx < 0 || sx >= W) continue;
      blend(buf + sy * W + sx, a * (opacity / 255.0f), rgb);
    }
  }
}

}

void init(LGFX_Sprite &probe) {
  const uint16_t keep = probe.readPixel(0, 0);
  probe.drawPixel(0, 0, 0xF800);
  swapped = ((uint16_t *)probe.getBuffer())[0] != 0xF800;
  probe.drawPixel(0, 0, keep);
}

const Glyph *find(const GlyphSet &f, uint32_t cp) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (f.glyphs[mid].cp == cp) return &f.glyphs[mid];
    if (f.glyphs[mid].cp < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return cp == '?' ? nullptr : find(f, '?');
}

float width(const GlyphSet &f, const char *s, float tracking) {
  float w = 0;
  int n = 0;
  while (*s) {
    const Glyph *g = find(f, nextCp(s));
    if (g) { w += g->advance; n++; }
  }
  return w + tracking * max(0, n - 1);
}

float draw(LGFX_Sprite &spr, const GlyphSet &f, const char *s, float x, float y, style::RGB c, Align align,
           float opacity, float tracking) {
  if (align != Align::Left) {
    const float w = width(f, s, tracking);
    x -= align == Align::Center ? w / 2 : w;
  }
  const float rgb[3] = {(float)c.r, (float)c.g, (float)c.b};
  const int base = (int)lroundf(y);
  while (*s) {
    const Glyph *g = find(f, nextCp(s));
    if (!g) continue;
    if (g->w) drawStraight(spr, f, g, (int)lroundf(x), base, rgb, opacity);
    x += g->advance + tracking;
  }
  return x;
}

void drawRotated(LGFX_Sprite &spr, const Glyph *g, const GlyphSet &f, float penX, float baseline, float angDeg,
                 const float rgb[3], float opacity) {
  if (!g || !g->w) return;
  const int W = spr.width(), H = spr.height();
  uint16_t *buf = (uint16_t *)spr.getBuffer();
  if (!buf) return;
  const float hw = g->w * 0.5f, hh = g->h * 0.5f;
  const float cx = penX + g->offX + hw, cy = baseline + g->offY + hh;
  const float a = angDeg * (float)DEG_TO_RAD, c = cosf(a), s = sinf(a);
  const float ex = (fabsf(c) * g->w + fabsf(s) * g->h) * 0.5f + 2,
              ey = (fabsf(s) * g->w + fabsf(c) * g->h) * 0.5f + 2;
  const int x0 = max(0, (int)floorf(cx - ex)), x1 = min(W - 1, (int)ceilf(cx + ex));
  const int y0 = max(0, (int)floorf(cy - ey)), y1 = min(H - 1, (int)ceilf(cy + ey));
  for (int y = y0; y <= y1; y++) {
    const float dy = y + 0.5f - cy;
    for (int x = x0; x <= x1; x++) {
      const float dx = x + 0.5f - cx;
      const float u = c * dx + s * dy + hw - 0.5f, v = -s * dx + c * dy + hh - 0.5f;
      if (u <= -1 || v <= -1 || u >= g->w || v >= g->h) continue;
      const int iu = (int)floorf(u), iv = (int)floorf(v);
      const float fu = u - iu, fv = v - iv;
      const float a8 = (alphaAt(f, g, iu, iv) * (1 - fu) + alphaAt(f, g, iu + 1, iv) * fu) * (1 - fv) +
                       (alphaAt(f, g, iu, iv + 1) * (1 - fu) + alphaAt(f, g, iu + 1, iv + 1) * fu) * fv;
      if (a8 < 0.5f) continue;
      blend(buf + y * W + x, a8 * (opacity / 255.0f), rgb);
    }
  }
}

String fit(const GlyphSet &f, const String &s, float maxW) {
  if (width(f, s.c_str()) <= maxW) return s;
  String t = s;
  while (t.length() > 1) {
    int i = t.length() - 1;
    while (i > 0 && ((uint8_t)t[i] & 0xC0) == 0x80) i--;
    t.remove(i);
    t.trim();
    if (width(f, (t + "…").c_str()) <= maxW) return t + "…";
  }
  return "…";
}

}
