#include "push.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/sha256.h>
#include <sys/time.h>

namespace push {
namespace {

String b64url(const uint8_t *d, size_t n) {
  char out[400];
  size_t o = 0;
  if (mbedtls_base64_encode((uint8_t *)out, sizeof out, &o, d, n)) return "";
  String s = out;
  s.replace('+', '-');
  s.replace('/', '_');
  while (s.endsWith("=")) s.remove(s.length() - 1);
  return s;
}

bool unb64url(String s, uint8_t *out, size_t want) {
  s.replace('-', '+');
  s.replace('_', '/');
  while (s.length() % 4) s += '=';
  size_t n = 0;
  return !mbedtls_base64_decode(out, want, &n, (const uint8_t *)s.c_str(), s.length()) && n == want;
}

int rng(void *, unsigned char *out, size_t n) {
  esp_fill_random(out, n);
  return 0;
}

bool sign(const Target &t, const String &text, uint8_t sig[64]) {
  uint8_t h[32], pub[65];
  if (!unb64url(t.pub, pub, sizeof pub)) return false;
  mbedtls_sha256((const uint8_t *)text.c_str(), text.length(), h, 0);
  mbedtls_ecp_group grp;
  mbedtls_ecp_point q;
  mbedtls_mpi d, r, s;
  mbedtls_ecp_group_init(&grp);
  mbedtls_ecp_point_init(&q);
  mbedtls_mpi_init(&d);
  mbedtls_mpi_init(&r);
  mbedtls_mpi_init(&s);
  const bool ok = !mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) &&
                  !mbedtls_mpi_read_binary(&d, t.key, sizeof t.key) &&
                  !mbedtls_ecdsa_sign(&grp, &r, &s, &d, h, sizeof h, rng, nullptr) &&
                  !mbedtls_ecp_point_read_binary(&grp, &q, pub, sizeof pub) &&
                  !mbedtls_ecdsa_verify(&grp, h, sizeof h, &q, &r, &s) &&
                  !mbedtls_mpi_write_binary(&r, sig, 32) && !mbedtls_mpi_write_binary(&s, sig + 32, 32);
  mbedtls_mpi_free(&s);
  mbedtls_mpi_free(&r);
  mbedtls_mpi_free(&d);
  mbedtls_ecp_point_free(&q);
  mbedtls_ecp_group_free(&grp);
  return ok;
}

}

bool parse(const String &json, Target &t) {
  t.ok = false;
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  t.url = doc["u"] | "";
  t.pub = doc["q"] | "";
  t.ok = t.url.startsWith("https://") && t.pub.length() && unb64url(doc["d"] | "", t.key, sizeof t.key);
  return t.ok;
}

Result send(NetworkClientSecure &tls, const Target &t, const String &contact) {
  timeval now;
  gettimeofday(&now, nullptr);
  if (now.tv_sec < 1700000000) return Result::Failed;
  const int slash = t.url.indexOf('/', 8);
  JsonDocument claims;
  claims["aud"] = slash < 0 ? t.url : t.url.substring(0, slash);
  claims["exp"] = (int64_t)now.tv_sec + 12 * 3600;
  claims["sub"] = contact;
  String body;
  serializeJson(claims, body);
  const char *head = "{\"typ\":\"JWT\",\"alg\":\"ES256\"}";
  if (body.length() > 280) return Result::Failed;
  String jwt = b64url((const uint8_t *)head, strlen(head)) + "." + b64url((const uint8_t *)body.c_str(), body.length());
  uint8_t sig[64];
  if (!sign(t, jwt, sig)) {
    Serial.println("push: signing failed");
    return Result::Failed;
  }
  jwt += "." + b64url(sig, sizeof sig);
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(tls, t.url)) return Result::Failed;
  http.addHeader("Authorization", "vapid t=" + jwt + ", k=" + t.pub);
  http.addHeader("TTL", "86400");
  http.addHeader("Urgency", "high");
  http.addHeader("Content-Length", "0");
  const int code = http.sendRequest("POST");
  if (code < 200 || code > 299) Serial.printf("push: %d %s\n", code, code > 0 ? http.getString().substring(0, 120).c_str() : "");
  http.end();
  tls.stop();
  if (code == 404 || code == 410) return Result::Gone;
  return code >= 200 && code <= 299 ? Result::Sent : Result::Failed;
}

}
