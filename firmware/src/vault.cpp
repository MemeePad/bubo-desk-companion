#include "vault.h"

#include <ArduinoJson.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/gcm.h>
#include <mbedtls/sha256.h>

namespace vault {
namespace {

bool parse(const String &code, Link &l) {
  l.ok = false;
  if (!code.startsWith("bubo1.")) return false;
  String b = code.substring(6);
  b.replace('-', '+');
  b.replace('_', '/');
  while (b.length() % 4) b += '=';
  uint8_t raw[700];
  size_t n = 0;
  if (mbedtls_base64_decode(raw, sizeof raw, &n, (const uint8_t *)b.c_str(), b.length())) return false;
  JsonDocument doc;
  if (deserializeJson(doc, raw, n)) return false;
  l.db = doc["d"] | "";
  l.api = doc["a"] | "";
  l.email = doc["e"] | "";
  l.pass = doc["p"] | "";
  const char *k = doc["k"] | "";
  size_t kn = 0;
  if (mbedtls_base64_decode(l.key, sizeof l.key, &kn, (const uint8_t *)k, strlen(k)) || kn != 32) return false;
  while (l.db.endsWith("/")) l.db.remove(l.db.length() - 1);
  l.ok = l.db.startsWith("https://") && l.api.length() && l.email.length() && l.pass.length();
  return l.ok;
}

bool crypt(bool enc, const uint8_t key[32], const String &label, const uint8_t *iv, uint8_t *data, size_t n,
           uint8_t tag[TAG]) {
  constexpr size_t CHUNK = 4096;
  uint8_t *tmp = (uint8_t *)heap_caps_malloc(CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!tmp) return false;
  mbedtls_gcm_context g;
  mbedtls_gcm_init(&g);
  bool ok = !mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) &&
            !mbedtls_gcm_starts(&g, enc ? MBEDTLS_GCM_ENCRYPT : MBEDTLS_GCM_DECRYPT, iv, IV) &&
            !mbedtls_gcm_update_ad(&g, (const uint8_t *)label.c_str(), label.length());
  size_t out = 0;
  for (size_t i = 0; ok && i < n; i += CHUNK) {
    const size_t k = min(CHUNK, n - i);
    memcpy(tmp, data + i, k);
    ok = !mbedtls_gcm_update(&g, tmp, k, tmp, CHUNK, &out) && out == k;
    memcpy(data + i, tmp, k);
  }
  uint8_t last[16];
  ok = ok && !mbedtls_gcm_finish(&g, last, sizeof last, &out, tag, TAG);
  mbedtls_gcm_free(&g);
  free(tmp);
  return ok;
}

}

bool load(Preferences &p, Link &l) { return parse(p.getString("vault", ""), l); }

bool pair(Preferences &p, const String &code, Link &l) {
  Link fresh;
  if (!parse(code, fresh)) return false;
  l = fresh;
  p.putString("vault", code);
  return true;
}

void forget(Preferences &p, Link &l) {
  p.remove("vault");
  memset(l.key, 0, sizeof l.key);
  l = Link();
}

void sealRaw(const Link &l, const String &label, uint8_t *buf, size_t n) {
  esp_fill_random(buf, IV);
  if (!crypt(true, l.key, label, buf, buf + IV, n, buf + IV + n)) memset(buf, 0, IV + n + TAG);
}

bool openRaw(const Link &l, const String &label, uint8_t *buf, size_t n) {
  uint8_t tag[TAG];
  if (!crypt(false, l.key, label, buf, buf + IV, n, tag)) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < TAG; i++) diff |= tag[i] ^ buf[IV + n + i];
  return !diff;
}

String seal(const Link &l, const String &label, const String &plain) {
  const size_t n = plain.length(), raw = IV + n + TAG, cap = (raw + 2) / 3 * 4 + 1;
  uint8_t *buf = (uint8_t *)malloc(raw);
  char *b64 = (char *)malloc(cap);
  String out;
  if (buf && b64) {
    memcpy(buf + IV, plain.c_str(), n);
    sealRaw(l, label, buf, n);
    size_t o = 0;
    if (!mbedtls_base64_encode((uint8_t *)b64, cap, &o, buf, raw)) out = b64;
  }
  free(buf);
  free(b64);
  return out;
}

bool open(const Link &l, const String &label, const char *b64, String &plain) {
  const size_t len = strlen(b64);
  uint8_t *buf = (uint8_t *)malloc(len + 1);
  size_t n = 0;
  bool ok = buf && !mbedtls_base64_decode(buf, len + 1, &n, (const uint8_t *)b64, len) && n >= IV + TAG &&
            openRaw(l, label, buf, n - IV - TAG);
  if (ok) {
    buf[n - TAG] = 0;
    plain = (const char *)(buf + IV);
  }
  free(buf);
  return ok;
}

String notifyTopic(const Link &l) {
  uint8_t in[64] = {}, h[32];
  memcpy(in, "bubo-notify", 11);
  memcpy(in + 32, l.key, 32);
  mbedtls_sha256(in, sizeof in, h, 0);
  char hex[25];
  for (int i = 0; i < 12; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
  return String("bubo-") + hex;
}

bool selfTest() {
  Link l;
  for (int i = 0; i < 32; i++) l.key[i] = i * 7 + 1;
  String plain;
  const bool known = open(l, "in/test", "AQIDBAUGBwgJCgsMgKMpEaSkvepk4AbCbfF1AX1Uv2klARgKS2wk+gRw", plain) && plain == "hello Bubo ♥" &&
                     !open(l, "out/test", "AQIDBAUGBwgJCgsMgKMpEaSkvepk4AbCbfF1AX1Uv2klARgKS2wk+gRw", plain);
  const size_t N = 100001;
  uint8_t *b = (uint8_t *)ps_malloc(IV + N + TAG);
  bool big = b != nullptr;
  if (b) {
    for (size_t i = 0; i < N; i++) b[IV + i] = i * 31;
    sealRaw(l, "big", b, N);
    big = b[IV + 1] != 31 || b[IV + 2] != 62 || b[IV + 3] != 93;
    big = big && openRaw(l, "big", b, N);
    for (size_t i = 0; big && i < N; i++) big = b[IV + i] == (uint8_t)(i * 31);
    free(b);
  }
  Serial.printf("selftest: encryption %s, large files %s\n", known ? "OK" : "FAIL", big ? "OK" : "FAIL");
  return known && big;
}

}
