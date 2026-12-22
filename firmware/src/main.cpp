#include <Arduino.h>
#include "lgfx_bubo.h"
#include <ESP_I2S.h>
#include <esp_random.h>
#include <Wire.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>

#include "audio.h"
#include "daytime.h"
#include "es8311.h"
#include "pages.h"
#include "pins.h"
#include "spotify.h"
#include "chat.h"
#include "ota.h"
#include "version.h"
#include "web.h"
#include "style.h"
#include "type.h"
#include "ui.h"
#include "weather.h"

using audio::Sound;
using eyes::Face;
using ui::Gesture;

constexpr uint32_t SAMPLE_RATE = 16000;
constexpr float RING_CAP = 72.0f / 255;
constexpr uint32_t BL_PWM_FREQ = 20000;
constexpr uint8_t BL_BITS = 10;
constexpr uint32_t TAP_MAX_MS = 400, HOLD_MS = 2000, MULTI_TAP_GAP_MS = 450;
constexpr uint32_t STUCK_TOUCH_MS = 8000;
constexpr uint32_t NIGHT_RESLEEP_MS = 15 * 60 * 1000UL;
constexpr uint32_t SPOTIFY_IDLE_CLOSE_MS = 60 * 1000UL;
constexpr uint32_t CURIOUS_SOUND_GAP_MS = 6000;
constexpr float NEAR_ENTER_PCT = 1.2f, NEAR_EXIT_PCT = 0.6f;
constexpr uint32_t NEAR_STUCK_MS = 10000;
constexpr int W = ui::W, H = ui::H;

static LGFX_Bubo lcd;
static LGFX_Sprite frame(&lcd), snap(&lcd);
static I2SClass i2s;
static Adafruit_NeoPixel ring(pins::RING_LEDS, pins::LED_RING, NEO_GRB + NEO_KHZ800);
static Adafruit_NeoPixel onboard(1, pins::LED_ONBOARD, NEO_GRB + NEO_KHZ800);
static Preferences prefs;
static bool codecOk = false, i2sOk = false;
static int volumePct = 70;

static int userBl = 80;
static float blShown = 0;
static float blTau = style::SLOW / 3.0f;
static String tzPosix = "CET-1CEST,M3.5.0,M10.5.0/3";
static volatile bool ntpKick = false;

static bool asleep = false;
static uint8_t nightLvl = 0;
static bool wasSleepTime = false;
static uint32_t lastInteraction = 0;

constexpr int LOOP_N = 5;
static ui::Page *loopPages[LOOP_N];
static int loopIdx = 0;
static ui::Page *shown = nullptr;
enum class Tr : uint8_t { None, SlideFwd, SlideBack, Rise, Sink, Fade };
static Tr tr = Tr::None;
static ui::Page *trTo = nullptr;
static uint32_t trStart = 0;
static bool spotifyOpen = false;
static bool fadeNext = true;
static int8_t queuedGesture = -1;
static uint32_t spotifyIdleSince = 0;

enum class Pomo : uint8_t { Off, Focus, Break };
static Pomo pomo = Pomo::Off;
static bool pomoPaused = false;
static bool pomoDone = false;
static uint32_t pomoRingAt = 0, pomoDoneAt = 0;
constexpr uint32_t ALARM_MS = 60 * 1000UL, ALARM_EVERY_MS = 2500;
static uint32_t pomoStart = 0, pomoLen = 0, pomoPausedAt = 0;
static uint32_t pomoFocusS = 25 * 60, pomoBreakS = 5 * 60;

static bool ringManual = false, breathing = true, moodAuto = true;
static style::RGB mood{255, 150, 70};
static uint32_t reactStart = 0, reactLen = 0;
static style::RGB reactCol{255, 255, 255};
static float reactAmp = 0;
static float ringOut[pins::RING_LEDS][3];
static float ringErr[pins::RING_LEDS][3];
static float timerW = 0, hoverW = 0, ringOn = 1;

static float touchBase = 0, touchEnterPct = 16.0f;
static bool touched = false, nearby = false;
static uint32_t touchStart = 0, nearStart = 0, lastCuriousSound = 0, touchStreamUntil = 0;
static bool holdFired = false;
static uint8_t tapCount = 0;
static uint32_t tapDecideAt = 0;

static String lineBuf;

static float gainNow(bool = false) { return asleep ? 0 : daytime::soundGain(daytime::daySec()); }
static void say(Sound s, bool alarm = false) { audio::play(s, gainNow(alarm)); }

static uint32_t touchEnterLvl() { return touchBase * (1.0f + touchEnterPct / 100.0f); }
static uint32_t touchExitLvl() { return touchBase * (1.0f + touchEnterPct / 200.0f); }

static void react(style::RGB c, uint32_t ms, float amp = 1) {
  reactCol = c;
  reactLen = ms;
  reactAmp = amp;
  reactStart = millis();
}

static style::RGB accentNow() { return moodAuto ? daytime::accent(daytime::daySec()) : mood; }

static uint32_t pomoElapsed(uint32_t now) {
  return (pomoPaused ? pomoPausedAt : now) - pomoStart;
}

pages::PomoInfo pages::pomoInfo() {
  pages::PomoInfo p;
  p.phase = (uint8_t)pomo;
  p.paused = pomoPaused;
  p.done = pomoDone;
  const uint32_t el = pomoElapsed(millis());
  p.leftS = pomo == Pomo::Off || el >= pomoLen ? 0 : (pomoLen - el + 999) / 1000;
  p.totalS = pomoLen / 1000;
  return p;
}

static void pomoStartPhase(Pomo ph) {
  pomo = ph;
  pomoPaused = pomoDone = false;
  pomoStart = millis();
  pomoLen = (ph == Pomo::Focus ? pomoFocusS : pomoBreakS) * 1000;
}

static void pomoBegin() {
  pomoStartPhase(Pomo::Focus);
  pages::bigEyes.set(Face::Focus);
  say(Sound::PomoStart);
  Serial.printf("pomodoro: focus %lu:%02lu\n", pomoFocusS / 60, pomoFocusS % 60);
}

static void pomoBreak() {
  pomoStartPhase(Pomo::Break);
  pages::bigEyes.set(Face::Neutral);
  pages::bigEyes.set(Face::Happy, 5000);
  react(style::CALM_RGB, 1500);
  say(Sound::PomoStart);
  Serial.printf("pomodoro: break %lu:%02lu\n", pomoBreakS / 60, pomoBreakS % 60);
}

static void pomoEnd(bool withSound) {
  if (pomo == Pomo::Off) return;
  pomo = Pomo::Off;
  pomoPaused = pomoDone = false;
  if (pages::bigEyes.base() == Face::Focus) pages::bigEyes.set(Face::Neutral);
  if (withSound) say(Sound::PomoStop);
  Serial.println("pomodoro: stopped");
}

static void pomoTogglePause() {
  if (pomoDone) return;
  const uint32_t now = millis();
  if (pomoPaused) { pomoStart += now - pomoPausedAt; pomoPaused = false; }
  else { pomoPausedAt = now; pomoPaused = true; }
  say(Sound::PomoPause);
}

