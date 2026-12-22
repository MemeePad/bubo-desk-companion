#include "chat.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/base64.h>
#include <sys/time.h>

#include "audio.h"
#include "daytime.h"
#include "eyes.h"
#include "glyphs.h"
#include "ota.h"
#include "style.h"
#include "type.h"
#include "push.h"
#include "vault.h"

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
String from, app, since;
vault::Link link_;
volatile float voiceGain = 0.8f;
WiFiClientSecure dbTls, tls;
HTTPClient dbHttp;
String idToken;
uint32_t tokenUntil = 0, loginAfter = 0;
volatile bool testWanted = false, relink = false;
String newCode;

struct Note {
  String id, text, who;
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
uint8_t *recRaw = nullptr;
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

bool login() {
  if (idToken.length() && (int32_t)(tokenUntil - millis()) > 0) return true;
  if ((int32_t)(millis() - loginAfter) < 0) return false;
  loginAfter = millis() + 20000;
  HTTPClient http;
  if (!http.begin(tls, "https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=" + link_.api)) return false;
  http.addHeader("Content-Type", "application/json");
  JsonDocument q;
  q["email"] = link_.email;
  q["password"] = link_.pass;
  q["returnSecureToken"] = true;
  String body;
  serializeJson(q, body);
  const int code = http.POST(body);
  JsonDocument doc;
  if (code == 200) deserializeJson(doc, http.getString());
  http.end();
  tls.stop();
  idToken = doc["idToken"] | "";
  tokenUntil = millis() + 50 * 60 * 1000UL;
  if (!idToken.length()) Serial.printf("chat: login failed (%d)\n", code);
  return idToken.length() > 0;
}

bool dbBegin(const String &path, const String &query) {
  if (!login()) return false;
  dbHttp.setReuse(true);
  dbHttp.setTimeout(20000);
  return dbHttp.begin(dbTls, link_.db + path + ".json?auth=" + idToken + query);
}
void dbResult(int code) {
  if (code == 401 || code == 403) idToken = "";
  if (code < 0) dbTls.stop();
}
bool dbPut(const String &path, uint8_t *body, size_t n) {
  if (!dbBegin(path, "&print=silent")) return false;
  dbHttp.addHeader("Content-Type", "application/json");
  const int code = dbHttp.sendRequest("PUT", body, n);
  dbHttp.end();
  dbResult(code);
  if (code != 200 && code != 204) Serial.printf("chat: send failed (%d)\n", code);
  return code == 200 || code == 204;
}

String newId() {
  static const char A[] = "abcdefghijkmnpqrstuvwxyz23456789";
  static int64_t last = 0;
  timeval tv;
  gettimeofday(&tv, nullptr);
  if (tv.tv_sec < 1700000000) return "";
  last = max(last + 1, (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000);
  char id[21];
  snprintf(id, sizeof id, "%013lld-", (long long)last);
  for (int i = 14; i < 20; i++) id[i] = A[esp_random() % (sizeof A - 1)];
  id[20] = 0;
  return id;
}

int pingsLeft = 0;
push::Target phone;
volatile bool phoneWanted = true;
bool phoneTest = false;
uint32_t pingAt = 0;
void pingSoon() { pingsLeft = 5; pingAt = millis(); }
bool ping() {
  if (phoneWanted) return false;
  if (!phone.ok) return true;
  dbHttp.end();
  dbTls.stop();
  const push::Result r = push::send(tls, phone, app.length() ? app : link_.db);
  if (r == push::Result::Gone) phone.ok = false;
  return r != push::Result::Failed;
}

bool sendSealed(const String &id, JsonDocument &m) {
  String plain;
  serializeJson(m, plain);
  const String b64 = vault::seal(link_, "out/" + id, plain);
  if (!b64.length()) return false;
  String body = "\"" + b64 + "\"";
  return dbPut("/m/out/" + id, (uint8_t *)body.begin(), body.length());
}

bool publishText(const OutMsg &m) {
  const String id = newId();
  if (!id.length()) return false;
  JsonDocument doc;
  doc["k"] = m.tags;
  if (m.body.length()) doc["x"] = m.body;
  const bool ok = sendSealed(id, doc);
  if (ok && m.prio >= 3) pingSoon();
  return ok;
}

bool uploadVoice() {
  const String id = newId();
  if (!id.length()) return false;
  const size_t n = 44 + recLen * 2, raw = vault::IV + n + vault::TAG, cap = (raw + 2) / 3 * 4 + 3;
  uint8_t *body = (uint8_t *)ps_malloc(cap);
  if (!body) return false;
  vault::sealRaw(link_, "voice-out/" + id, recRaw, n);
  size_t o = 0;
  body[0] = '"';
  bool ok = !mbedtls_base64_encode(body + 1, cap - 1, &o, recRaw, raw);
  body[1 + o] = '"';
  ok = ok && dbPut("/v/" + id, body, o + 2);
  free(body);
  if (ok) {
    JsonDocument doc;
    doc["k"] = "voice";
    doc["s"] = (recLen + RATE / 2) / RATE;
    doc["z"] = n;
    ok = sendSealed(id, doc);
  }
  if (ok) pingSoon();
  Serial.printf("chat: voice %u bytes %s\n", (unsigned)n, ok ? "sent" : "FAILED");
  return ok;
}

class B64Sink : public Stream {
 public:
  B64Sink(uint8_t *d, size_t c) : dst(d), cap(c) {}
  uint8_t *dst;
  size_t cap, len = 0;
  size_t write(uint8_t ch) override {
    int v;
    if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
    else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
    else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
    else if (ch == '+') v = 62;
    else if (ch == '/') v = 63;
    else return 1;
    acc = acc << 6 | v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (len < cap) dst[len] = acc >> bits & 0xFF;
      len++;
    }
    return 1;
  }
  size_t write(const uint8_t *b, size_t n) override {
    for (size_t i = 0; i < n; i++) write(b[i]);
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

 private:
  uint32_t acc = 0;
  int bits = 0;
};

bool readWav(uint8_t *raw, uint8_t *buf, size_t got, Note &n) {
  size_t p = 12;
  bool fmtOk = false;
  while (p + 8 <= got) {
    const uint32_t sz = buf[p + 4] | buf[p + 5] << 8 | buf[p + 6] << 16 | buf[p + 7] << 24;
    if (!memcmp(buf + p, "fmt ", 4) && p + 24 <= got)
      fmtOk = (buf[p + 8] | buf[p + 9] << 8) == 1 && (buf[p + 10] | buf[p + 11] << 8) == 1 &&
              (buf[p + 22] | buf[p + 23] << 8) == 16;
    if (!memcmp(buf + p, "data", 4)) {
      if (!fmtOk) break;
      size_t off = p + 8;
      if ((uintptr_t)(buf + off) & 1) { memmove(buf + off - 1, buf + off, got - off); off--; got--; }
      n.raw = raw;
      n.pcm = (const int16_t *)(buf + off);
      n.samples = min<size_t>(sz, got - off) / 2;
      return true;
    }
    if (sz > got) break;
    p += 8 + sz + (sz & 1);
  }
  Serial.println("chat: voice note is not 16-bit mono WAV");
  return false;
}

bool downloadVoice(const String &id, size_t n, Note &note) {
  if (n <= 44 || n > MAX_WAV) return false;
  const size_t raw = vault::IV + n + vault::TAG;
  uint8_t *buf = (uint8_t *)ps_malloc(raw);
  if (!buf) return false;
  for (int attempt = 0; attempt < 3; attempt++) {
    if (!dbBegin("/v/" + id, "")) { vTaskDelay(pdMS_TO_TICKS(1500)); continue; }
    const int code = dbHttp.GET();
    B64Sink sink(buf, raw);
    if (code == 200) dbHttp.writeToStream(&sink);
    dbHttp.end();
    dbResult(code);
    if (sink.len == raw && vault::openRaw(link_, "voice-in/" + id, buf, n)) {
      if (readWav(buf, buf + vault::IV, n, note)) return true;
      break;
    }
    Serial.printf("chat: voice download %d (%u of %u bytes)\n", code, (unsigned)sink.len, (unsigned)raw);
    dbTls.stop();
  }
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

void addNote(Note &n) {
  xSemaphoreTake(lock, portMAX_DELAY);
  if (noteCount == MAX_NOTES) {
    freeNote(notes[0]);
    for (int i = 1; i < MAX_NOTES; i++) notes[i - 1] = notes[i];
    notes[MAX_NOTES - 1] = Note();
    noteCount--;
    noteVersion++;
  }
  notes[noteCount++] = n;
  if (noteCount == 1) noteVersion++;
  xSemaphoreGive(lock);
  arrived = true;
}

void loadPhone() {
  if (!dbBegin("/v/push", "")) return;
  const int code = dbHttp.GET();
  const String body = code == 200 ? dbHttp.getString() : String();
  dbHttp.end();
  dbResult(code);
  if (code != 200) return;
  phoneWanted = false;
  phone.ok = false;
  String plain;
  const int end = body.lastIndexOf('"');
  if (body.startsWith("\"") && end > 0 && vault::open(link_, "push", body.substring(1, end).c_str(), plain))
    push::parse(plain, phone);
  Serial.printf("chat: app notifications %s\n", phone.ok ? "on" : "not set up");
  if (phone.ok && phoneTest) pingSoon();
  phoneTest = false;
}

void handleMessage(const String &id, const char *b64) {
  String plain;
  JsonDocument m;
  if (id.length() != 20 || !vault::open(link_, "in/" + id, b64, plain) || deserializeJson(m, plain)) {
    Serial.println("chat: a message that wasn't locked with our key, ignored");
    return;
  }
  const String kind = m["k"] | "";
  if (kind == "push") {
    phoneWanted = phoneTest = true;
    return;
  }
  Note n;
  n.id = id;
  n.text = m["x"] | "";
  n.who = m["n"] | "";
  if (n.who.length() && n.who != from) {
    xSemaphoreTake(lock, portMAX_DELAY);
    from = n.who;
    noteVersion++;
    xSemaphoreGive(lock);
    prefs->putString("lkFrom", from);
  }
  if (kind == "heart" || (kind == "text" && onlyHearts(n.text))) {
    heartIn = true;
    return;
  }
  if (kind == "voice") {
    if (!downloadVoice(id, m["z"] | 0, n)) n.text = "(a voice note that didn't arrive)";
  } else if (kind != "text") return;
  addNote(n);
  Serial.printf("chat: note (%u chars, %u samples)\n", n.text.length(), (unsigned)n.samples);
}

int poll() {
  const String from_ = since.length() ? since + "~" : String("0");
  if (!dbBegin("/m/in", "&orderBy=%22%24key%22&limitToFirst=5&startAt=%22" + from_ + "%22")) return -1;
  const int code = dbHttp.GET();
  const String body = code == 200 ? dbHttp.getString() : String();
  dbHttp.end();
  dbResult(code);
  if (code != 200) {
    Serial.printf("chat: check failed (%d)\n", code);
    return code;
  }
  JsonDocument doc;
  if (deserializeJson(doc, body) || !doc.is<JsonObject>()) return code;
  for (;;) {
    String next;
    for (JsonPair kv : doc.as<JsonObject>())
      if (String(kv.key().c_str()) > since && (!next.length() || next > kv.key().c_str())) next = kv.key().c_str();
    if (!next.length()) break;
    handleMessage(next, doc[next] | "");
    since = next;
    prefs->putString("vtSince", since);
  }
  return code;
}

void selfTest() {
  bool ok = vault::selfTest();
  const int db = link_.ok ? poll() : 0;
  if (link_.ok && phoneWanted) loadPhone();
  Serial.printf("selftest: chat %s\n", !link_.ok ? "NOT PAIRED" : db == 200 ? "OK" : "FAIL");
  dbTls.stop();
  if (link_.ok) Serial.printf("selftest: notifications %s\n", !phoneWanted && !phone.ok ? "off" : ping() ? "OK" : "FAIL");
  ota::check(app);
  Serial.printf("selftest: done, free %u KB, lowest %u KB\n", (unsigned)(ESP.getFreeHeap() >> 10),
                (unsigned)(ESP.getMinFreeHeap() >> 10));
  (void)ok;
}

void task(void *) {
  tls.useBuiltinCACertBundle();
  dbTls.useBuiltinCACertBundle();
  uint32_t lastPoll = 0;
  for (;;) {
    const bool online = WiFi.status() == WL_CONNECTED;
    ota::watch(online);
    if (relink) {
      relink = false;
      dbTls.stop();
      idToken = "";
      loginAfter = millis();
      since = "";
      prefs->remove("vtSince");
      phone.ok = false;
      phoneWanted = true;
      if (newCode.length()) {
        if (vault::pair(*prefs, newCode, link_)) Serial.println("chat: paired");
        else Serial.println("chat: that code is not complete");
      } else {
        vault::forget(*prefs, link_);
        Serial.println("chat: unpaired");
      }
      newCode = "";
    }
    if (testWanted) {
      testWanted = false;
      selfTest();
    }
    if (online && ota::due() && rec == Rec::Idle) {
      dbTls.stop();
      ota::run(app);
    }
    if (online && link_.ok) {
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
        static int tries = 0;
        if (publishText(m) || ++tries >= 5) {
          tries = 0;
          xSemaphoreTake(lock, portMAX_DELAY);
          for (int i = 1; i < outCount; i++) outbox[i - 1] = outbox[i];
          outCount--;
          xSemaphoreGive(lock);
        } else vTaskDelay(pdMS_TO_TICKS(1500));
      }
      if (pingsLeft && (int32_t)(millis() - pingAt) >= 0) {
        pingsLeft = ping() ? 0 : pingsLeft - 1;
        pingAt = millis() + 5000;
      }
      if (millis() - lastPoll >= POLL_MS && rec != Rec::Recording) {
        lastPoll = millis();
        poll();
        if (phoneWanted) loadPhone();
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
    if (first) queueOut("", "seen", 2);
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
    const String who = noteCount && notes[0].who.length() ? sanitize(notes[0].who) : from;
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
    type::draw(*bg, FONT_SMALL, type::fit(FONT_SMALL, "from " + who, 210).c_str(), W / 2, 136, style::LOVE_LIGHT_RGB, type::Align::Center, 0.9f);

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
    xSemaphoreTake(lock, portMAX_DELAY);
    const String to = from;
    xSemaphoreGive(lock);
    type::draw(*bg, FONT_SMALL, ("to " + to).c_str(), W / 2, 200, style::LOVE_LIGHT_RGB, type::Align::Center, 0.9f);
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

}

void begin(Preferences &p, LGFX_Device &lcd) {
  prefs = &p;
  lock = xSemaphoreCreateMutex();
  prefs->remove("lkKey");
  prefs->remove("lkSince");
  vault::load(*prefs, link_);
  from = prefs->getString("lkFrom", "Me");
  app = prefs->getString("lkApp", "");
  since = prefs->getString("vtSince", "");
  recRaw = (uint8_t *)ps_malloc(vault::IV + 44 + REC_MAX * 2 + vault::TAG);
  if (recRaw) recBuf = recRaw + vault::IV;
  noteP.begin(lcd);
  recordP.begin(lcd);
  xTaskCreatePinnedToCore(recordTask, "record", 4096, nullptr, 2, &recTask, 0);
  xTaskCreatePinnedToCore(task, "link", 16384, nullptr, 1, nullptr, 0);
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
  queueOut("", "heart", 3);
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
  Serial.printf("chat: %s, from \"%s\", notes waiting %d\n", link_.ok ? "paired" : "not paired (pair bubo1....)",
                from.c_str(), noteCount);
  Serial.printf("app: %s\n", app.length() ? app.c_str() : "not set (chat app https://...)");
}
void pair(const String &code) {
  newCode = code;
  relink = true;
}
void selfTestSoon() { testWanted = true; }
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

void fakeNote(const String &text, bool withVoice, const String &who) {
  Note n;
  n.id = "local";
  n.who = who;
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
