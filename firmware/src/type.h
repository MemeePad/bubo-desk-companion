#pragma once
#include <Arduino.h>

#include "glyphs.h"
#include "lgfx_bubo.h"
#include "style.h"

namespace type {

enum class Align : uint8_t { Left, Center, Right };

void init(LGFX_Sprite &probe);

const Glyph *find(const GlyphSet &f, uint32_t cp);

float width(const GlyphSet &f, const char *s, float tracking = 0);

float draw(LGFX_Sprite &spr, const GlyphSet &f, const char *s, float x, float y, style::RGB c,
           Align align = Align::Left, float opacity = 1, float tracking = 0);

void drawRotated(LGFX_Sprite &spr, const Glyph *g, const GlyphSet &f, float penX, float baseline,
                 float angDeg, const float rgb[3], float opacity);

String fit(const GlyphSet &f, const String &s, float maxW);

}