static void updatePomodoro(uint32_t now) {
  if (pomo == Pomo::Off || pomoPaused || pomoElapsed(now) < pomoLen) return;
  if (!pomoDone) {
    pomoDone = true;
    pomoDoneAt = pomoRingAt = now;
    pages::bigEyes.set(Face::Neutral);
    pages::bigEyes.set(Face::Happy, ALARM_MS);
    Serial.printf("pomodoro: %s over, alarm\n", pomo == Pomo::Focus ? "focus" : "break");
  }
  if (chat::recording()) {
    pomoDoneAt = pomoRingAt = now;
    return;
  }
  if (now - pomoDoneAt > ALARM_MS) {
    pages::bigEyes.set(Face::Neutral);
    pomoEnd(false);
  } else if (!touched && (int32_t)(now - pomoRingAt) >= 0) {
    pomoRingAt = now + ALARM_EVERY_MS;
    react(style::CALM_RGB, 1500);
    say(Sound::Chime, true);
  }
}

static void sleepNow(bool sound = true) {
  if (asleep) return;
  if (sound) say(Sound::Sleep);
  asleep = true;
  fadeNext = true;
  pomoEnd(false);
  pages::bigEyes.set(Face::Sleep);
  blTau = style::SLOW;
  Serial.printf("sleep (night level %d)\n", nightLvl);
}

static void wakeNow(bool sunrise) {
  if (!asleep) return;
  asleep = false;
  fadeNext = true;
  pages::bigEyes.set(Face::Neutral);
  blTau = sunrise ? 1500 : style::SLOW / 2;
  lastInteraction = millis();
  say(Sound::Wake);
  Serial.println("wake");
}

static void cycleNight() {
  nightLvl = (nightLvl + 1) % 3;
  prefs.putUChar("night", nightLvl);
  Serial.printf("night level %d (%s)\n", nightLvl,
                nightLvl == 0 ? "ring + screen on" : nightLvl == 1 ? "ring off" : "ring + screen off");
}

static void updateNight(uint32_t now) {
  const int ds = daytime::daySec();
  const bool st = daytime::sleepTime(ds);
  if (st && !wasSleepTime) sleepNow(false);
  if (!st && wasSleepTime) wakeNow(true);
  wasSleepTime = st;
  static uint32_t keepUp = 0;
  if (!asleep && st) {
    const bool beforeMidnight = ds >= 12 * 3600;
    if (beforeMidnight || pomo != Pomo::Off || chat::recording()) keepUp = now;
    const uint32_t from = (int32_t)(keepUp - lastInteraction) > 0 ? keepUp : lastInteraction;
    if (now - from > NIGHT_RESLEEP_MS) sleepNow(false);
  }
}

static void onGesture(Gesture g);

static bool isOverlay(ui::Page *p) {
  return p == &pages::pomodoro() || p == &spotify::page() || p == &chat::notePage() || p == &chat::recordPage();
}

static ui::Page *desiredPage() {
  if (asleep) return &pages::bubo();
  if (chat::recording()) return &chat::recordPage();
  if (pomoDone) return &pages::pomodoro();
  if (chat::hasNote()) return &chat::notePage();
  if (pomo != Pomo::Off) return &pages::pomodoro();
  if (spotifyOpen) return &spotify::page();
  return loopPages[loopIdx];
}

static void pushRect(const ui::Rect &r) {
  if (r.empty()) return;
  lcd.setClipRect(r.x, r.y, r.w, r.h);
  frame.pushSprite(&lcd, 0, 0);
  lcd.clearClipRect();
}

static void startTransition(ui::Page *to, Tr kind) {
  const uint32_t now = millis();
  frame.pushSprite(&snap, 0, 0);
  if (shown) shown->leave();
  to->renderFull(frame, now);
  tr = kind;
  trTo = to;
  trStart = now;
}

static float fadeFactor = 1;

static void updateTransition(uint32_t now) {
  const float t = style::clamp01((float)(now - trStart) / style::SLOW);
  const float e = style::ease(t);
  switch (tr) {
    case Tr::SlideFwd:
    case Tr::SlideBack: {
      const int dir = tr == Tr::SlideFwd ? 1 : -1;
      const int off = (int)lroundf(W * e);
      snap.pushSprite(&lcd, -dir * off, 0);
      frame.pushSprite(&lcd, dir * (W - off), 0);
      break;
    }
    case Tr::Rise: {
      const int y = (int)lroundf(H * (1 - e));
      frame.pushSprite(&lcd, 0, y);
      break;
    }
    case Tr::Sink: {
      const int y = (int)lroundf(H * e);
      lcd.setClipRect(0, 0, W, y);
      frame.pushSprite(&lcd, 0, 0);
      lcd.clearClipRect();
      snap.pushSprite(&lcd, 0, y);
      break;
    }
    case Tr::Fade: {
      static bool swapped = false;
      if (t < 0.5f) { fadeFactor = 1 - style::ease(t * 2); swapped = false; }
      else {
        if (!swapped) { frame.pushSprite(&lcd, 0, 0); swapped = true; }
        fadeFactor = style::ease((t - 0.5f) * 2);
      }
      break;
    }
    case Tr::None: break;
  }
  if (t >= 1) {
    if (tr == Tr::Fade) fadeFactor = 1;
    tr = Tr::None;
    shown = trTo;
    shown->enter();
    frame.pushSprite(&lcd, 0, 0);
    if (queuedGesture >= 0) {
      const Gesture q = (Gesture)queuedGesture;
      queuedGesture = -1;
      onGesture(q);
    }
  }
}

constexpr uint32_t RAIN_MS = 2800;
constexpr int RAIN_N = 26;
struct RainHeart { float x, size, delay, sway, phase; uint16_t col; };
static RainHeart rainH[RAIN_N];
static uint32_t rainStart = 0;
static bool raining = false;

static void startHeartRain(uint32_t now) {
  const uint16_t cols[3] = {style::LOVE, style::LOVE_LIGHT, style::LOVE_DEEP};
  for (int i = 0; i < RAIN_N; i++) {
    rainH[i] = {(float)(esp_random() % W), 7.0f + esp_random() % 10, (esp_random() % 350) / 1000.0f,
                8.0f + esp_random() % 9, (esp_random() % 628) / 100.0f, cols[i % 3]};
  }
  rainStart = now;
  raining = true;
}

struct HeartMask { int w = 0, h = 0, ox = 0, oy = 0; uint8_t *a = nullptr; };
static HeartMask heartMasks[18];
static LGFX_Sprite *rainBase = nullptr;
static int rainTop = H, rainBot = 0;

static const HeartMask &heartMask(int r) {
  r = constrain(r, 2, 17);
  HeartMask &m = heartMasks[r];
  if (m.a) return m;
  m.w = 2 * r + 6;
  m.h = (int)(1.9f * r) + 6;
  m.ox = m.w / 2;
  m.oy = (int)(0.85f * r) + 3;
  LGFX_Sprite tmp;
  tmp.setColorDepth(16);
  tmp.createSprite(m.w, m.h);
  tmp.fillScreen(TFT_BLACK);
  style::heart(tmp, m.ox, m.oy, r, TFT_WHITE);
  m.a = (uint8_t *)malloc(m.w * m.h);
  for (int y = 0; y < m.h; y++)
    for (int x = 0; x < m.w; x++) m.a[y * m.w + x] = (uint8_t)((tmp.readPixel(x, y) >> 5 & 0x3F) * 255 / 63);
  tmp.deleteSprite();
  return m;
}

