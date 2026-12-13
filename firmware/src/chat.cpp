#include "chat.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "audio.h"
#include "daytime.h"
#include "eyes.h"
#include "glyphs.h"
#include "style.h"
#include "type.h"

namespace chat {
namespace {

using ui::H;
using ui::Rect;
using ui::W;

constexpr uint32_t RATE = 16000;
constexpr uint32_t POLL_MS = 5000;
constexpr size_t MAX_WAV = 2u << 20;
constexpr uint32_t REC_MAX_MS = 30000;
constexpr size_t REC_MAX = RATE * REC_MAX_MS / 1000;
constexpr int MAX_NOTES = 4;
constexpr int LEVELS = 24;

Preferences *prefs = nullptr;
SemaphoreHandle_t lock = nullptr;
String key, from, app, since;
volatile float voiceGain = 0.8f;
WiFiClientSecure tls;

String topicIn() { return "bubo-" + key + "-in"; }
String topicOut() { return "bubo-" + key + "-out"; }

struct Note {
  String id, text;
  uint8_t *raw = nullptr;
  const int16_t *pcm = nullptr;
  size_t samples = 0;
  bool opened = false;
};
Note notes[MAX_NOTES];
int noteCount = 0;
volatile uint32_t noteVersion = 1;
volatile bool arrived = false, heartIn = false;

void freeNote(Note &n) {
  if (n.raw) free(n.raw);
  n = Note();
}

struct OutMsg { String body, tags; uint8_t prio; };
OutMsg outbox[4];
int outCount = 0;

void queueOut(const String &body, const char *tags, uint8_t prio) {
  xSemaphoreTake(lock, portMAX_DELAY);
  if (outCount < 4) outbox[outCount++] = {body, tags, prio};
  xSemaphoreGive(lock);
}

enum class Rec : uint8_t { Idle, Recording, Sending, Sent, Failed };
volatile Rec rec = Rec::Idle;
volatile bool recStop = false, recSend = false;
volatile size_t recLen = 0;
volatile uint32_t recStart = 0, recDoneAt = 0;
volatile float levels[LEVELS];
volatile int levelHead = 0;
uint8_t *recBuf = nullptr;
TaskHandle_t recTask = nullptr;

int16_t *recPcm() { return (int16_t *)(recBuf + 44); }

void putLE(uint8_t *p, uint32_t v, int n) {
  for (int i = 0; i < n; i++) p[i] = (v >> (8 * i)) & 0xFF;
}
void wavHeader(uint8_t *h, size_t samples) {
  const uint32_t data = samples * 2;
  memcpy(h, "RIFF", 4); putLE(h + 4, 36 + data, 4); memcpy(h + 8, "WAVEfmt ", 8);
  putLE(h + 16, 16, 4); putLE(h + 20, 1, 2); putLE(h + 22, 1, 2); putLE(h + 24, RATE, 4);
  putLE(h + 28, RATE * 2, 4); putLE(h + 32, 2, 2); putLE(h + 34, 16, 2);
  memcpy(h + 36, "data", 4); putLE(h + 40, data, 4);
}

size_t cleanUp(int16_t *s, size_t n) {
  const size_t head = RATE * 150 / 1000, tail = RATE * 250 / 1000;
  if (n <= head + tail + RATE / 4) return 0;
  memmove(s, s + head, (n - head - tail) * 2);
  n -= head + tail;
  double mean = 0;
  for (size_t i = 0; i < n; i++) mean += s[i];
  mean /= n;
  int peak = 1;
  for (size_t i = 0; i < n; i++) peak = max(peak, abs((int)(s[i] - mean)));
  const float g = min(8.0f, 0.7f * 32767 / peak);
  for (size_t i = 0; i < n; i++) s[i] = (int16_t)constrain((s[i] - mean) * g, -32767.0, 32767.0);
  const size_t f = RATE * 15 / 1000;
  for (size_t i = 0; i < f && i < n; i++) {
    s[i] = s[i] * (float)i / f;
    s[n - 1 - i] = s[n - 1 - i] * (float)i / f;
  }
  return n;
}

void recordTask(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    int16_t chunk[512];
    const uint32_t t0 = millis();
    while (millis() - t0 < 120) audio::readMic(chunk, 512);
    recLen = 0;
    recStart = millis();
    for (int i = 0; i < LEVELS; i++) levels[i] = 0;
    while (!recStop && recLen < REC_MAX) {
      const size_t want = min<size_t>(512, REC_MAX - recLen);
      const size_t k = audio::readMic(recPcm() + recLen, want);
      if (!k) { vTaskDelay(1); continue; }
      double acc = 0;
      for (size_t i = 0; i < k; i++) acc += (double)recPcm()[recLen + i] * recPcm()[recLen + i];
      const float rms = sqrtf(acc / k);
      levels[levelHead] = style::clamp01(log10f(1 + rms) / 3.6f);
      levelHead = (levelHead + 1) % LEVELS;
      recLen += k;
    }
    if (recSend) {
      recLen = cleanUp(recPcm(), recLen);
      if (recLen) {
        wavHeader(recBuf, recLen);
        rec = Rec::Sending;
        continue;
      }
    }
    rec = Rec::Idle;
  }
}

bool publishText(const OutMsg &m) {
  HTTPClient http;
  if (!http.begin(tls, "https://ntfy.sh/" + topicOut())) return false;
  http.addHeader("Title", "Bubo");
  if (app.length()) http.addHeader("Click", app + "/");
  if (m.tags.length()) http.addHeader("Tags", m.tags);
  http.addHeader("Priority", String(m.prio));
  const int code = http.POST(m.body);
  http.end();
  if (code != 200) Serial.printf("chat: send failed (%d)\n", code);
  return code == 200;
}

bool uploadVoice() {
  HTTPClient http;
  if (!http.begin(tls, "https://ntfy.sh/" + topicOut())) return false;
  http.setTimeout(20000);
  const uint32_t secs = (recLen + RATE / 2) / RATE;
  char msg[48];
  snprintf(msg, sizeof msg, "voice note (%lu:%02lu)", secs / 60, secs % 60);
  http.addHeader("Title", "Bubo");
  if (app.length()) http.addHeader("Click", app + "/");
  http.addHeader("Message", msg);
  http.addHeader("Filename", "bubo-voice.wav");
  http.addHeader("Tags", "studio_microphone,bubo-voice");
  const int code = http.sendRequest("PUT", recBuf, 44 + recLen * 2);
  http.end();
  Serial.printf("chat: voice upload %u bytes -> %d\n", (unsigned)(44 + recLen * 2), code);
  return code == 200;
}

bool downloadWav(const String &url, Note &n) {
  HTTPClient http;
  if (!http.begin(tls, url)) return false;
  http.setTimeout(15000);
  const int code = http.GET();
  const int len = http.getSize();
  if (code != 200 || len <= 44 || (size_t)len > MAX_WAV) {
    Serial.printf("chat: voice download %d (%d bytes)\n", code, len);
    http.end();
    return false;
  }
  uint8_t *buf = (uint8_t *)ps_malloc(len);
  if (!buf) { http.end(); return false; }
  WiFiClient *s = http.getStreamPtr();
  int got = 0;
  uint32_t last = millis();
  while (got < len && millis() - last < 8000) {
    const int a = s->available();
    if (a > 0) { got += s->readBytes(buf + got, min(a, len - got)); last = millis(); }
    else vTaskDelay(2);
  }
  http.end();
  size_t p = 12;
  bool fmtOk = false;
  while (p + 8 <= (size_t)got) {
    const uint32_t sz = buf[p + 4] | buf[p + 5] << 8 | buf[p + 6] << 16 | buf[p + 7] << 24;
    if (!memcmp(buf + p, "fmt ", 4))
      fmtOk = (buf[p + 8] | buf[p + 9] << 8) == 1 && (buf[p + 10] | buf[p + 11] << 8) == 1 &&
              (buf[p + 22] | buf[p + 23] << 8) == 16;
    if (!memcmp(buf + p, "data", 4)) {
      if (!fmtOk) break;
      size_t off = p + 8;
      if (off & 1) { memmove(buf + off - 1, buf + off, got - off); off--; }
      n.raw = buf;
      n.pcm = (const int16_t *)(buf + off);
      n.samples = min<size_t>(sz, got - off) / 2;
      return true;
    }
    p += 8 + sz + (sz & 1);
  }
  Serial.println("chat: voice note is not 16-bit mono WAV");
  free(buf);
  return false;
}

bool onlyHearts(const String &s) {
  String t = s;
  for (const char *h : {"♥", "❤", "️", "\U0001F495", "\U0001F496", "\U0001F497", "\U0001F493",
                        "\U0001F49E", "\U0001F970", "<3", " ", "\n"})
    t.replace(h, "");
  return s.length() && !t.length();
}

void handleMessage(JsonObject m) {
  const String id = m["id"] | "";
  if (id.length()) since = id;
  if (strcmp(m["event"] | "", "message")) return;
  String text = m["message"] | "";
  const String who = m["title"] | "";
  if (who.length() && who != from) {
    from = who;
    prefs->putString("lkFrom", from);
    noteVersion++;
  }
  bool heart = false, voiceTag = false;
  for (JsonVariant t : m["tags"].as<JsonArray>()) {
    const char *tag = t | "";
    if (!strcmp(tag, "bubo-heart")) heart = true;
    if (!strcmp(tag, "bubo-voice")) voiceTag = true;
  }
  if (heart || onlyHearts(text)) {
    heartIn = true;
    return;
  }
  Note n;
  n.id = id;
  const char *url = m["attachment"]["url"] | "";
  if (*url) {
    if (!downloadWav(url, n)) text = "(a voice note that didn't arrive)";
    if (voiceTag) text = "";
  }
  n.text = text;
  xSemaphoreTake(lock, portMAX_DELAY);
  if (noteCount == MAX_NOTES) {
    freeNote(notes[0]);
    for (int i = 1; i < MAX_NOTES; i++) notes[i - 1] = notes[i];
    notes[MAX_NOTES - 1] = Note();
    noteCount--;
  }
  notes[noteCount++] = n;
  if (noteCount == 1) noteVersion++;
  xSemaphoreGive(lock);
  arrived = true;
  Serial.printf("chat: note %s (%u chars, %u samples)\n", id.c_str(), text.length(), (unsigned)n.samples);
}

void poll() {
  HTTPClient http;
  const String url = "https://ntfy.sh/" + topicIn() + "/json?poll=1&since=" + (since.length() ? since : "2m");
  if (!http.begin(tls, url)) return;
  http.setTimeout(8000);
  const int code = http.GET();
  if (code != 200) {
    Serial.printf("chat: poll %d\n", code);
    http.end();
    return;
  }
  const String body = http.getString();
  http.end();
  const String before = since;
  int start = 0;
  while (start < (int)body.length()) {
    int end = body.indexOf('\n', start);
    if (end < 0) end = body.length();
    if (end > start) {
      JsonDocument doc;
      if (!deserializeJson(doc, body.substring(start, end))) handleMessage(doc.as<JsonObject>());
    }
    start = end + 1;
  }
  if (since != before) prefs->putString("lkSince", since);
}

void task(void *) {
  tls.setInsecure();
  uint32_t lastPoll = 0;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED && key.length()) {
      if (rec == Rec::Sending) {
        const bool ok = uploadVoice();
        recDoneAt = millis();
        rec = ok ? Rec::Sent : Rec::Failed;
      }
      xSemaphoreTake(lock, portMAX_DELAY);
      const bool have = outCount > 0;
      OutMsg m = have ? outbox[0] : OutMsg();
      xSemaphoreGive(lock);
      if (have) {
        publishText(m);
        xSemaphoreTake(lock, portMAX_DELAY);
        for (int i = 1; i < outCount; i++) outbox[i - 1] = outbox[i];
        outCount--;
        xSemaphoreGive(lock);
      }
      if (millis() - lastPoll >= POLL_MS && rec != Rec::Recording) {
        lastPoll = millis();
        poll();
      }
    } else if (rec == Rec::Sending) {
      recDoneAt = millis();
      rec = Rec::Failed;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

String sanitize(const String &in) {
  String out;
  const char *s = in.c_str();
  while (*s) {
    uint32_t cp = (uint8_t)*s;
    int n = 1;
    if (cp >= 0xF0) { cp &= 0x07; n = 4; } else if (cp >= 0xE0) { cp &= 0x0F; n = 3; } else if (cp >= 0xC0) { cp &= 0x1F; n = 2; }
    for (int i = 1; i < n && s[i]; i++) cp = cp << 6 | (s[i] & 0x3F);
    const Glyph *g = cp == '\n' ? nullptr : type::find(FONT_TITLE, cp);
    if (cp == '\n' || (g && g->cp == cp)) out.concat(s, n);
    else if (cp == 0x2019 || cp == 0x2018) out += '\'';
    s += n;
  }
  out.trim();
  while (out.indexOf("  ") >= 0) out.replace("  ", " ");
  return out;
}

int wrap(const GlyphSet &F, const String &text, float maxW, String *lines, int maxLines) {
  int count = 0;
  String line;
  auto flush = [&]() {
    if (count < maxLines) lines[count] = line;
    count++;
    line = "";
  };
  int i = 0;
  while (i <= (int)text.length()) {
    int j = i;
    while (j < (int)text.length() && text[j] != ' ' && text[j] != '\n') j++;
    const String word = text.substring(i, j);
    const String tryLine = line.length() ? line + " " + word : word;
    if (line.length() && type::width(F, tryLine.c_str()) > maxW) {
      flush();
      line = word;
    } else line = tryLine;
    if (j >= (int)text.length() || text[j] == '\n') flush();
    i = j + 1;
  }
  if (count > maxLines) {
    lines[maxLines - 1] = type::fit(F, lines[maxLines - 1] + " …", maxW);
    count = maxLines;
  }
  return count;
}

class NotePage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) {
    bg = new LGFX_Sprite(&lcd);
    bg->setPsram(true);
    bg->setColorDepth(16);
    bg->createSprite(W, H);
  }
  const char *name() const override { return "note"; }
  eyes::Animator eyesA;

