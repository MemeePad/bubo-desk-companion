#include "ota.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

#include "update_key.h"
#include "version.h"

extern "C" bool verifyRollbackLater() { return true; }

namespace ota {
namespace {

constexpr uint32_t CHECK_MS = 60 * 60 * 1000UL;
constexpr uint32_t CONFIRM_MS = 60 * 1000UL;
constexpr uint32_t UNDO_MS = 15 * 60 * 1000UL;
constexpr int MAX_TRIES = 2;

Preferences *prefs = nullptr;
volatile bool allowed = false, wanted = false, isStaged = false, newsReady = false;
volatile uint32_t beats = 0;
uint32_t nextCheck = 0;
bool pending = false;
String news;

struct Release { int v = 0; uint32_t size = 0; String sha, note; };

void sha256(const uint8_t *d, size_t n, uint8_t out[32]) { mbedtls_sha256(d, n, out, 0); }

bool signedByUs(const String &text, const char *sigB64) {
  uint8_t sig[160], h[32];
  size_t n = 0;
  if (mbedtls_base64_decode(sig, sizeof sig, &n, (const uint8_t *)sigB64, strlen(sigB64)) || !n) return false;
  sha256((const uint8_t *)text.c_str(), text.length(), h);
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  const bool ok = !mbedtls_pk_parse_public_key(&pk, (const uint8_t *)UPDATE_KEY, sizeof UPDATE_KEY) &&
                  !mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, h, sizeof h, sig, n);
  mbedtls_pk_free(&pk);
  return ok;
}

bool fetchRelease(const String &base, Release &r) {
  WiFiClientSecure tls;
  tls.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(tls, base + "/fw/latest.json?t=" + String(esp_random()))) return false;
  const int code = http.GET();
  const String body = code == 200 ? http.getString() : String();
  http.end();
  if (code != 200) { Serial.printf("update: no release list (%d)\n", code); return false; }
  JsonDocument doc;
  if (deserializeJson(doc, body)) return false;
  r.v = doc["v"] | 0;
  r.size = doc["size"] | 0;
  r.sha = doc["sha256"] | "";
  r.note = doc["note"] | "";
  const String text = "bubo-fw\n" + String(r.v) + "\n" + String(r.size) + "\n" + r.sha + "\n" + r.note;
  if (!signedByUs(text, doc["sig"] | "")) {
    Serial.println("update: wrong signature, ignored");
    return false;
  }
  return r.v > 0 && r.size > 0 && r.sha.length() == 64;
}

bool install(const String &base, const Release &r) {
  WiFiClientSecure tls;
  tls.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(tls, base + "/fw/bubo-" + String(r.v) + ".bin")) return false;
  const int code = http.GET();
  if (code != 200 || http.getSize() != (int)r.size || !Update.begin(r.size, U_FLASH)) {
    Serial.printf("update: download %d (%d of %lu bytes)\n", code, http.getSize(), (unsigned long)r.size);
    http.end();
    return false;
  }
  mbedtls_sha256_context sc;
  mbedtls_sha256_init(&sc);
  mbedtls_sha256_starts(&sc, 0);
  uint8_t *buf = (uint8_t *)malloc(4096);
  WiFiClient *s = http.getStreamPtr();
  uint32_t got = 0, last = millis();
  bool ok = buf != nullptr;
  while (ok && got < r.size && millis() - last < 20000) {
    const int a = s->available();
    if (a <= 0) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
    const int n = s->read(buf, min<uint32_t>(min(a, 4096), r.size - got));
    if (n <= 0) continue;
    mbedtls_sha256_update(&sc, buf, n);
    ok = Update.write(buf, n) == (size_t)n;
    got += n;
    last = millis();
    vTaskDelay(1);
  }
  free(buf);
  http.end();
  uint8_t h[32];
  mbedtls_sha256_finish(&sc, h);
  mbedtls_sha256_free(&sc);
  char hex[65];
  for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
  if (!ok || got != r.size || r.sha != hex) {
    Update.abort();
    Serial.println("update: the download is damaged, ignored");
    return false;
  }
  return Update.end(true);
}

}

void begin(Preferences &p) {
  prefs = &p;
  esp_ota_img_states_t st;
  pending = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK &&
            st == ESP_OTA_IMG_PENDING_VERIFY;
  if (p.getInt("otaNv", 0) == FW_VERSION) {
    news = p.getString("otaNote", "");
    newsReady = !pending && news.length();
  }
  Serial.printf("software version %d%s\n", FW_VERSION, pending ? " (new, on trial)" : "");
}

bool quietBoot() {
  const bool q = prefs->getBool("otaQ", false);
  if (q) prefs->remove("otaQ");
  return q;
}

void setAllowed(bool quiet) { allowed = quiet; }
void alive() { beats = beats + 1; }
bool staged() { return isStaged; }

void restart(bool quiet) {
  if (quiet) prefs->putBool("otaQ", true);
  Serial.println("update: restarting");
  Serial.flush();
  delay(100);
  ESP.restart();
}

void request() { wanted = true; }
bool due() { return !isStaged && !pending && (wanted || (allowed && (int32_t)(millis() - nextCheck) >= 0)); }

void run(const String &appUrl) {
  const bool forced = wanted;
  wanted = false;
  nextCheck = millis() + CHECK_MS;
  if (!appUrl.length()) return;
  Release r;
  if (!fetchRelease(appUrl, r)) return;
  if (r.v <= FW_VERSION) { Serial.printf("update: version %d is the newest\n", FW_VERSION); return; }
  const int tries = prefs->getInt("otaTry", 0) == r.v ? prefs->getInt("otaCnt", 0) : 0;
  if (tries >= MAX_TRIES && !forced) return;
  Serial.printf("update: installing version %d\n", r.v);
  if (!install(appUrl, r)) return;
  prefs->putInt("otaTry", r.v);
  prefs->putInt("otaCnt", tries + 1);
  prefs->putInt("otaNv", r.v);
  prefs->putString("otaNote", r.note);
  isStaged = true;
  Serial.println("update: ready, restarts while he sleeps");
}

void watch(bool online) {
  if (!pending) return;
  static uint32_t onlineSince = 0, beatsThen = 0;
  if (!online) onlineSince = 0;
  else if (!onlineSince) { onlineSince = max<uint32_t>(1, millis()); beatsThen = beats; }
  if (onlineSince && millis() - onlineSince > CONFIRM_MS && beats - beatsThen > 100) {
    esp_ota_mark_app_valid_cancel_rollback();
    pending = false;
    newsReady = news.length() > 0;
    Serial.printf("update: version %d works, keeping it\n", FW_VERSION);
  } else if (millis() > UNDO_MS) {
    Serial.println("update: not healthy, going back");
    if (allowed) prefs->putBool("otaQ", true);
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

bool check(const String &appUrl) {
  Release r;
  const bool ok = appUrl.length() && fetchRelease(appUrl, r);
  Serial.printf("selftest: updates %s\n", ok ? "OK" : "FAIL");
  return ok;
}

bool takeNews(String &note) {
  if (!newsReady) return false;
  newsReady = false;
  note = news;
  prefs->remove("otaNote");
  prefs->remove("otaNv");
  return true;
}

}