static void stampHeart(int cx, int cy, int r, uint16_t col, int &top, int &bot) {
  const HeartMask &m = heartMask(r);
  uint16_t *buf = (uint16_t *)frame.getBuffer();
  const int cr = col >> 11, cg = col >> 5 & 0x3F, cb = col & 0x1F;
  const int x0 = cx - m.ox, y0 = cy - m.oy;
  for (int y = max(0, -y0); y < m.h && y0 + y < H; y++) {
    uint16_t *row = buf + (y0 + y) * W;
    const uint8_t *ar = m.a + y * m.w;
    for (int x = max(0, -x0); x < m.w && x0 + x < W; x++) {
      const int a = ar[x];
      if (!a) continue;
      uint16_t &px = row[x0 + x];
      if (a > 250) { px = __builtin_bswap16(col); continue; }
      const uint16_t d = __builtin_bswap16(px);
      const int dr = d >> 11, dg = d >> 5 & 0x3F, db = d & 0x1F;
      px = __builtin_bswap16((uint16_t)((dr + ((cr - dr) * a >> 8)) << 11 | (dg + ((cg - dg) * a >> 8)) << 5 |
                                        (db + ((cb - db) * a >> 8))));
    }
  }
  top = min(top, max(0, y0));
  bot = max(bot, min(H, y0 + m.h));
}

static void drawHeartRain(uint32_t now, int &top, int &bot) {
  const float t = (float)(int32_t)(now - rainStart) / RAIN_MS;
  for (const RainHeart &h : rainH) {
    const float k = (t - h.delay) / (1 - h.delay);
    if (k <= 0 || k >= 1) continue;
    const float y = H + h.size * 2 - k * (H + h.size * 4);
    const float x = h.x + h.sway * sinf(k * 2 * (float)M_PI * 1.3f + h.phase);
    const float grow = style::clamp01(k * 6) * (1 - style::clamp01((k - 0.85f) * 6.7f));
    const int r = (int)lroundf(h.size * grow);
    if (r >= 2) stampHeart((int)lroundf(x), (int)lroundf(y), r, h.col, top, bot);
  }
}

static void updatePages(uint32_t now) {
  if (tr != Tr::None) { updateTransition(now); return; }
  ui::Page *want = desiredPage();
  if (want != shown) {
    Tr kind;
    if (!shown || fadeNext) kind = Tr::Fade;
    else if (isOverlay(want) && !isOverlay(shown)) kind = Tr::Rise;
    else if (isOverlay(shown) && !isOverlay(want)) kind = Tr::Sink;
    else if (isOverlay(want)) kind = Tr::Rise;
    else {
      int from = 0;
      for (int i = 0; i < LOOP_N; i++) if (loopPages[i] == shown) from = i;
      kind = (from + 1) % LOOP_N == loopIdx ? Tr::SlideFwd : Tr::SlideBack;
    }
    fadeNext = false;
    startTransition(want, kind);
    return;
  }
  if (raining) {
    static uint32_t lastRain = 0, rainFrame = 0;
    if (now - lastRain < style::FRAME_MS) return;
    lastRain = now;
    if (!rainBase) {
      rainBase = new LGFX_Sprite(&lcd);
      rainBase->setPsram(true);
      rainBase->setColorDepth(16);
      rainBase->createSprite(W, H);
    }
    const bool fresh = rainFrame++ % 3 == 0;
    if (fresh) shown->renderFull(*rainBase, now);
    if ((int32_t)(now - rainStart) >= (int32_t)RAIN_MS) {
      raining = false;
      rainFrame = 0;
      shown->renderFull(frame, now);
      frame.pushSprite(&lcd, 0, 0);
      rainTop = H;
      rainBot = 0;
      return;
    }
    memcpy(frame.getBuffer(), rainBase->getBuffer(), W * H * 2);
    int top = H, bot = 0;
    drawHeartRain(now, top, bot);
    const int y0 = min(top, rainTop), y1 = max(bot, rainBot);
    rainTop = top;
    rainBot = bot;
    if (fresh) frame.pushSprite(&lcd, 0, 0);
    else if (y1 > y0) pushRect({0, y0, W, y1 - y0});
    return;
  }
  ui::Rect dirty;
  shown->update(frame, now, dirty);
  pushRect(dirty);
}

static void love() {
  const uint32_t now = millis();
  if (shown) shown->love(now);
  react(style::LOVE_RGB, 900);
  say(Sound::Chirp);
}

static void onGesture(Gesture g) {
  const uint32_t now = millis();
  if (g != Gesture::Hover && g != Gesture::Leave) lastInteraction = now;
  if (asleep) {
    if (g == Gesture::Tap1 || g == Gesture::Tap2 || g == Gesture::Tap3) cycleNight();
    else if (g == Gesture::Hold) wakeNow(false);
    return;
  }
  if (g == Gesture::Hover || g == Gesture::Leave) {
    pages::hover(g == Gesture::Hover);
    return;
  }
  if (tr != Tr::None) { queuedGesture = (int8_t)g; return; }
  Serial.printf("gesture %d on %s\n", (int)g, shown ? shown->name() : "-");

  if (shown == &chat::recordPage()) {
    if (g == Gesture::Hold) { chat::stopRecording(false); say(Sound::PomoStop); }
    else if (g != Gesture::Caress) chat::stopRecording(true);
    return;
  }
  if (pomoDone) {
    const bool wasFocus = pomo == Pomo::Focus;
    pages::bigEyes.set(Face::Neutral);
    if (g != Gesture::Hold) pomoEnd(true);
    else if (wasFocus) pomoBreak();
    else pomoBegin();
    return;
  }
  if (g == Gesture::Caress) {
    love();
    chat::sendHeart();
    return;
  }

  if (shown == &chat::notePage()) {
    if (g == Gesture::Tap1) { chat::dismiss(); say(Sound::Tap); }
    else if (g == Gesture::Tap2) chat::startRecording();
    else if (g == Gesture::Tap3) chat::replay();
    else if (g == Gesture::Hold) sleepNow();
  } else if (shown == &pages::pomodoro()) {
    if (g == Gesture::Tap1) pomoTogglePause();
    else if (g == Gesture::Tap2) pomoEnd(true);
    else if (g == Gesture::Hold) {
      if (pomo == Pomo::Focus) pomoBreak();
      else pomoBegin();
    }
  } else if (shown == &spotify::page()) {
    if (g == Gesture::Tap1) { spotify::togglePlay(); say(Sound::PomoPause); react(accentNow(), 400, 0.5f); }
    else if (g == Gesture::Tap2) { spotify::next(); say(Sound::Skip); }
    else if (g == Gesture::Tap3) { spotify::prev(); say(Sound::Skip); }
    else if (g == Gesture::Hold) { spotifyOpen = false; say(Sound::PomoStop); }
  } else {
    if (g == Gesture::Tap1) {
      loopIdx = (loopIdx + 1) % LOOP_N;
      prefs.putUChar("page", loopIdx);
      say(Sound::Tap);
    } else if (g == Gesture::Tap2) pomoBegin();
    else if (g == Gesture::Tap3) chat::startRecording();
    else if (g == Gesture::Hold) sleepNow();
  }
}

