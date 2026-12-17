#include "spotify.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "daytime.h"
#include "type.h"

namespace spotify {
namespace {

Preferences *prefs = nullptr;
SemaphoreHandle_t lock = nullptr;
String clientId, refreshTok, accessTok;
uint32_t accessUntil = 0;

Now cur;
String trackId, artUrl;
volatile bool started = false;
volatile int cmd = 0;
volatile bool pollSoon = false;
volatile bool demoOn = false;

uint8_t *art = nullptr;
size_t artLen = 0;
uint32_t artVersion = 0;
style::RGB artCol{255, 150, 70}, artCol2{255, 150, 70};

WiFiClientSecure tls;

bool refreshAccess() {
  if (!clientId.length() || !refreshTok.length()) return false;
  HTTPClient http;
  if (!http.begin(tls, "https://accounts.spotify.com/api/token")) return false;
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  const String body = "grant_type=refresh_token&refresh_token=" + refreshTok + "&client_id=" + clientId;
  const int code = http.POST(body);
  if (code != 200) {
    Serial.printf("spotify: token refresh failed (%d)\n", code);
    http.end();
    return false;
  }
  JsonDocument doc;
  deserializeJson(doc, http.getString());
  http.end();
  accessTok = doc["access_token"] | "";
  accessUntil = millis() + ((uint32_t)(doc["expires_in"] | 3600) - 60) * 1000;
  const char *nr = doc["refresh_token"] | "";
  if (*nr && refreshTok != nr) {
    refreshTok = nr;
    prefs->putString("spRefresh", refreshTok);
  }
  return accessTok.length() > 0;
}

bool ensureAccess() { return (accessTok.length() && (int32_t)(accessUntil - millis()) > 0) || refreshAccess(); }

int api(const char *method, const String &path, String *body = nullptr) {
  for (int attempt = 0; attempt < 2; attempt++) {
    if (!ensureAccess()) return -1;
    HTTPClient http;
    http.setTimeout(6000);
    if (!http.begin(tls, "https://api.spotify.com/v1" + path)) return -1;
    http.addHeader("Authorization", "Bearer " + accessTok);
    int code;
    if (!strcmp(method, "GET")) code = http.GET();
    else {
      http.addHeader("Content-Length", "0");
      code = http.sendRequest(method, (uint8_t *)nullptr, 0);
    }
    if (code == 401) { accessTok = ""; http.end(); continue; }
    if (body && code == 200) *body = http.getString();
    http.end();
    return code;
  }
  return 401;
}

void downloadArt(const String &url) {
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(tls, url)) return;
  if (http.GET() != 200) { http.end(); return; }
  const int len = http.getSize();
  if (len <= 0 || len > 400000) { http.end(); return; }
  uint8_t *buf = (uint8_t *)ps_malloc(len);
  if (!buf) { http.end(); return; }
  WiFiClient *s = http.getStreamPtr();
  int got = 0;
  const uint32_t until = millis() + 8000;
  while (got < len && millis() < until) {
    const int n = s->readBytes(buf + got, len - got);
    if (n <= 0) vTaskDelay(1);
    got += max(0, n);
  }
  http.end();
  if (got != len) { free(buf); return; }
  xSemaphoreTake(lock, portMAX_DELAY);
  free(art);
  art = buf;
  artLen = len;
  artVersion++;
  xSemaphoreGive(lock);
}

void poll() {
  String body;
  const int code = api("GET", "/me/player/currently-playing?market=from_token", &body);
  if (code == 204 || (code >= 400 && code != 429)) {
    xSemaphoreTake(lock, portMAX_DELAY);
    cur.active = false;
    cur.playing = false;
    xSemaphoreGive(lock);
    if (code >= 400) Serial.printf("spotify: http %d\n", code);
    return;
  }
  if (code != 200) return;

  JsonDocument filter;
  filter["is_playing"] = true;
  filter["progress_ms"] = true;
  filter["item"]["id"] = true;
  filter["item"]["name"] = true;
  filter["item"]["duration_ms"] = true;
  filter["item"]["artists"][0]["name"] = true;
  filter["item"]["album"]["images"][0]["url"] = true;
  filter["item"]["album"]["images"][0]["width"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return;

  const bool playing = doc["is_playing"] | false;
  const String id = doc["item"]["id"] | "";
  String artist;
  for (JsonVariant a : doc["item"]["artists"].as<JsonArray>()) {
    if (artist.length()) artist += ", ";
    artist += (const char *)(a["name"] | "");
  }
  String url;
  int best = 100000;
  for (JsonVariant im : doc["item"]["album"]["images"].as<JsonArray>()) {
    const int w = im["width"] | 0;
    if (abs(w - 300) < best) { best = abs(w - 300); url = (const char *)(im["url"] | ""); }
  }

  xSemaphoreTake(lock, portMAX_DELAY);
  const bool wasPlaying = cur.playing && cur.active;
  const bool newTrack = id != trackId;
  cur.active = id.length() > 0;
  cur.playing = playing;
  cur.title = (const char *)(doc["item"]["name"] | "");
  cur.artist = artist;
  cur.progressMs = doc["progress_ms"] | 0;
  cur.durationMs = doc["item"]["duration_ms"] | 0;
  cur.sampledAt = millis();
  if (newTrack) { trackId = id; cur.trackVersion++; }
  if (playing && (!wasPlaying || newTrack)) started = true;
  const bool needArt = url.length() && url != artUrl;
  if (needArt) artUrl = url;
  xSemaphoreGive(lock);
  if (needArt) downloadArt(url);
}

void doCommand(int c) {
  int code = 0;
  if (c == 1) {
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool playing = cur.playing;
    cur.playing = !playing;
    if (playing) { cur.progressMs += millis() - cur.sampledAt; }
    cur.sampledAt = millis();
    xSemaphoreGive(lock);
    code = api("PUT", playing ? "/me/player/pause" : "/me/player/play");
  } else if (c == 2) code = api("POST", "/me/player/next");
  else if (c == 3) code = api("POST", "/me/player/previous");
  if (code == 403) Serial.println("spotify: control refused (Premium needed?)");
  else if (code >= 400 || code < 0) Serial.printf("spotify: command failed (%d)\n", code);
}

void task(void *) {
  tls.useBuiltinCACertBundle();
  uint32_t next = 0;
  for (;;) {
    if (demoOn) {
      const int c = cmd;
      if (c) {
        cmd = 0;
        xSemaphoreTake(lock, portMAX_DELAY);
        if (c == 1) { cur.progressMs += cur.playing ? millis() - cur.sampledAt : 0; cur.playing = !cur.playing; }
        else { cur.progressMs = 0; cur.trackVersion++; cur.title = c == 2 ? "Next Song" : "Golden Hour"; }
        cur.sampledAt = millis();
        xSemaphoreGive(lock);
      }
    } else if (WiFi.status() == WL_CONNECTED && clientId.length() && refreshTok.length()) {
      const int c = cmd;
      if (c) {
        cmd = 0;
        doCommand(c);
        next = millis() + 400;
      }
      if (pollSoon || (int32_t)(millis() - next) >= 0) {
        pollSoon = false;
        poll();
        next = millis() + (cur.playing ? 2500 : 6000);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

class SpotifyPage : public ui::Page {
 public:
  void begin(LGFX_Device &lcd) {
    bg = new LGFX_Sprite(&lcd);
    bg->setPsram(true);
    bg->setColorDepth(16);
    bg->createSprite(ui::W, ui::H);
    bg->fillScreen(TFT_BLACK);
  }
  const char *name() const override { return "spotify"; }

  void renderFull(LGFX_Sprite &f, uint32_t now) override {
    if (needCompose(now)) compose(now);
    bg->pushSprite(&f, 0, 0);
    drawProgress(f, now);
  }
  void update(LGFX_Sprite &f, uint32_t now, ui::Rect &dirty) override {
    if (needCompose(now)) {
      compose(now);
      renderFull(f, now);
      hearts.draw(f, now);
      dirty.add({0, 0, ui::W, ui::H});
      return;
    }
    const bool prog = now - lastProg >= 250, h = hearts.active(now), end = hearts.justEnded(now);
    if (!prog && !h && !end) return;
    ui::Rect r;
    if (prog) r.add(BAR);
    if (h || end) r.add(hearts.region());
    f.setClipRect(r.x, r.y, r.w, r.h);
    bg->pushSprite(&f, 0, 0);
    f.clearClipRect();
    drawProgress(f, now);
    hearts.draw(f, now);
    dirty.add(r);
  }
  void love(uint32_t now) override { hearts.start(ui::W / 2, COVER_Y + COVER / 2, now); }

 private:
  bool needCompose(uint32_t now) {
    Now n;
    spotify::now(n);
    char hm[5];
    daytime::hhmm(hm);
    return n.trackVersion != shownTrack || artVersion != shownArt || n.playing != shownPlaying ||
           strncmp(hm, shownTime, 4) != 0 || now - lastCompose >= 15000;
  }

  void compose(uint32_t now) {
    Now n;
    spotify::now(n);
    shownTrack = n.trackVersion;
    shownPlaying = n.playing;
    daytime::hhmm(shownTime);
    lastCompose = now;
    const int ds = daytime::daySec();
    bg->fillScreen(TFT_BLACK);
    ui::drawSmallTime(*bg, ds);

    xSemaphoreTake(lock, portMAX_DELAY);
    shownArt = artVersion;
    bool drawn = false;
    if (art && artLen) {
      drawn = bg->drawJpg(art, artLen, COVER_X, COVER_Y, COVER, COVER, 0, 0, COVER / 300.0f, COVER / 300.0f);
    }
    xSemaphoreGive(lock);
    if (!drawn && demoOn) { demoCover(); drawn = true; }
    if (!drawn) bg->fillRoundRect(COVER_X, COVER_Y, COVER, COVER, 14, style::rgb565(28, 28, 36));
    else { measureColour(); roundCorners(); }
    if (!n.playing) pausedLook();

    const style::RGB ww = style::WARM_WHITE_RGB;
    const String t = type::fit(FONT_TITLE, n.title, ui::W - 24);
    const String a = type::fit(FONT_SMALL, n.artist, ui::W - 24);
    type::draw(*bg, FONT_TITLE, t.c_str(), ui::W / 2, 262, ww, type::Align::Center, n.playing ? 0.95f : 0.6f);
    type::draw(*bg, FONT_SMALL, a.c_str(), ui::W / 2, 282, ww, type::Align::Center, n.playing ? 0.6f : 0.4f);
  }

  void drawProgress(LGFX_Sprite &f, uint32_t now) {
    lastProg = now;
    Now n;
    spotify::now(n);
    uint32_t pos = n.progressMs + (n.playing ? now - n.sampledAt : 0);
    if (n.durationMs) pos = min(pos, n.durationMs);
    const float frac = n.durationMs ? (float)pos / n.durationMs : 0;
    const style::RGB c = artCol;
    const float k = n.playing ? 1 : 0.5f;
    f.fillSmoothRoundRect(BAR_X, BAR_Y, BAR_W, 5, 2, style::rgb565(44, 44, 54));
    const int w = max(5, (int)lroundf(BAR_W * frac));
    f.fillSmoothRoundRect(BAR_X, BAR_Y, w, 5, 2, style::rgb565(c.r * k, c.g * k, c.b * k));
    char a[8], b[8];
    snprintf(a, sizeof a, "%lu:%02lu", (unsigned long)(pos / 60000), (unsigned long)(pos / 1000 % 60));
    snprintf(b, sizeof b, "%lu:%02lu", (unsigned long)(n.durationMs / 60000), (unsigned long)(n.durationMs / 1000 % 60));
    type::draw(f, FONT_SMALL, a, BAR_X, 316, style::WARM_WHITE_RGB, type::Align::Left, 0.5f);
    type::draw(f, FONT_SMALL, b, BAR_X + BAR_W, 316, style::WARM_WHITE_RGB, type::Align::Right, 0.5f);
  }

  void measureColour() {
    constexpr int BINS = 12;
    float sum[BINS][3] = {}, wt[BINS] = {};
    float total = 0;
    for (int y = COVER_Y + 4; y < COVER_Y + COVER - 4; y += 6)
      for (int x = COVER_X + 4; x < COVER_X + COVER - 4; x += 6) {
        const uint16_t p = bg->readPixel(x, y);
        const float r = ((p >> 11) & 0x1F) * 8.2f, g = ((p >> 5) & 0x3F) * 4.05f, b = (p & 0x1F) * 8.2f;
        const float mx = max(r, max(g, b)), mn = min(r, min(g, b)), d = mx - mn;
        if (mx < 40 || d < 25) continue;
        float h = mx == r ? fmodf((g - b) / d + 6, 6) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
        const int bin = (int)(h / 6 * BINS) % BINS;
        const float w = (d / 255.0f) * (mx / 255.0f);
        sum[bin][0] += r * w; sum[bin][1] += g * w; sum[bin][2] += b * w;
        wt[bin] += w;
        total += w;
      }
    auto colourOf = [&](int i) {
      const float m = max(sum[i][0], max(sum[i][1], sum[i][2]));
      return style::RGB{(uint8_t)(sum[i][0] / m * 255), (uint8_t)(sum[i][1] / m * 255), (uint8_t)(sum[i][2] / m * 255)};
    };
    if (total < 3) {
      artCol = artCol2 = {255, 200, 150};
      return;
    }
    int a = 0;
    for (int i = 1; i < BINS; i++) if (wt[i] > wt[a]) a = i;
    int b = -1;
    for (int i = 0; i < BINS; i++) {
      const int dist = min(abs(i - a), BINS - abs(i - a));
      if (dist >= 2 && wt[i] >= 0.25f * wt[a] && (b < 0 || wt[i] > wt[b])) b = i;
    }
    artCol = colourOf(a);
    artCol2 = b >= 0 ? colourOf(b) : artCol;
  }

  void roundCorners() {
    constexpr int R = 14;
    for (int cy = 0; cy < 2; cy++)
      for (int cx = 0; cx < 2; cx++)
        for (int y = 0; y < R; y++)
          for (int x = 0; x < R; x++) {
            const float dx = R - x - 0.5f, dy = R - y - 0.5f;
            const float cov = style::clamp01(R - sqrtf(dx * dx + dy * dy) + 0.5f);
            if (cov >= 1) continue;
            const int px = cx ? COVER_X + COVER - 1 - x : COVER_X + x;
            const int py = cy ? COVER_Y + COVER - 1 - y : COVER_Y + y;
            const uint16_t p = bg->readPixel(px, py);
            const uint8_t r = ((p >> 11) & 0x1F) * 8 * cov, g = ((p >> 5) & 0x3F) * 4 * cov, b = (p & 0x1F) * 8 * cov;
            bg->drawPixel(px, py, style::rgb565(r, g, b));
          }
  }

  void demoCover() {
    for (int y = 0; y < COVER; y++) {
      const float t = (float)y / COVER;
      const uint16_t col = style::rgb565(style::lerp(255, 120, t), style::lerp(150, 60, t), style::lerp(80, 160, t));
      bg->drawFastHLine(COVER_X, COVER_Y + y, COVER, col);
    }
    bg->fillSmoothCircle(COVER_X + COVER / 2, COVER_Y + COVER * 0.62f, 46, style::rgb565(255, 214, 120));
    for (int i = 0; i < 4; i++)
      bg->fillRect(COVER_X, COVER_Y + COVER * 0.62f + 8 + i * 12, COVER, 5, style::rgb565(150 - i * 10, 70, 160));
  }

  void pausedLook() {
    for (int y = COVER_Y; y < COVER_Y + COVER; y++)
      for (int x = COVER_X; x < COVER_X + COVER; x++) {
        const uint16_t p = bg->readPixel(x, y);
        bg->drawPixel(x, y, style::rgb565(((p >> 11) & 0x1F) * 4, ((p >> 5) & 0x3F) * 2, (p & 0x1F) * 4));
      }
    const int cx = COVER_X + COVER / 2, cy = COVER_Y + COVER / 2;
    bg->fillSmoothRoundRect(cx - 18, cy - 22, 12, 44, 6, style::WARM_WHITE);
    bg->fillSmoothRoundRect(cx + 6, cy - 22, 12, 44, 6, style::WARM_WHITE);
  }

  static constexpr int COVER = 176, COVER_X = (ui::W - COVER) / 2, COVER_Y = 60;
  static constexpr int BAR_X = 24, BAR_Y = 292, BAR_W = ui::W - 48;
  const ui::Rect BAR{0, 286, ui::W, 34};
  LGFX_Sprite *bg = nullptr;
  uint32_t shownTrack = UINT32_MAX, shownArt = UINT32_MAX, lastCompose = 0, lastProg = 0;
  bool shownPlaying = false;
  char shownTime[5] = "";
  ui::Hearts hearts;
};

SpotifyPage pageObj;

}

void begin(Preferences &p, LGFX_Device &lcd) {
  prefs = &p;
  clientId = p.getString("spClient", "");
  refreshTok = p.getString("spRefresh", "");
  lock = xSemaphoreCreateMutex();
  pageObj.begin(lcd);
  xTaskCreatePinnedToCore(task, "spotify", 12288, nullptr, 1, nullptr, 0);
}

bool exchangeCode(const String &id, const String &code, const String &verifier, const String &redirect, String &err) {
  WiFiClientSecure t;
  t.useBuiltinCACertBundle();
  HTTPClient http;
  if (!http.begin(t, "https://accounts.spotify.com/api/token")) { err = "no connection"; return false; }
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  auto enc = [](const String &s) {
    String o;
    for (char ch : s) {
      if (isalnum((uint8_t)ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') o += ch;
      else { char hx[4]; snprintf(hx, sizeof hx, "%%%02X", (uint8_t)ch); o += hx; }
    }
    return o;
  };
  const int st = http.POST("grant_type=authorization_code&code=" + enc(code) + "&redirect_uri=" + enc(redirect) +
                           "&client_id=" + enc(id) + "&code_verifier=" + enc(verifier));
  const String body = http.getString();
  http.end();
  JsonDocument doc;
  deserializeJson(doc, body);
  const char *rt = doc["refresh_token"] | "";
  if (st != 200 || !*rt) {
    err = String("Spotify said ") + st + ": " + (const char *)(doc["error_description"] | doc["error"] | "?");
    return false;
  }
  setAuth(id, rt);
  Serial.println("spotify: connected from the phone");
  return true;
}

bool configured() { return demoOn || (clientId.length() && refreshTok.length()); }
bool demoing() { return demoOn; }

void demo(bool on) {
  xSemaphoreTake(lock, portMAX_DELAY);
  demoOn = on;
  if (on) {
    cur.active = true;
    cur.playing = true;
    cur.title = "Golden Hour";
    cur.artist = "JVKE";
    cur.durationMs = 209000;
    cur.progressMs = 62000;
    cur.sampledAt = millis();
    cur.trackVersion++;
    artCol = {255, 140, 90};
    started = true;
  } else {
    cur.active = cur.playing = false;
    cur.trackVersion++;
  }
  xSemaphoreGive(lock);
}

void setAuth(const String &id, const String &tok) {
  clientId = id;
  refreshTok = tok;
  accessTok = "";
  prefs->putString("spClient", clientId);
  prefs->putString("spRefresh", refreshTok);
  pollSoon = true;
  Serial.println("spotify: login saved");
}

void forget() {
  prefs->remove("spClient");
  prefs->remove("spRefresh");
  clientId = refreshTok = accessTok = "";
  Serial.println("spotify: forgotten");
}

void printStatus() {
  if (!configured()) { Serial.println("spotify: not set up (run tools/spotify_auth.py)"); return; }
  Serial.printf("spotify: ring colours %u,%u,%u + %u,%u,%u\n", artCol.r, artCol.g, artCol.b, artCol2.r, artCol2.g,
                artCol2.b);
  Now n;
  now(n);
  if (!n.active) Serial.println("spotify: linked, nothing playing");
  else Serial.printf("spotify: %s \"%s\" - %s\n", n.playing ? "playing" : "paused", n.title.c_str(), n.artist.c_str());
}

bool now(Now &n) {
  if (!lock) return false;
  xSemaphoreTake(lock, portMAX_DELAY);
  n = cur;
  xSemaphoreGive(lock);
  return true;
}

bool takeStarted() {
  if (!started) return false;
  started = false;
  return true;
}

void togglePlay() { cmd = 1; }
void next() { cmd = 2; }
void prev() { cmd = 3; }
style::RGB artColor() { return artCol; }
style::RGB artColor2() { return artCol2; }
ui::Page &page() { return pageObj; }

}
