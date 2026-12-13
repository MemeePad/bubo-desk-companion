#include "web.h"

#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include <mbedtls/sha256.h>

#include "chat.h"
#include "spotify.h"

namespace web {
namespace {

WebServer server(80);
bool started = false;
String verifier, nonce, pendingClient;

const char *SCOPES = "user-read-currently-playing user-read-playback-state user-modify-playback-state";

String b64url(const uint8_t *d, size_t n) {
  static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  String o;
  for (size_t i = 0; i < n; i += 3) {
    const uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    o += A[v >> 18 & 63];
    o += A[v >> 12 & 63];
    if (i + 1 < n) o += A[v >> 6 & 63];
    if (i + 2 < n) o += A[v & 63];
  }
  return o;
}

String randomStr(size_t bytes) {
  uint8_t b[64];
  esp_fill_random(b, bytes);
  return b64url(b, bytes);
}

String enc(const String &s) {
  String o;
  for (char c : s) {
    if (isalnum((uint8_t)c) || c == '-' || c == '_' || c == '.' || c == '~') o += c;
    else { char h[4]; snprintf(h, sizeof h, "%%%02X", (uint8_t)c); o += h; }
  }
  return o;
}

String esc(const String &s) {
  String o = s;
  o.replace("&", "&amp;"); o.replace("<", "&lt;"); o.replace(">", "&gt;"); o.replace("\"", "&quot;");
  return o;
}

String page(const String &body) {
  return "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
         "<title>Bubo</title><style>body{background:#111015;color:#fff4e4;font:17px system-ui,sans-serif;max-width:420px;"
         "margin:auto;padding:28px 22px}h1{font-size:26px}a,button{display:block;background:#ff5f78;color:#fff;border:0;"
         "border-radius:16px;padding:15px;font-size:17px;text-align:center;text-decoration:none;width:100%;margin-top:14px}"
         "input{width:100%;box-sizing:border-box;padding:13px;border-radius:12px;border:1px solid #444;background:#1c1a22;"
         "color:#fff;font-size:16px}.m{opacity:.65;font-size:14px}.ok{color:#5ae68c}</style></head><body>" +
         body + "</body></html>";
}

String redirectUri() { return chat::appUrl() + "/spotify.html"; }

void handleRoot() {
  String b = "<h1>Bubo &#9829;</h1>";
  b += spotify::configured() && !spotify::demoing() ? "<p class=ok>Spotify is connected.</p>" : "<p>Spotify isn't connected yet.</p>";
  if (!chat::appUrl().length()) {
    b += "<p class=m>First set the app address on Bubo: <code>chat app https://…</code></p>";
  } else {
    b += "<form action=/spotify/start><p class=m>Spotify app Client ID (from developer.spotify.com)</p>"
         "<input name=client required value='" + esc(pendingClient) + "'>"
         "<button>Connect Spotify</button></form>"
         "<p class=m>Redirect URI to put in the Spotify app:<br><code>" + esc(redirectUri()) + "</code></p>";
  }
  server.send(200, "text/html", page(b));
}

void handleStart() {
  pendingClient = server.arg("client");
  pendingClient.trim();
  if (!pendingClient.length() || !chat::appUrl().length()) { handleRoot(); return; }
  verifier = randomStr(48);
  nonce = randomStr(12);
  uint8_t h[32];
  mbedtls_sha256((const uint8_t *)verifier.c_str(), verifier.length(), h, 0);
  const String state = WiFi.localIP().toString() + "~" + nonce;
  const String url = "https://accounts.spotify.com/authorize?response_type=code&client_id=" + enc(pendingClient) +
                     "&scope=" + enc(SCOPES) + "&redirect_uri=" + enc(redirectUri()) +
                     "&code_challenge_method=S256&code_challenge=" + b64url(h, 32) + "&state=" + enc(state);
  server.sendHeader("Location", url);
  server.send(302, "text/plain", "");
}

void handleCallback() {
  const String code = server.arg("code"), state = server.arg("state");
  if (!code.length() || !verifier.length() || !state.endsWith("~" + nonce)) {
    server.send(400, "text/html", page("<h1>Hmm</h1><p>That login link is old. Start again.</p><a href=/>Back</a>"));
    return;
  }
  String err;
  const bool ok = spotify::exchangeCode(pendingClient, code, verifier, redirectUri(), err);
  verifier = "";
  nonce = "";
  if (ok)
    server.send(200, "text/html", page("<h1>Done &#9829;</h1><p class=ok>Spotify is connected. Play a song and Bubo shows it.</p>"));
  else
    server.send(200, "text/html", page("<h1>Didn't work</h1><p>" + esc(err) + "</p><a href=/>Try again</a>"));
}

}

void begin() {
  server.on("/", handleRoot);
  server.on("/spotify/start", handleStart);
  server.on("/spotify/cb", handleCallback);
}

void loop() {
  if (!started) {
    if (WiFi.status() != WL_CONNECTED) return;
    MDNS.begin("bubo");
    MDNS.addService("http", "tcp", 80);
    server.begin();
    started = true;
    Serial.printf("web: http://bubo.local  (http://%s)\n", WiFi.localIP().toString().c_str());
  }
  server.handleClient();
}

}