static void calibrateTouch() {
  for (int i = 0; i < 20; i++) { touchRead(pins::TOUCH); delay(10); }
  uint64_t acc = 0;
  const int n = 40;
  for (int i = 0; i < n; i++) { acc += touchRead(pins::TOUCH); delay(5); }
  touchBase = (float)acc / n;
  Serial.printf("touch: base=%lu enter=%lu exit=%lu (%.1f%%)\n", (uint32_t)touchBase, touchEnterLvl(),
                touchExitLvl(), touchEnterPct);
}

static void updateTouch(uint32_t now) {
  static uint32_t lastPoll = 0;
  static uint8_t hi = 0, lo = 0, nearCount = 0;
  if (tapCount && !touched && now >= tapDecideAt) {
    const uint8_t n = tapCount;
    tapCount = 0;
    onGesture(n >= 3 ? Gesture::Tap3 : n == 2 ? Gesture::Tap2 : Gesture::Tap1);
  }
  if (now - lastPoll < 20) return;
  lastPoll = now;

  const uint32_t v = touchRead(pins::TOUCH);
  const float rise = 100.0f * ((float)v - touchBase) / touchBase;
  if (now < touchStreamUntil)
    Serial.printf("touch %lu  base %lu  %+.1f%%%s\n", v, (uint32_t)touchBase, rise,
                  touched ? "  <TOUCH>" : nearby ? "  <near>" : "");

  if (!touched) hi = v > touchEnterLvl() ? hi + 1 : 0;
  else lo = v < touchExitLvl() ? lo + 1 : 0;

  if (!touched) {
    if (!nearby) {
      nearCount = rise > NEAR_ENTER_PCT ? nearCount + 1 : 0;
      if (nearCount >= 5) { nearby = true; nearStart = now; nearCount = 0; onGesture(Gesture::Hover); }
    } else {
      nearCount = rise < NEAR_EXIT_PCT ? nearCount + 1 : 0;
      if (nearCount >= 10) { nearby = false; nearCount = 0; onGesture(Gesture::Leave); }
    }
  }
  if (!touched && !nearby && rise < NEAR_ENTER_PCT) touchBase += ((float)v - touchBase) / 128.0f;
  if (nearby && !touched && now - nearStart > NEAR_STUCK_MS) {
    touchBase = v;
    nearby = false;
    nearCount = 0;
    pages::hover(false);
  }
  if (touched && now - touchStart > STUCK_TOUCH_MS) {
    touchBase = v;
    touched = false;
    nearby = false;
    hi = lo = nearCount = 0;
    tapCount = 0;
    Serial.printf("touch stuck -> recalibrated: base=%lu\n", (uint32_t)touchBase);
    return;
  }

  if (!touched && hi >= 2) {
    touched = true;
    touchStart = now;
    holdFired = false;
    lo = 0;
    if (!asleep) react(accentNow(), style::QUICK * 3, 0.35f);
  } else if (touched && lo >= 2) {
    touched = false;
    hi = 0;
    const uint32_t dur = now - touchStart;
    if (holdFired) return;
    if (dur < TAP_MAX_MS) {
      if (asleep) { onGesture(Gesture::Tap1); return; }
      tapCount++;
      tapDecideAt = now + MULTI_TAP_GAP_MS;
      if (tapCount >= 3) tapDecideAt = now;
    } else {
      tapCount = 0;
      onGesture(Gesture::Caress);
    }
  }
  if (touched && !holdFired && now - touchStart >= HOLD_MS) {
    holdFired = true;
    tapCount = 0;
    onGesture(Gesture::Hold);
  }
}

static void setBacklightRaw(float pct) {
  const float k = style::clamp01(pct / 100.0f);
  uint32_t duty = (uint32_t)lroundf(k * k * ((1 << BL_BITS) - 1));
  if (pct > 0.05f && duty == 0) duty = 1;
  ledcWrite(pins::LCD_BL, duty);
}

static void updateBacklight(uint32_t now) {
  static uint32_t last = 0;
  const float dt = now - last;
  last = now;
  float target = userBl * daytime::screenLevel(daytime::daySec());
  if (asleep) target = nightLvl == 2 ? 0 : userBl * 0.30f * daytime::screenLevel(daytime::daySec());
  target *= fadeFactor;
  const float a = tr == Tr::Fade ? 1 : 1 - expf(-dt / blTau);
  blShown += (target - blShown) * a;
  if (fabsf(target - blShown) < 0.05f) { blShown = target; blTau = style::SLOW / 3.0f; }
  setBacklightRaw(blShown);
}

static void updateRing(uint32_t now) {
  static uint32_t last = 0;
  if (ringManual || now - last < style::FRAME_MS) return;
  const float dt = now - last;
  last = now;
  const int ds = daytime::daySec();
  constexpr style::RGB NIGHT_LIGHT{255, 128, 26};
  const float pinkT = asleep && chat::hasNote() ? 0.35f + 0.35f * sinf(millis() * 0.0015f) : 0;
  const style::RGB nightCol{(uint8_t)style::lerp(NIGHT_LIGHT.r, style::LOVE_RGB.r, pinkT),
                            (uint8_t)style::lerp(NIGHT_LIGHT.g, style::LOVE_RGB.g, pinkT),
                            (uint8_t)style::lerp(NIGHT_LIGHT.b, style::LOVE_RGB.b, pinkT)};
  const bool art = !asleep && spotifyOpen && shown == &spotify::page();
  const style::RGB acc = asleep ? nightCol : art ? spotify::artColor() : accentNow();
  const style::RGB acc2 = art ? spotify::artColor2() : acc;

  const float step = dt / style::SLOW;
  timerW = style::clamp01(timerW + (pomo != Pomo::Off ? step : -step));
  hoverW = style::clamp01(hoverW + (nearby && !asleep ? step * 2 : -step));
  ringOn = style::clamp01(ringOn + ((asleep && nightLvl >= 1) || !breathing && pomo == Pomo::Off ? -step : step));

  const float period = asleep ? 7000.0f : 4500.0f;
  const float breath = 0.12f + 0.88f * (0.5f - 0.5f * cosf(2 * (float)M_PI * (now % (uint32_t)period) / period));
  const float level = asleep ? 0.139f : daytime::ringLevel(ds);

  const pages::PomoInfo p = pages::pomoInfo();
  const float frac = p.totalS ? 1 - (float)p.leftS / p.totalS : 0;
  const float lit = (pomo == Pomo::Break ? frac : 1 - frac) * pins::RING_LEDS;
  const style::RGB tc = pomo == Pomo::Break ? style::CALM_RGB : acc;
  const float pulse = pomoPaused ? 0.35f + 0.25f * (0.5f - 0.5f * cosf(2 * (float)M_PI * (now % 2400) / 2400.0f))
                                 : 0.78f + 0.22f * (0.5f - 0.5f * cosf(2 * (float)M_PI * (now % 3000) / 3000.0f));
  const float tEase = style::ease(timerW), hEase = style::ease(hoverW);

  float rk = 0;
  if (reactLen && now - reactStart < reactLen) rk = reactAmp * style::swell((float)(now - reactStart) / reactLen);

  for (int i = 0; i < pins::RING_LEDS; i++) {
    const float b = asleep ? 1.0f : breath * (1 + 0.35f * hEase);
    const float tl = style::clamp01(lit - i) * pulse;
    const float mix = 0.5f + 0.5f * sinf(2 * (float)M_PI * ((float)i / pins::RING_LEDS + (now % 16000) / 16000.0f));
    float c[3] = {style::lerp(acc.r, acc2.r, mix) * b, style::lerp(acc.g, acc2.g, mix) * b,
                  style::lerp(acc.b, acc2.b, mix) * b};
    const float tcol[3] = {tc.r * tl, tc.g * tl, tc.b * tl};
    const float rc[3] = {(float)reactCol.r, (float)reactCol.g, (float)reactCol.b};
    for (int k = 0; k < 3; k++) {
      float v = style::lerp(c[k], tcol[k], tEase);
      v = style::lerp(v, rc[k], rk) * level * ringOn;
      ringOut[i][k] += (v - ringOut[i][k]) * (1 - expf(-dt / 60.0f));
    }
  }
}