  void enter() override {
    eyesA.set(eyes::Face::Love, 2200);
    xSemaphoreTake(lock, portMAX_DELAY);
    Note *n = noteCount ? &notes[0] : nullptr;
    const bool first = n && !n->opened;
    if (n) n->opened = true;
    const int16_t *pcm = n ? n->pcm : nullptr;
    const size_t samples = n ? n->samples : 0;
    xSemaphoreGive(lock);
    if (first) queueOut("opened your note", "eyes", 2);
    if (first && pcm) audio::playVoice(pcm, samples, voiceGain);
  }
  void leave() override { audio::stopVoice(); }

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (shownVersion != noteVersion || now - lastCompose >= 15000) compose(now);
    bg->pushSprite(&f, 0, 0);
    drawLive(f, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (shownVersion != noteVersion || now - lastCompose >= 15000) {
      compose(now);
      renderFull(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    const bool e = eyesA.tick(now), h = hearts.active(now), end = hearts.justEnded(now);
    const bool v = samples && (audio::voicePlaying() || wasPlaying) && now - lastPill >= 50;
    if (!e && !h && !end && !v) return;
    Rect r = EYES;
    if (samples) r.add(pill());
    if (h || end) r.add(hearts.region());
    f.setClipRect(r.x, r.y, r.w, r.h);
    bg->pushSprite(&f, 0, 0);
    f.clearClipRect();
    drawLive(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override {
    eyesA.set(eyes::Face::Love, ui::Hearts::DURATION);
    hearts.start(EX, EY - 10, now);
  }

 private:
  Rect pill() const { return {24, (int)pillY, 192, 46}; }

  void drawLive(LGFX_Sprite &f, uint32_t now) {
    eyesA.tick(now);
    eyesA.draw(f, EX, EY, 16, 22, now);
    if (samples) drawPill(f, now);
    hearts.draw(f, now);
  }

  void drawPill(LGFX_Sprite &f, uint32_t now) {
    lastPill = now;
    const bool playing = audio::voicePlaying();
    wasPlaying = playing;
    const float prog = playing ? audio::voiceProgress() : 0;
    const Rect p = pill();
    f.fillSmoothRoundRect(p.x, p.y, p.w, p.h, p.h / 2, style::rgb565(48, 30, 40));
    const float bx = p.x + 23, by = p.y + p.h / 2.0f;
    f.fillSmoothCircle(style::ri(bx), style::ri(by), 16, style::LOVE);
    if (playing) {
      f.fillRoundRect(style::ri(bx - 6), style::ri(by - 7), 4, 14, 1, style::WARM_WHITE);
      f.fillRoundRect(style::ri(bx + 2), style::ri(by - 7), 4, 14, 1, style::WARM_WHITE);
    } else
      f.fillTriangle(style::ri(bx - 4), style::ri(by - 8), style::ri(bx - 4), style::ri(by + 8), style::ri(bx + 8),
                     style::ri(by), style::WARM_WHITE);
    for (int i = 0; i < BARS; i++) {
      const float x = p.x + 50 + i * 5.6f, hh = 4 + 26 * wave[i];
      const bool done = (i + 0.5f) / BARS <= prog;
      f.fillRoundRect(style::ri(x), style::ri(by - hh / 2), 3, style::ri(hh), 1,
                      done ? style::LOVE_LIGHT : style::rgb565(120, 96, 108));
    }
  }

  void compose(uint32_t now) {
    lastCompose = now;
    xSemaphoreTake(lock, portMAX_DELAY);
    shownVersion = noteVersion;
    const String text = noteCount ? sanitize(notes[0].text) : String();
    const int16_t *pcm = noteCount ? notes[0].pcm : nullptr;
    samples = noteCount ? notes[0].samples : 0;
    const int more = noteCount - 1;
    if (pcm)
      for (int i = 0; i < BARS; i++) {
        const size_t a = samples * i / BARS, b = samples * (i + 1) / BARS;
        int pk = 0;
        for (size_t k = a; k < b; k += 7) pk = max(pk, abs((int)pcm[k]));
        wave[i] = pk / 32767.0f;
      }
    xSemaphoreGive(lock);
    float mx = 0.01f;
    for (float w : wave) mx = max(mx, w);
    for (float &w : wave) w = sqrtf(w / mx);

    bg->fillScreen(TFT_BLACK);
    const style::RGB ww = style::WARM_WHITE_RGB;
    type::draw(*bg, FONT_SMALL, ("from " + from).c_str(), W / 2, 136, style::LOVE_LIGHT_RGB, type::Align::Center, 0.9f);

    String lines[8];
    const float top = 150, bottom = samples ? 228 : 306;
    const GlyphSet *F = &FONT_TITLE;
    float lh = 30;
    int n = text.length() ? wrap(*F, text, 208, lines, 8) : 0;
    if (n * lh > bottom - top) {
      F = &FONT_SMALL;
      lh = 22;
      n = wrap(*F, text, 212, lines, (int)((bottom - top) / lh));
    }
    float y = top + ((bottom - top) - n * lh) / 2 + lh * 0.78f;
    for (int i = 0; i < n; i++, y += lh)
      type::draw(*bg, *F, lines[i].c_str(), W / 2, y, ww, type::Align::Center, 0.95f);
    pillY = n ? 238 : 204;
    if (samples) {
      const uint32_t secs = (samples + RATE / 2) / RATE;
      char d[12];
      snprintf(d, sizeof d, "%lu:%02lu", secs / 60, secs % 60);
      type::draw(*bg, FONT_SMALL, d, W / 2, pillY + 46 + 19, ww, type::Align::Center, 0.55f);
    }
    if (more > 0) {
      char m[16];
      snprintf(m, sizeof m, "+%d more", more);
      type::draw(*bg, FONT_SMALL, m, W - 10, 314, style::LOVE_LIGHT_RGB, type::Align::Right, 0.6f);
    }
  }

  static constexpr float EX = W / 2, EY = 84;
  static constexpr int BARS = 23;
  const Rect EYES{60, 48, 120, 72};
  LGFX_Sprite *bg = nullptr;
  uint32_t shownVersion = 0, lastCompose = 0, lastPill = 0;
  size_t samples = 0;
  float wave[BARS] = {};
  float pillY = 256;
  bool wasPlaying = false;
  ui::Hearts hearts;
};

class RecordPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) {
    bg = new LGFX_Sprite(&lcd);
    bg->setPsram(true);
    bg->setColorDepth(16);
    bg->createSprite(W, H);
  }
  const char *name() const override { return "record"; }
  eyes::Animator eyesA;
  void enter() override { eyesA.set(eyes::Face::Listen); }

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    compose(now);
    bg->pushSprite(&f, 0, 0);
    drawLive(f, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, Rect &dirty) override {
    if (rec != shownState || now - lastCompose >= 15000) {
      if (rec == Rec::Sent) { eyesA.set(eyes::Face::Love, 1500); hearts.start(EX, EY - 10, now); }
      if (rec == Rec::Sending || rec == Rec::Failed) eyesA.set(eyes::Face::Neutral);
      renderFull(f, now);
      dirty.add({0, 0, W, H});
      return;
    }
    if (now - lastLive < 40) return;
    Rect r = EYES;
    r.add(LIVE);
    if (hearts.active(now) || hearts.justEnded(now)) r.add(hearts.region());
    f.setClipRect(r.x, r.y, r.w, r.h);
    bg->pushSprite(&f, 0, 0);
    f.clearClipRect();
    drawLive(f, now);
    dirty.add(r);
  }

 private:
  void compose(uint32_t now) {
    lastCompose = now;
    shownState = rec;
    bg->fillScreen(TFT_BLACK);
    const style::RGB ww = style::WARM_WHITE_RGB;
    const char *what = rec == Rec::Recording ? nullptr
                       : rec == Rec::Sending  ? "sending…"
                       : rec == Rec::Sent     ? "sent"
                                              : "couldn't send";
    type::draw(*bg, FONT_SMALL, ("to " + from).c_str(), W / 2, 200, style::LOVE_LIGHT_RGB, type::Align::Center, 0.9f);
    if (what) type::draw(*bg, FONT_TITLE, what, W / 2, 262, ww, type::Align::Center, 0.9f);
    if (rec == Rec::Sent) style::heart(*bg, W / 2 + type::width(FONT_TITLE, "sent") / 2 + 16, 254, 9, style::LOVE);
  }

  void drawLive(LGFX_Sprite &f, uint32_t now) {
    lastLive = now;
    eyesA.tick(now);
    eyesA.draw(f, EX, EY, 26, 36, now);
    if (rec == Rec::Recording) {
      for (int i = 0; i < LEVELS; i++) {
        const float l = levels[(levelHead + i) % LEVELS];
        const float hh = 4 + 40 * l, x = 30 + i * 7.6f;
        f.fillRoundRect(style::ri(x), style::ri(244 - hh / 2), 4, style::ri(hh), 2, style::LOVE_LIGHT);
      }
      const uint32_t el = (millis() - recStart) / 1000;
      char t[16];
      snprintf(t, sizeof t, "%lu:%02lu", el / 60, el % 60);
      const float pulse = 0.55f + 0.45f * sinf(now * 0.006f);
      const float tw = type::width(FONT_TITLE, t);
      f.fillSmoothCircle(style::ri(W / 2 - tw / 2 - 14), 293, 6,
                         style::rgb565(255 * pulse, 70 * pulse, 90 * pulse));
      type::draw(f, FONT_TITLE, t, W / 2 + 6, 302, style::WARM_WHITE_RGB, type::Align::Center, 0.9f);
    }
    hearts.draw(f, now);
  }

  static constexpr float EX = W / 2, EY = 128;
  const Rect EYES{50, 84, 140, 90};
  const Rect LIVE{20, 216, 200, 96};
  LGFX_Sprite *bg = nullptr;
  Rec shownState = Rec::Idle;
  uint32_t lastCompose = 0, lastLive = 0;
  ui::Hearts hearts;
};

NotePage noteP;
RecordPage recordP;

String randomKey() {
  static const char A[] = "abcdefghijkmnpqrstuvwxyz23456789";
  String k;
  for (int i = 0; i < 16; i++) k += A[esp_random() % (sizeof A - 1)];
  return k;
}

}

void begin(Preferences &p, LGFX_Device &lcd) {
  prefs = &p;
  lock = xSemaphoreCreateMutex();
  key = prefs->getString("lkKey", "");
  if (!key.length()) {
    key = randomKey();
    prefs->putString("lkKey", key);
  }
  from = prefs->getString("lkFrom", "Me");
  app = prefs->getString("lkApp", "");
  since = prefs->getString("lkSince", "");
  recBuf = (uint8_t *)ps_malloc(44 + REC_MAX * 2);
  noteP.begin(lcd);
  recordP.begin(lcd);
  xTaskCreatePinnedToCore(recordTask, "record", 4096, nullptr, 2, &recTask, 0);
  xTaskCreatePinnedToCore(task, "link", 12288, nullptr, 1, nullptr, 0);
}

bool takeArrived() {
  const bool a = arrived;
  arrived = false;
  return a;
}
bool takeHeart() {
  const bool h = heartIn;
  heartIn = false;
  return h;
}
bool hasNote() { return noteCount > 0; }

void dismiss() {
  audio::stopVoice();
  xSemaphoreTake(lock, portMAX_DELAY);
  if (noteCount) {
    freeNote(notes[0]);
    for (int i = 1; i < noteCount; i++) notes[i - 1] = notes[i];
    notes[--noteCount] = Note();
    noteVersion++;
  }
  xSemaphoreGive(lock);
  if (noteCount) noteP.enter();
}

void replay() {
  xSemaphoreTake(lock, portMAX_DELAY);
  const int16_t *pcm = noteCount ? notes[0].pcm : nullptr;
  const size_t n = noteCount ? notes[0].samples : 0;
  xSemaphoreGive(lock);
  if (pcm) audio::playVoice(pcm, n, voiceGain);
}

void sendHeart() {
  static uint32_t last = 0;
  if (last && millis() - last < 20000) return;
  last = millis();
  queueOut("sent you a heart", "heart", 3);
}
ui::Page &notePage() { return noteP; }

void startRecording() {
  if (rec != Rec::Idle || !recBuf) return;
  audio::stopVoice();
  recStop = recSend = false;
  recStart = millis();
  rec = Rec::Recording;
  recordP.enter();
  xTaskNotifyGive(recTask);
}
void stopRecording(bool send) {
  if (rec == Rec::Recording) {
    recSend = send;
    recStop = true;
  } else if (rec == Rec::Sent || rec == Rec::Failed) rec = Rec::Idle;
}
bool recording() {
  if ((rec == Rec::Sent && millis() - recDoneAt > 1600) || (rec == Rec::Failed && millis() - recDoneAt > 2500))
    rec = Rec::Idle;
  if (rec == Rec::Recording && millis() - recStart > REC_MAX_MS) stopRecording(true);
  return rec != Rec::Idle;
}
ui::Page &recordPage() { return recordP; }

void setVoiceGain(float g) { voiceGain = g; }

String appUrl() { return app; }

void printStatus() {
  Serial.printf("link key   %s\n", key.c_str());
  Serial.printf("  phone -> Bubo   ntfy.sh/%s\n", topicIn().c_str());
  Serial.printf("  Bubo -> phone   ntfy.sh/%s   (subscribe in the ntfy app)\n", topicOut().c_str());
  Serial.printf("  from \"%s\"  notes waiting %d  last id %s\n", from.c_str(), noteCount, since.c_str());
  if (app.length()) Serial.printf("  pair the app:   %s#k=%s\n", app.c_str(), key.c_str());
  else Serial.println("  app url not set (chat app https://...)");
}
void newKey() {
  key = randomKey();
  since = "";
  prefs->putString("lkKey", key);
  prefs->remove("lkSince");
  printStatus();
}
void setFrom(const String &n) {
  from = n;
  prefs->putString("lkFrom", from);
  noteVersion++;
}
void setAppUrl(const String &u) {
  app = u;
  while (app.endsWith("/")) app.remove(app.length() - 1);
  prefs->putString("lkApp", app);
}

void fakeNote(const String &text, bool withVoice) {
  Note n;
  n.id = "local";
  n.text = text;
  if (withVoice) {
    const size_t N = RATE * 4;
    n.raw = (uint8_t *)ps_malloc(N * 2);
    int16_t *s = (int16_t *)n.raw;
    const float notesHz[] = {330, 392, 440, 392, 523, 440};
    for (size_t i = 0; i < N; i++) {
      const float t = (float)i / RATE, f = notesHz[(int)(t / 0.66f) % 6];
      const float env = 0.5f + 0.5f * sinf(t * 7.0f);
      s[i] = (int16_t)(9000 * env * (sinf(2 * M_PI * f * t) + 0.3f * sinf(4 * M_PI * f * t)));
    }
    n.pcm = s;
    n.samples = N;
  }
  xSemaphoreTake(lock, portMAX_DELAY);
  if (noteCount < MAX_NOTES) {
    notes[noteCount++] = n;
    if (noteCount == 1) noteVersion++;
  } else freeNote(n);
  xSemaphoreGive(lock);
  arrived = true;
}

}
