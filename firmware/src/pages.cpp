#include "pages.h"

#include <esp_timer.h>
#include <time.h>

#include "daytime.h"
#include "type.h"
#include "weather.h"

namespace pages {

eyes::Animator bigEyes;

namespace {

using ui::H;
using ui::Rect;
using ui::W;

constexpr uint32_t RECOMPOSE_MS = 15000;
constexpr float OVERLAP = 0.22f, OPACITY = 0.88f;

constexpr float TILT_DEG = 8.0f;
constexpr float ROW_PERIOD_S[2] = {9500, 11300}, ROW_PHASE[2] = {0.10f, 0.55f};
constexpr float AMP_PERIOD_S[4] = {5300, 7100, 6100, 8300}, AMP_PHASE[4] = {0.20f, 0.70f, 0.45f, 0.90f};

}

double tiltClock() {
  return daytime::valid() ? (double)time(nullptr) : esp_timer_get_time() / 1e6;
}
float tilt(int row, int k, double t) {
  const int i = row * 2 + k;
  const float swing = sinf((float)(fmod(t / ROW_PERIOD_S[row] + ROW_PHASE[row], 1.0) * 2 * M_PI));
  const float amp = 0.65f + 0.35f * (0.5f + 0.5f * sinf((float)(fmod(t / AMP_PERIOD_S[i] + AMP_PHASE[i], 1.0) * 2 * M_PI)));
  return TILT_DEG * swing * amp * (k == 0 ? 1 : -1);
}

namespace {

float digitRow(LGFX_Sprite &f, const char *s, float cx, float baseline, const float cols[][3], int row, double t,
               float extraRight = 0, const GlyphSet &F = FONT_CLOCK) {
  const int n = strlen(s);
  const float ov = OVERLAP * F.px;
  float total = -ov * (n - 1) + extraRight;
  for (int i = 0; i < n; i++) total += type::find(F, s[i])->advance;
  float x = cx - total / 2;
  for (int i = 0; i < n; i++) {
    const Glyph *g = type::find(F, s[i]);
    type::drawRotated(f, g, F, x, baseline, tilt(row, i & 1, t), cols[i], OPACITY);
    x += g->advance - ov;
  }
  return total;
}

void copyRect(LGFX_Sprite *from, LGFX_Sprite &to, const Rect &r) {
  to.setClipRect(r.x, r.y, r.w, r.h);
  from->pushSprite(&to, 0, 0);
  to.clearClipRect();
}

LGFX_Sprite *newLayer(LGFX_Device &lcd) {
  auto *s = new LGFX_Sprite(&lcd);
  s->setPsram(true);
  s->setColorDepth(16);
  s->createSprite(W, H);
  s->fillScreen(TFT_BLACK);
  return s;
}

class BuboPage : public ui::Page {
 public:
  const char *name() const override { return "bubo"; }
  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    f.fillScreen(TFT_BLACK);
    bigEyes.tick(now);
    bigEyes.draw(f, CX, CY, R, DX, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    const bool e = bigEyes.tick(now), h = hearts.active(now), end = hearts.justEnded(now);
    if (!e && !h && !end) return;
    Rect r = AREA;
    if (h || end) r.add(hearts.region());
    f.fillRect(r.x, r.y, r.w, r.h, TFT_BLACK);
    bigEyes.draw(f, CX, CY, R, DX, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    bigEyes.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(CX, CY - 40, now);
  }

 private:
  static constexpr float CX = W / 2, CY = H / 2, R = 31, DX = 42;
  const Rect AREA{0, 60, W, 210};
  ui::Hearts hearts;
};

class ClockPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) { bg = newLayer(lcd); }
  const char *name() const override { return "clock"; }
  eyes::Animator mini;

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    mini.tick(now);
    mini.draw(f, EX, EY, ER, EDX, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      renderFull(f, now);
      hearts.draw(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool e = mini.tick(now), h = hearts.active(now), end = hearts.justEnded(now);
    if (!e && !h && !end) return;
    Rect r = EYES;
    if (h || end) r.add(hearts.region());
    copyRect(bg, f, r);
    mini.draw(f, EX, EY, ER, EDX, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    mini.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(EX, EY - 22, now);
  }

 private:
  bool needCompose(uint32_t now) const {
    char d[5];
    daytime::hhmm(d);
    return !composedOnce || strncmp(d, shown, 4) != 0 || now - lastCompose >= RECOMPOSE_MS;
  }
  void compose(uint32_t now) {
    daytime::hhmm(shown);
    composedOnce = true;
    lastCompose = now;
    const int ds = daytime::daySec();
    float cols[4][3];
    daytime::digitColors(ds, cols);
    const double t = tiltClock();
    bg->fillScreen(TFT_BLACK);
    const GlyphSet &F = FONT_CLOCK;
    const Glyph *z = type::find(F, '0');
    const float inkTop = z->offY, inkBot = z->offY + z->h;
    const float rowH = F.px * 0.74f;
    const float base0 = (H - (rowH + inkBot - inkTop)) / 2 - inkTop;
    for (int row = 0; row < 2; row++) {
      const char pair[3] = {shown[row * 2], shown[row * 2 + 1], 0};
      digitRow(*bg, pair, W / 2, base0 + row * rowH, &cols[row * 2], row, t);
    }
  }

  static constexpr float EX = W / 2, EY = 160, ER = 12, EDX = 15;
  const Rect EYES{74, 124, 92, 66};
  LGFX_Sprite *bg = nullptr;
  char shown[5] = "";
  bool composedOnce = false;
  uint32_t lastCompose = 0;
  ui::Hearts hearts;
};

class WeatherPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) { bg = newLayer(lcd); }
  const char *name() const override { return "weather"; }

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    drawIcon(f, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      renderFull(f, now);
      hearts.draw(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool anim = data.ok && now - lastIcon >= 40;
    const bool h = hearts.active(now), end = hearts.justEnded(now);
    if (!anim && !h && !end) return;
    Rect r;
    if (anim) r.add(ICON);
    if (h || end) r.add(hearts.region());
    copyRect(bg, f, r);
    drawIcon(f, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    iconEyes.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(eyeX, eyeY - 6, now);
  }
  eyes::Animator iconEyes;

 private:
  bool needCompose(uint32_t now) {
    weather::Data d;
    weather::get(d);
    char hm[5];
    daytime::hhmm(hm);
    return !composedOnce || d.version != data.version || strncmp(hm, shownTime, 4) != 0 ||
           now - lastCompose >= RECOMPOSE_MS;
  }
  void drawIcon(LGFX_Sprite &f, uint32_t now) {
    lastIcon = now;
    if (!data.ok) return;
    weather::drawIcon(f, W / 2, ICON_CY, ICON_SIZE, data.code, data.day, now);
    float ex, ey, er, edx;
    weather::eyeSpot(data.code, data.day, W / 2, ICON_CY, ICON_SIZE, ex, ey, er, edx);
    eyeX = ex;
    eyeY = ey;
    const eyes::Face rest = !data.day && data.code <= 1 ? eyes::Face::Sleep : eyes::Face::Neutral;
    if (iconEyes.base() != rest) iconEyes.set(rest);
    iconEyes.tick(now);
    iconEyes.draw(f, ex, ey, er, edx, now);
  }
  void compose(uint32_t now) {
    weather::get(data);
    daytime::hhmm(shownTime);
    composedOnce = true;
    lastCompose = now;
    const int ds = daytime::daySec();
    bg->fillScreen(TFT_BLACK);
    ui::drawSmallTime(*bg, ds);
    const style::RGB soft = style::WARM_WHITE_RGB;
    if (!data.ok) {
      type::draw(*bg, FONT_TITLE, "looking outside…", W / 2, 200, soft, type::Align::Center, 0.6f);
      return;
    }
    float cols[4][3];
    daytime::digitColors(ds, cols);
    char t[6];
    snprintf(t, sizeof t, "%d", (int)lroundf(data.temp));
    const GlyphSet &F = FONT_LARGE;
    const float ov = OVERLAP * F.px;
    float digitsW = -ov * (strlen(t) - 1);
    for (const char *q = t; *q; q++) digitsW += type::find(F, *q)->advance;
    const Glyph *deg = type::find(FONT_TIME, 0xB0);
    const float gap = 1;
    const float left = (W - digitsW) / 2;
    digitRow(*bg, t, W / 2, TEMP_BASE, cols, 0, tiltClock(), 0, F);
    if (deg) {
      const Glyph *z = type::find(F, '0');
      const float degBase = TEMP_BASE + z->offY + 4 - deg->offY;
      const style::RGB dc{(uint8_t)cols[2][0], (uint8_t)cols[2][1], (uint8_t)cols[2][2]};
      type::draw(*bg, FONT_TIME, "°", left + digitsW + gap, degBase, dc, type::Align::Left, OPACITY);
    }

    type::draw(*bg, FONT_TITLE, weather::words(data.code), W / 2, 278, soft, type::Align::Center, 0.92f);
    char det[64];
    if (data.rainPct >= 20)
      snprintf(det, sizeof det, "%s  ·  %d° / %d°  ·  rain %d%%", weather::city(), (int)lroundf(data.tmin),
               (int)lroundf(data.tmax), data.rainPct);
    else
      snprintf(det, sizeof det, "%s  ·  %d° / %d°", weather::city(), (int)lroundf(data.tmin), (int)lroundf(data.tmax));
    type::draw(*bg, FONT_SMALL, det, W / 2, 302, soft, type::Align::Center, 0.55f);
  }

  static constexpr float ICON_CY = 118, ICON_SIZE = 100, TEMP_BASE = 238;
  const Rect ICON{30, 56, 180, 112};
  float eyeX = W / 2, eyeY = 112;
  LGFX_Sprite *bg = nullptr;
  weather::Data data;
  char shownTime[5] = "";
  bool composedOnce = false;
  uint32_t lastCompose = 0, lastIcon = 0;
  ui::Hearts hearts;
};

class PomoPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) { bg = newLayer(lcd); }
  const char *name() const override { return "pomodoro"; }

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    bigEyes.tick(now);
    bigEyes.draw(f, CX, CY, R, DX, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      bg->pushSprite(&f, 0, 0);
      bigEyes.draw(f, CX, CY, R, DX, now);
      hearts.draw(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool e = bigEyes.tick(now), h = hearts.active(now), end = hearts.justEnded(now);
    if (!e && !h && !end) return;
    Rect r = EYES;
    if (h || end) r.add(hearts.region());
    copyRect(bg, f, r);
    bigEyes.draw(f, CX, CY, R, DX, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    bigEyes.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(CX, CY - 30, now);
  }

 private:
  bool needCompose(uint32_t now) const {
    const PomoInfo p = pomoInfo();
    char hm[5];
    daytime::hhmm(hm);
    return p.leftS != shownLeft || p.phase != shownPhase || p.paused != shownPaused || p.done != shownDone || strncmp(hm, shownTime, 4) != 0 ||
           now - lastCompose >= RECOMPOSE_MS;
  }
  void compose(uint32_t now) {
    const PomoInfo p = pomoInfo();
    shownLeft = p.leftS;
    shownPhase = p.phase;
    shownPaused = p.paused;
    shownDone = p.done;
    daytime::hhmm(shownTime);
    lastCompose = now;
    const int ds = daytime::daySec();
    bg->fillScreen(TFT_BLACK);
    ui::drawSmallTime(*bg, ds);

    float cols[4][3];
    for (auto &k : cols) { k[0] = 255; k[1] = 244; k[2] = 228; }
    char d[6];
    snprintf(d, sizeof d, "%02lu:%02lu", (unsigned long)(p.leftS / 60), (unsigned long)(p.leftS % 60));
    const GlyphSet &F = FONT_BIG;
    const float tracking = -3;
    float x = W / 2 - type::width(F, d, tracking) / 2;
    const float op = p.paused ? 0.45f : 0.95f;
    for (int i = 0, c = 0; d[i]; i++) {
      const char s[2] = {d[i], 0};
      const float *k = d[i] == ':' ? cols[1] : cols[c++];
      x = type::draw(*bg, F, s, x, COUNT_BASE, {(uint8_t)k[0], (uint8_t)k[1], (uint8_t)k[2]}, type::Align::Left,
                     d[i] == ':' ? op * 0.7f : op, tracking);
    }
    const style::RGB label = p.phase == 2 ? style::CALM_RGB : daytime::accent(ds);
    type::draw(*bg, FONT_TITLE, p.done ? "done" : p.paused ? "paused" : p.phase == 2 ? "break" : "focus", W / 2, 300, label,
               type::Align::Center, 0.75f);
  }

  static constexpr float CX = W / 2, CY = 132, R = 31, DX = 42;
  static constexpr float COUNT_BASE = 262;
  const Rect EYES{10, 66, 220, 132};
  LGFX_Sprite *bg = nullptr;
  uint32_t shownLeft = UINT32_MAX, lastCompose = 0;
  uint8_t shownPhase = 255;
  bool shownPaused = false, shownDone = false;
  char shownTime[5] = "";
  ui::Hearts hearts;
};

const char *const WEEKDAYS[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char *const MONTHS[12] = {"January", "February", "March",     "April",   "May",      "June",
                                "July",    "August",   "September", "October", "November", "December"};
bool localDate(struct tm &lt) {
  if (!daytime::valid()) return false;
  const time_t t = time(nullptr);
  localtime_r(&t, &lt);
  return true;
}

class CalendarPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) { bg = newLayer(lcd); }
  const char *name() const override { return "calendar"; }
  eyes::Animator mini;
  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    mini.tick(now);
    mini.draw(f, EX, EY, 12, 15, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      renderFull(f, now);
      hearts.draw(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool e = mini.tick(now), h = hearts.active(now), end = hearts.justEnded(now);
    if (!e && !h && !end) return;
    Rect r = EYES;
    if (h || end) r.add(hearts.region());
    copyRect(bg, f, r);
    mini.draw(f, EX, EY, 12, 15, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    mini.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(EX, EY - 6, now);
  }
  static constexpr float EX = W / 2, EY = 76;
  const Rect EYES{74, 50, 92, 46};

 private:
  bool needCompose(uint32_t now) const {
    char hm[5];
    daytime::hhmm(hm);
    return strncmp(hm, shownTime, 4) != 0 || now - lastCompose >= RECOMPOSE_MS;
  }
  void compose(uint32_t now) {
    daytime::hhmm(shownTime);
    lastCompose = now;
    const int ds = daytime::daySec();
    bg->fillScreen(TFT_BLACK);
    ui::drawSmallTime(*bg, ds);
    const style::RGB ww = style::WARM_WHITE_RGB;
    struct tm lt;
    if (!localDate(lt)) {
      type::draw(*bg, FONT_TITLE, "what day is it?", W / 2, 190, ww, type::Align::Center, 0.6f);
      return;
    }
    float cols[4][3];
    daytime::digitColors(ds, cols);
    type::draw(*bg, FONT_TITLE, WEEKDAYS[lt.tm_wday], W / 2, 116, ww, type::Align::Center, 0.9f);
    char d[4];
    snprintf(d, sizeof d, "%d", lt.tm_mday);
    digitRow(*bg, d, W / 2, 260, cols, 1, tiltClock());
    char my[24];
    snprintf(my, sizeof my, "%s %d", MONTHS[lt.tm_mon], lt.tm_year + 1900);
    type::draw(*bg, FONT_TITLE, my, W / 2, 302, ww, type::Align::Center, 0.7f);
  }
  LGFX_Sprite *bg = nullptr;
  char shownTime[5] = "";
  uint32_t lastCompose = 0;
  ui::Hearts hearts;
};

class SimplePage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) { bg = newLayer(lcd); }
  const char *name() const override { return "simple"; }
  eyes::Animator eyesA;

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    drawLive(f, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      renderFull(f, now);
      hearts.draw(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool e = eyesA.tick(now), anim = data.ok && now - lastIcon >= 40;
    const bool h = hearts.active(now), end = hearts.justEnded(now);
    if (!e && !anim && !h && !end) return;
    Rect r = EYES;
    if (anim) r.add(ICON);
    if (h || end) r.add(hearts.region());
    copyRect(bg, f, r);
    drawLive(f, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    eyesA.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(EX, EY - 8, now);
  }

 private:
  void drawLive(LGFX_Sprite &f, uint32_t now) {
    lastIcon = now;
    if (data.ok) weather::drawIcon(f, ICON_CX, ICON_CY, 74, data.code, data.day, now);
    eyesA.tick(now);
    eyesA.draw(f, EX, EY, ER, EDX, now);
  }
  bool needCompose(uint32_t now) {
    weather::Data d;
    weather::get(d);
    char hm[5];
    daytime::hhmm(hm);
    return !composedOnce || d.version != data.version || strncmp(hm, shownTime, 4) != 0 ||
           now - lastCompose >= RECOMPOSE_MS;
  }
  void compose(uint32_t now) {
    weather::get(data);
    daytime::hhmm(shownTime);
    composedOnce = true;
    lastCompose = now;
    const int ds = daytime::daySec();
    float cols[4][3];
    daytime::digitColors(ds, cols);
    const style::RGB ww = style::WARM_WHITE_RGB;
    bg->fillScreen(TFT_BLACK);

    if (data.ok) {
      char t[6];
      snprintf(t, sizeof t, "%d", (int)lroundf(data.temp));
      const GlyphSet &F = FONT_MID;
      const float ov = OVERLAP * F.px;
      float digitsW = -ov * (strlen(t) - 1);
      for (const char *q = t; *q; q++) digitsW += type::find(F, *q)->advance;
      const Glyph *deg = type::find(FONT_TIME, 0xB0);
      const float degW = deg ? deg->offX + deg->w : 0;
      const float left = TEMP_CX - (digitsW + 1 + degW) / 2;
      digitRow(*bg, t, left + digitsW / 2, TEMP_BASE, cols, 0, tiltClock(), 0, F);
      if (deg) {
        const Glyph *z = type::find(F, '0');
        const style::RGB dc{(uint8_t)cols[2][0], (uint8_t)cols[2][1], (uint8_t)cols[2][2]};
        type::draw(*bg, FONT_TIME, "°", left + digitsW + 1, TEMP_BASE + z->offY + 4 - deg->offY, dc,
                   type::Align::Left, OPACITY);
      }
      const String w = type::fit(FONT_SMALL, weather::words(data.code), 112);
      type::draw(*bg, FONT_SMALL, w.c_str(), TEMP_CX, TEMP_BASE + 26, ww, type::Align::Center, 0.8f);
    }

    char d[5];
    daytime::hhmm(d);
    const GlyphSet &F = FONT_MID;
    const double tt = tiltClock();
    const char hh[3] = {d[0], d[1], 0}, mm[3] = {d[2], d[3], 0};
    const float ov = OVERLAP * F.px;
    const float pairW = type::find(F, d[0])->advance + type::find(F, d[1])->advance - ov;
    const float pairW2 = type::find(F, d[2])->advance + type::find(F, d[3])->advance - ov;
    const Glyph *colon = type::find(F, ':');
    const float gap = colon ? colon->advance + 2 : 0;
    const float left = (W - (pairW + gap + pairW2)) / 2;
    digitRow(*bg, hh, left + pairW / 2, TIME_BASE, cols, 0, tt, 0, F);
    if (colon) {
      const style::RGB cc{(uint8_t)((cols[1][0] + cols[2][0]) / 2), (uint8_t)((cols[1][1] + cols[2][1]) / 2),
                          (uint8_t)((cols[1][2] + cols[2][2]) / 2)};
      type::draw(*bg, F, ":", left + pairW + 1, TIME_BASE - 3, cc, type::Align::Left, 0.7f);
    }
    digitRow(*bg, mm, left + pairW + gap + pairW2 / 2, TIME_BASE, &cols[2], 1, tt, 0, F);
    struct tm lt;
    if (localDate(lt)) {
      char date[40];
      snprintf(date, sizeof date, "%s %d %s", WEEKDAYS[lt.tm_wday], lt.tm_mday, MONTHS[lt.tm_mon]);
      type::draw(*bg, FONT_SMALL, date, W / 2, 308, ww, type::Align::Center, 0.6f);
    }
  }

  static constexpr float ICON_CX = 60, ICON_CY = 74, TEMP_CX = 180, TEMP_BASE = 88;
  static constexpr float EX = W / 2, EY = 160, ER = 16, EDX = 21;
  static constexpr float TIME_BASE = 266;
  const Rect ICON{0, 14, 120, 118};
  const Rect EYES{60, 128, 120, 64};
  LGFX_Sprite *bg = nullptr;
  weather::Data data;
  char shownTime[5] = "";
  bool composedOnce = false;
  uint32_t lastCompose = 0, lastIcon = 0;
  ui::Hearts hearts;
};

BuboPage buboP;
ClockPage clockP;
WeatherPage weatherP;
PomoPage pomoP;
CalendarPage calendarP;
SimplePage simpleP;

}

void begin(LGFX_Device &lcd) {
  clockP.begin(lcd);
  weatherP.begin(lcd);
  pomoP.begin(lcd);
  calendarP.begin(lcd);
  simpleP.begin(lcd);
}

void hover(bool on) {
  bigEyes.hover(on);
  clockP.mini.hover(on);
  weatherP.iconEyes.hover(on);
  simpleP.eyesA.hover(on);
  calendarP.mini.hover(on);
}

ui::Page &bubo() { return buboP; }
ui::Page &clock() { return clockP; }
ui::Page &weather() { return weatherP; }
ui::Page &pomodoro() { return pomoP; }
ui::Page &calendar() { return calendarP; }
ui::Page &simple() { return simpleP; }

}