static void ringTask(void *) {
  for (;;) {
    if (!ringManual) {
      for (int i = 0; i < pins::RING_LEDS; i++) {
        uint8_t o[3];
        for (int k = 0; k < 3; k++) {
          const float want = ringOut[i][k] * RING_CAP + (asleep ? 0 : ringErr[i][k]);
          const int q = constrain((int)lroundf(want), 0, 255);
          ringErr[i][k] = asleep ? 0 : want - q;
          o[k] = q;
        }
        ring.setPixelColor(i, ring.Color(o[0], o[1], o[2]));
      }
      ring.show();
    }
    vTaskDelay(pdMS_TO_TICKS(4));
  }
}

static void updateChat() {
  ota::alive();
  ota::setAllowed(asleep && wasSleepTime);
  if (ota::staged() && asleep && wasSleepTime && tr == Tr::None) ota::restart(true);
  String whatsNew;
  if (!asleep && !chat::recording() && ota::takeNews(whatsNew)) chat::fakeNote("I learned something new!", false, "Bubo");
  chat::setVoiceGain(gainNow(true));
  if (chat::takeArrived() && !asleep) {
    say(Sound::Love);
    react(style::LOVE_RGB, 1600);
  }
  if (chat::takeHeart() && !asleep) {
    Serial.println("chat: heart from the phone");
    if (shown) shown->love(millis());
    startHeartRain(millis());
    react(style::LOVE_RGB, 1200);
    say(Sound::Chirp);
  }
}

static void updateSpotify(uint32_t now) {
  if (!spotify::configured()) { spotifyOpen = false; return; }
  if (spotify::takeStarted() && !asleep) {
    spotifyOpen = true;
    spotifyIdleSince = 0;
  }
  spotify::Now n;
  const bool active = spotify::now(n) && n.active;
  if (spotifyOpen) {
    if (active && n.playing) spotifyIdleSince = 0;
    else if (!spotifyIdleSince) spotifyIdleSince = now;
    else if (now - spotifyIdleSince > SPOTIFY_IDLE_CLOSE_MS) spotifyOpen = false;
  }
}

static void applyTimezone() {
  setenv("TZ", tzPosix.c_str(), 1);
  tzset();
}

struct Net { String ssid, pass; };
static constexpr int MAX_NETS = 5;
static constexpr uint32_t WIFI_TRY_MS = 15000, WIFI_FIRST_TRY_MS = 25000;
static Net nets[MAX_NETS];
static int netCount = 0, netIdx = 0;
static uint32_t wifiNextTry = 0;

static void saveNets() {
  JsonDocument doc;
  JsonArray list = doc.to<JsonArray>();
  for (int i = 0; i < netCount; i++) {
    JsonArray n = list.add<JsonArray>();
    n.add(nets[i].ssid);
    n.add(nets[i].pass);
  }
  String out;
  serializeJson(doc, out);
  prefs.putString("nets", out);
}

static void saveLastNet() {
  if (prefs.getString("ssid", "") != nets[netIdx].ssid) prefs.putString("ssid", nets[netIdx].ssid);
  if (prefs.getString("pass", "") != nets[netIdx].pass) prefs.putString("pass", nets[netIdx].pass);
}

static int findNet(const String &ssid) {
  for (int i = 0; i < netCount; i++)
    if (nets[i].ssid == ssid) return i;
  return -1;
}

static int rememberNet(const String &ssid, const String &pass) {
  int i = findNet(ssid);
  if (i < 0) {
    if (netCount == MAX_NETS) {
      for (int k = 1; k < MAX_NETS; k++) nets[k - 1] = nets[k];
      netCount--;
    }
    i = netCount++;
  }
  nets[i] = {ssid, pass};
  saveNets();
  return i;
}

static void forgetNet(int i) {
  for (int k = i + 1; k < netCount; k++) nets[k - 1] = nets[k];
  nets[--netCount] = Net();
  if (netIdx >= netCount) netIdx = 0;
  saveNets();
  if (netCount) saveLastNet();
  else {
    prefs.remove("ssid");
    prefs.remove("pass");
  }
}

static void connectNet(int i, uint32_t patience) {
  netIdx = i;
  WiFi.disconnect();
  WiFi.begin(nets[i].ssid.c_str(), nets[i].pass.c_str());
  wifiNextTry = millis() + patience;
  Serial.printf("wifi: connecting to \"%s\"...\n", nets[i].ssid.c_str());
}

static void startWifi() {
  JsonDocument doc;
  if (!deserializeJson(doc, prefs.getString("nets", "[]")))
    for (JsonArray n : doc.as<JsonArray>())
      if (netCount < MAX_NETS) nets[netCount++] = {n[0] | "", n[1] | ""};
  const String last = prefs.getString("ssid", "");
  if (last.length()) {
    const int i = findNet(last);
    netIdx = i >= 0 ? i : rememberNet(last, prefs.getString("pass", ""));
  }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { ntpKick = true; }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
  configTzTime(tzPosix.c_str(), "pool.ntp.org", "time.google.com");
  if (netCount) connectNet(netIdx, WIFI_TRY_MS);
  else Serial.println("wifi: no network saved (use: wifi \"Network name\" password)");
}

static void updateWifi(uint32_t now) {
  if (WiFi.status() == WL_CONNECTED) {
    wifiNextTry = now + WIFI_TRY_MS;
    return;
  }
  if (netCount < 2 || (int32_t)(now - wifiNextTry) < 0) return;
  connectNet((netIdx + 1) % netCount, WIFI_TRY_MS);
}

static bool setManualTime(int hh, int mm) {
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
  struct tm t = {};
  time_t now = time(nullptr);
  if (daytime::valid()) localtime_r(&now, &t);
  else { t.tm_year = 2026 - 1900; t.tm_mon = 0; t.tm_mday = 1; }
  t.tm_hour = hh;
  t.tm_min = mm;
  t.tm_sec = 0;
  t.tm_isdst = -1;
  struct timeval tv = {mktime(&t), 0};
  settimeofday(&tv, nullptr);
  wasSleepTime = daytime::sleepTime(daytime::daySec());
  return true;
}

static const char *HELP = R"(
Bubo console
  status                   show everything
  page <bubo|clock|weather|calendar|simple>
  sleep | wake             night mode by hand
  night <0|1|2>            asleep: 0 ring+screen dim, 1 ring off, 2 all off (saved)
  bl <0-100>               backlight % (saved; scaled down in the evening)
  rot <0-3>                display rotation (2 = default, saved)
  face <neutral|happy|sleep|listen|love|curious|focus>
  love                     same as a caress
  tap [1|2|3] | caress | hold   simulate gestures
  pomo                     pomodoro status (double-tap Bubo to start)
  pomo start | break | stop | pause
  pomo <focus> <break>     minutes (default 25 5, saved)
  pomo fast                1 min focus + 30 s break, to test (not saved)
  weather                  weather status (refresh)
  wx <code> [night] | wx off   preview a weather (WMO code)
  shot                     screen copy (tools/shot.py)
  spotify                  spotify status
  spotify auth <clientId> <refreshToken>   (from tools/spotify_auth.py)
  spotify forget
  spotify demo [off]       preview the Spotify page with a fake song
  chat                     is he paired, the saved names
  chat from <name> | chat app <url>
  pair <code> | pair forget   the private link to the phone (code from setup.html)
  selftest                 encryption, chat and updates
  version | update         software version | look for a new one now
  chat note <text> | chat voice [text]   fake a note from the phone
  rec [stop|cancel]        record a voice note for the phone
  time | time <HH:MM>      show / set the time by hand
  wifi | wifi "<name>" <password>   show | add a network (keeps up to 5)
  wifi forget "<name>" | wifi forget all
  tz <POSIX TZ>            time zone (default Europe/Rome)
  vol <0-100>              speaker volume
  tone <hz> <ms>           play a tone
  touch [s]                stream raw touch values (default 10 s)
  tsens <percent>          touch sensitivity (default 16, saved)
  recal                    recalibrate touch (hands off!)
  ring <r> <g> <b> | ring off | ring auto
  mood <r> <g> <b> | mood auto     ring colour (auto = the hour colour)
  breath <on|off>
  scan                     Wi-Fi scan
  reboot
)";

static bool parseRGB(const String &args, int &r, int &g, int &b) {
  return sscanf(args.c_str(), "%d %d %d", &r, &g, &b) == 3;
}

static void printStatus() {
  Serial.printf("chip %s rev%d, %d MHz, psram free %lu KB, heap free %lu KB\n", ESP.getChipModel(),
                ESP.getChipRevision(), ESP.getCpuFreqMHz(), ESP.getFreePsram() >> 10, ESP.getFreeHeap() >> 10);
  Serial.printf("codec %s, i2s %s, vol %d, sound now %.0f%%\n", codecOk ? "OK" : "FAIL", i2sOk ? "OK" : "FAIL", volumePct, gainNow() * 100);
  Serial.printf("page %s (loop %s), %s, night level %d, backlight %d%% (now %.1f)\n", shown ? shown->name() : "-",
                loopPages[loopIdx]->name(), asleep ? "ASLEEP" : "awake", nightLvl, userBl, blShown);
  Serial.printf("face %s, rotation %d\n", eyes::name(pages::bigEyes.shown()), lcd.getRotation());
  char hm[5];
  daytime::hhmm(hm);
  Serial.printf("time %.2s:%.2s (%s), wifi %s, tz %s\n", hm, hm + 2, daytime::valid() ? "ok" : "not set",
                WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "not connected", tzPosix.c_str());
  Serial.printf("touch now %lu base %lu enter %lu exit %lu (%.1f%%)\n", touchRead(pins::TOUCH), (uint32_t)touchBase,
                touchEnterLvl(), touchExitLvl(), touchEnterPct);
  const pages::PomoInfo p = pages::pomoInfo();
  Serial.printf("pomodoro %s%s, %lu s left\n", pomo == Pomo::Focus ? "focus" : pomo == Pomo::Break ? "break" : "off",
                pomoPaused ? " (paused)" : "", (unsigned long)p.leftS);
  const style::RGB a = accentNow();
  Serial.printf("ring %s, colour %d,%d,%d (%s), breathing %s\n", ringManual ? "manual" : "auto", a.r, a.g, a.b,
                moodAuto ? "hour" : "mood", breathing ? "on" : "off");
  weather::Data w;
  if (weather::get(w)) Serial.printf("weather %s %.1f C, %s\n", weather::city(), w.temp, weather::words(w.code));
  else Serial.println("weather: no data yet");
  spotify::printStatus();
}

static void handleCommand(String line) {
  line.trim();
  if (!line.length()) return;
  const int sp = line.indexOf(' ');
  String cmd = sp < 0 ? line : line.substring(0, sp);
  String args = sp < 0 ? "" : line.substring(sp + 1);
  args.trim();
  cmd.toLowerCase();
  int r, g, b;

  if (cmd == "help" || cmd == "?") Serial.print(HELP);
  else if (cmd == "status") printStatus();
  else if (cmd == "page") {
    args.toLowerCase();
    for (int i = 0; i < LOOP_N; i++)
      if (args == loopPages[i]->name()) { loopIdx = i; prefs.putUChar("page", i); }
  } else if (cmd == "sleep") sleepNow();
  else if (cmd == "wake") wakeNow(false);
  else if (cmd == "night") {
    if (args.length()) { nightLvl = constrain(args.toInt(), 0, 2); prefs.putUChar("night", nightLvl); }
    Serial.printf("night level %d\n", nightLvl);
  } else if (cmd == "bl") {
    if (args.length()) { userBl = constrain(args.toInt(), 0, 100); prefs.putUChar("bl", userBl); }
    Serial.printf("backlight %d%%\n", userBl);
  } else if (cmd == "rot") {
    lcd.setRotation(args.toInt() & 3);
    prefs.putUChar("rot", lcd.getRotation());
    frame.pushSprite(&lcd, 0, 0);
  } else if (cmd == "face") {
    args.toLowerCase();
    Face f = Face::Neutral;
    for (Face c : {Face::Neutral, Face::Happy, Face::Sleep, Face::Listen, Face::Love, Face::Curious, Face::Focus})
      if (args == eyes::name(c)) f = c;
    pages::bigEyes.set(f);
  } else if (cmd == "love") love();
  else if (cmd == "rain") startHeartRain(millis());
  else if (cmd == "chat") {
    if (args.startsWith("from ")) chat::setFrom(args.substring(5));
    else if (args.startsWith("app ")) chat::setAppUrl(args.substring(4));
    else if (args.startsWith("note ")) chat::fakeNote(args.substring(5), false);
    else if (args.startsWith("voice")) chat::fakeNote(args.length() > 6 ? args.substring(6) : "", true);
    chat::printStatus();
  }
  else if (cmd == "pair") {
    if (args == "forget") chat::pair("");
    else if (args.length()) chat::pair(args);
    else chat::printStatus();
  }
  else if (cmd == "selftest") chat::selfTestSoon();
  else if (cmd == "version") Serial.printf("version %d\n", FW_VERSION);
  else if (cmd == "update") ota::request();
  else if (cmd == "rec") { if (args == "stop") chat::stopRecording(true); else if (args == "cancel") chat::stopRecording(false); else chat::startRecording(); }
  else if (cmd == "mic") {
    static int16_t mb[1600];
    uint32_t n = 0; double acc = 0; int peak = 0;
    const uint32_t t0 = millis();
    while (millis() - t0 < 1000) {
      const size_t k = audio::readMic(mb, 1600);
      for (size_t i = 0; i < k; i++) { acc += (double)mb[i] * mb[i]; peak = max(peak, abs((int)mb[i])); }
      n += k;
    }
    Serial.printf("mic: %lu samples  rms %.0f  peak %d\n", n, n ? sqrt(acc / n) : 0.0, peak);
  }
  else if (cmd == "tap") onGesture(args == "3" ? Gesture::Tap3 : args == "2" ? Gesture::Tap2 : Gesture::Tap1);
  else if (cmd == "caress") onGesture(Gesture::Caress);
  else if (cmd == "hold") onGesture(Gesture::Hold);
  else if (cmd == "pomo") {
    args.toLowerCase();
    int f, br;
    if (args == "start") { if (pomo == Pomo::Off) pomoBegin(); }
    else if (args == "stop") pomoEnd(true);
    else if (args == "break") pomoBreak();
    else if (args == "pause") { if (pomo != Pomo::Off) pomoTogglePause(); }
    else if (args == "fast") { pomoFocusS = 60; pomoBreakS = 30; }
    else if (sscanf(args.c_str(), "%d %d", &f, &br) == 2 && f >= 1 && f <= 120 && br >= 1 && br <= 60) {
      pomoFocusS = f * 60;
      pomoBreakS = br * 60;
      prefs.putUShort("pomoF", f);
      prefs.putUShort("pomoB", br);
    } else if (args.length()) Serial.println("usage: pomo | pomo start|break|stop|pause | pomo <focus> <break> | pomo fast");
    const pages::PomoInfo p = pages::pomoInfo();
    Serial.printf("pomodoro %s%s, %lu:%02lu left, focus %lu:%02lu, break %lu:%02lu\n",
                  pomo == Pomo::Focus ? "focus" : pomo == Pomo::Break ? "break" : "off", pomoPaused ? " (paused)" : "",
                  (unsigned long)p.leftS / 60, (unsigned long)p.leftS % 60, pomoFocusS / 60, pomoFocusS % 60,
                  pomoBreakS / 60, pomoBreakS % 60);
  } else if (cmd == "weather") {
    weather::refreshNow();
    weather::Data w;
    if (weather::get(w))
      Serial.printf("weather %s: %.1f C (feels %.1f), %s, %d/%d, rain %d%%\n", weather::city(), w.temp, w.feels,
                    weather::words(w.code), (int)w.tmin, (int)w.tmax, w.rainPct);
    else Serial.println("weather: no data yet (refreshing)");
  } else if (cmd == "spotify") {
    if (args.startsWith("auth ")) {
      String rest = args.substring(5);
      rest.trim();
      const int s2 = rest.indexOf(' ');
      if (s2 > 0) spotify::setAuth(rest.substring(0, s2), rest.substring(s2 + 1));
      else Serial.println("usage: spotify auth <clientId> <refreshToken>");
    } else if (args == "forget") spotify::forget();
    else if (args == "demo" || args == "demo on") spotify::demo(true);
    else if (args == "demo off") spotify::demo(false);
    spotify::printStatus();
  } else if (cmd == "time") {
    int hh, mm;
    if (args.length() && sscanf(args.c_str(), "%d:%d", &hh, &mm) == 2)
      Serial.println(setManualTime(hh, mm) ? "time set" : "usage: time HH:MM");
    char hm[5];
    daytime::hhmm(hm);
    Serial.printf("time %.2s:%.2s (%s)\n", hm, hm + 2, daytime::valid() ? "ok" : "not set yet");
  } else if (cmd == "wifi") {
    const bool forget = args.startsWith("forget ");
    if (args == "forget") {
      WiFi.disconnect();
      wifiNextTry = millis() + WIFI_TRY_MS;
      Serial.println("wifi: disconnected (to forget: wifi forget \"name\" | wifi forget all)");
    } else if (args == "forget all") {
      while (netCount) forgetNet(0);
      WiFi.disconnect();
      Serial.println("wifi: all forgotten");
    } else if (args.length()) {
      String what = forget ? args.substring(7) : args, ssid, pass;
      what.trim();
      if (what[0] == '"') {
        const int q = what.indexOf('"', 1);
        ssid = what.substring(1, q < 0 ? what.length() : q);
        pass = q < 0 ? "" : what.substring(q + 1);
      } else {
        const int s = forget ? -1 : what.indexOf(' ');
        ssid = s < 0 ? what : what.substring(0, s);
        pass = s < 0 ? "" : what.substring(s + 1);
      }
      pass.trim();
      if (forget) {
        const int i = findNet(ssid);
        if (i >= 0) {
          const bool current = i == netIdx;
          if (i < netIdx) netIdx--;
          forgetNet(i);
          if (current) {
            WiFi.disconnect();
            if (netCount) connectNet(netIdx, WIFI_TRY_MS);
          }
        }
        Serial.println(i >= 0 ? "wifi: forgotten" : "wifi: I don't know that one");
      } else if (ssid.length()) connectNet(rememberNet(ssid, pass), WIFI_FIRST_TRY_MS);
    } else {
      Serial.printf("wifi: saved \"%s\", %s\n", netCount ? nets[netIdx].ssid.c_str() : "",
                    WiFi.status() == WL_CONNECTED ? ("connected, " + WiFi.localIP().toString()).c_str()
                                                  : "not connected");
      for (int i = 0; i < netCount; i++)
        if (i != netIdx) Serial.printf("wifi: also knows \"%s\"\n", nets[i].ssid.c_str());
    }
  } else if (cmd == "tz") {
    if (args.length()) {
      tzPosix = args;
      prefs.putString("tz", tzPosix);
      applyTimezone();
      if (WiFi.status() == WL_CONNECTED) configTzTime(tzPosix.c_str(), "pool.ntp.org", "time.google.com");
    }
    Serial.printf("tz %s\n", tzPosix.c_str());
  } else if (cmd == "vol") {
    volumePct = constrain(args.toInt(), 0, 100);
    es8311::setVolume(volumePct);
    prefs.putUChar("vol", volumePct);
    Serial.printf("volume %d\n", volumePct);
  } else if (cmd == "sfx") {
    audio::play((Sound)constrain(args.toInt(), 0, (int)Sound::Skip), 1);
  } else if (cmd == "tone") {
    int hz = 440, ms = 500;
    sscanf(args.c_str(), "%d %d", &hz, &ms);
    audio::tone(hz, constrain(ms, 10, 5000));
  } else if (cmd == "touch") touchStreamUntil = millis() + (args.length() ? args.toInt() : 10) * 1000;
  else if (cmd == "tsens") {
    const float p = args.toFloat();
    if (p >= 0.5f && p <= 50.0f) { touchEnterPct = p; prefs.putFloat("tsens", p); }
    Serial.printf("touch sensitivity %.1f%% (enter %lu, exit %lu)\n", touchEnterPct, touchEnterLvl(), touchExitLvl());
  } else if (cmd == "recal") calibrateTouch();
  else if (cmd == "ring") {
    if (args == "off") { ringManual = true; ring.clear(); ring.show(); }
    else if (args == "auto") ringManual = false;
    else if (parseRGB(args, r, g, b)) {
      ringManual = true;
      for (int i = 0; i < pins::RING_LEDS; i++)
        ring.setPixelColor(i, ring.Color(r * RING_CAP, g * RING_CAP, b * RING_CAP));
      ring.show();
    } else Serial.println("usage: ring <r> <g> <b> | off | auto");
  } else if (cmd == "ringraw") {
    if (parseRGB(args, r, g, b)) {
      ringManual = true;
      for (int i = 0; i < pins::RING_LEDS; i++) ring.setPixelColor(i, ring.Color(r, g, b));
      ring.show();
    }
  } else if (cmd == "ringinfo") {
    const style::RGB a = accentNow();
    const float lv = daytime::ringLevel(daytime::daySec());
    Serial.printf("ring colour %d,%d,%d  day level %.2f  cap %.0f%%  peak LED %d,%d,%d (%.0f%% of full)\n", a.r, a.g, a.b, lv,
                  RING_CAP * 100, (int)(a.r * lv * RING_CAP), (int)(a.g * lv * RING_CAP), (int)(a.b * lv * RING_CAP),
                  lv * RING_CAP * 100);
  } else if (cmd == "mood") {
    if (args == "auto") moodAuto = true;
    else if (parseRGB(args, r, g, b)) { mood = {(uint8_t)r, (uint8_t)g, (uint8_t)b}; moodAuto = false; ringManual = false; }
  } else if (cmd == "breath") breathing = args != "off";
  else if (cmd == "scan") {
    Serial.println("scanning...");
    const int n = WiFi.scanNetworks();
    for (int i = 0; i < n && i < 12; i++)
      Serial.printf("  %-32s %4d dBm ch%d\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i));
    WiFi.scanDelete();
  } else if (cmd == "shot") {
    Serial.printf("SHOT %d %d %d\n", W, H, W * H * 2);
    Serial.flush();
    Serial.write((const uint8_t *)frame.getBuffer(), W * H * 2);
    Serial.flush();
    Serial.println();
  } else if (cmd == "wx") {
    if (args == "off") weather::demoOff();
    else weather::demo(args.toInt(), args.indexOf("night") < 0);
  } else if (cmd == "bldbg") {
    Serial.printf("bl duty %lu freq %lu shown %.1f fade %.2f tr %d shown %s\n", (unsigned long)ledcRead(pins::LCD_BL),
                  (unsigned long)ledcReadFreq(pins::LCD_BL), blShown, fadeFactor, (int)tr, shown ? shown->name() : "-");
  } else if (cmd == "reboot") ESP.restart();
  else Serial.printf("unknown: %s (try help)\n", cmd.c_str());

  if (cmd != "help" && cmd != "?") Serial.println("ok");
}

static void pollSerial() {
  while (Serial.available()) {
    const char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch == '\n') {
      handleCommand(lineBuf);
      lineBuf = "";
    } else if (lineBuf.length() < 1200) lineBuf += ch;
  }
}

void setup() {
  Serial.setRxBufferSize(2048);
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Bubo ===");

  pinMode(pins::AMP_EN, OUTPUT);
  digitalWrite(pins::AMP_EN, HIGH);

  prefs.begin("bubo", false);
  ota::begin(prefs);
  const bool quietStart = ota::quietBoot();
  userBl = prefs.getUChar("bl", 80);
  volumePct = prefs.getUChar("vol", 70);
  nightLvl = prefs.getUChar("night", 0) % 3;
  loopIdx = prefs.getUChar("page", 0) % LOOP_N;
  touchEnterPct = prefs.getFloat("tsens", touchEnterPct);
  tzPosix = prefs.getString("tz", tzPosix);
  pomoFocusS = prefs.getUShort("pomoF", 25) * 60;
  pomoBreakS = prefs.getUShort("pomoB", 5) * 60;

  lcd.init();
  lcd.setRotation(prefs.getUChar("rot", 2) & 3);
  lcd.fillScreen(TFT_BLACK);
  if (!ledcAttach(pins::LCD_BL, BL_PWM_FREQ, BL_BITS)) Serial.println("backlight PWM attach FAILED");
  setBacklightRaw(0);
  for (LGFX_Sprite *s : {&frame, &snap}) {
    s->setPsram(true);
    s->setColorDepth(16);
    if (!s->createSprite(W, H)) Serial.println("frame alloc FAILED");
    s->fillScreen(TFT_BLACK);
  }
  type::init(frame);
  pages::begin(lcd);
  loopPages[0] = &pages::bubo();
  loopPages[1] = &pages::clock();
  loopPages[2] = &pages::weather();
  loopPages[3] = &pages::calendar();
  loopPages[4] = &pages::simple();
  Serial.println("display OK");

  ring.begin();
  ring.setBrightness(255);
  ring.clear();
  ring.show();
  xTaskCreatePinnedToCore(ringTask, "ring", 3072, nullptr, 2, nullptr, 0);
  onboard.begin();
  onboard.clear();
  onboard.show();

  Wire.begin(pins::I2C_SDA, pins::I2C_SCL, 400000);
  i2s.setPins(pins::I2S_BCLK, pins::I2S_LRCK, pins::I2S_DOUT, pins::I2S_DIN, pins::I2S_MCLK);
  i2sOk = i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  codecOk = es8311::begin(Wire, pins::ES8311_ADDR);
  es8311::setVolume(volumePct);
  delay(50);
  digitalWrite(pins::AMP_EN, LOW);
  if (i2sOk) audio::begin(i2s, SAMPLE_RATE);
  Serial.printf("audio: i2s %s, codec %s\n", i2sOk ? "OK" : "FAIL", codecOk ? "OK" : "FAIL");

  calibrateTouch();

  applyTimezone();
  startWifi();
  weather::begin(45.4642f, 9.19f, "Milan");
  spotify::begin(prefs, lcd);
  chat::begin(prefs, lcd);
  web::begin();

  randomSeed(esp_random());
  wasSleepTime = daytime::sleepTime(daytime::daySec());
  lastInteraction = millis();
  blTau = 900;
  if (quietStart) {
    asleep = true;
    pages::bigEyes.set(Face::Sleep);
  } else say(Sound::Wake);
  Serial.println("ready - type 'help'");
}

void loop() {
  web::loop();
  const uint32_t now = millis();
  pollSerial();
  updateWifi(now);
  updateTouch(now);
  if (ntpKick) {
    ntpKick = false;
    if (netCount) saveLastNet();
    configTzTime(tzPosix.c_str(), "pool.ntp.org", "time.google.com");
    Serial.println("wifi: connected, syncing time");
    weather::refreshNow();
  }
  updatePomodoro(now);
  updateNight(now);
  updateChat();
  updateSpotify(now);
  updatePages(now);
  updateBacklight(now);
  updateRing(now);
  delay(1);
}
