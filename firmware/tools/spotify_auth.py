import base64
import hashlib
import http.server
import json
import os
import secrets
import sys
import time
import urllib.parse
import urllib.request
import webbrowser

import serial

REDIRECT = "http://127.0.0.1:8888/callback"
SCOPES = "user-read-currently-playing user-read-playback-state user-modify-playback-state"
PORT = os.environ.get("BUBO_PORT", "COM3")

if len(sys.argv) != 2:
    sys.exit("usage: python tools/spotify_auth.py <CLIENT_ID>")
client_id = sys.argv[1].strip()

verifier = base64.urlsafe_b64encode(secrets.token_bytes(64)).rstrip(b"=").decode()
challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).rstrip(b"=").decode()
state = secrets.token_urlsafe(16)
result = {}

class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        ok = q.get("state", [""])[0] == state and "code" in q
        if ok:
            result["code"] = q["code"][0]
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.end_headers()
        msg = "Bubo is linked to Spotify. You can close this tab." if ok else "Login failed, try again."
        self.wfile.write(f"<h2 style='font-family:sans-serif'>{msg}</h2>".encode())

    def log_message(self, *a):
        pass

url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode(
    {
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": REDIRECT,
        "scope": SCOPES,
        "code_challenge_method": "S256",
        "code_challenge": challenge,
        "state": state,
    }
)
print("Opening the Spotify login page in your browser...")
webbrowser.open(url)
srv = http.server.HTTPServer(("127.0.0.1", 8888), Handler)
srv.timeout = 300
while "code" not in result:
    srv.handle_request()
srv.server_close()

data = urllib.parse.urlencode(
    {
        "grant_type": "authorization_code",
        "code": result["code"],
        "redirect_uri": REDIRECT,
        "client_id": client_id,
        "code_verifier": verifier,
    }
).encode()
req = urllib.request.Request("https://accounts.spotify.com/api/token", data=data,
                             headers={"Content-Type": "application/x-www-form-urlencoded"})
tok = json.load(urllib.request.urlopen(req))
refresh = tok["refresh_token"]

s = serial.Serial()
s.port, s.baudrate, s.timeout = PORT, 115200, 0.3
s.dtr = False
s.rts = False
s.open()
time.sleep(0.2)
s.reset_input_buffer()
s.write(f"spotify auth {client_id} {refresh}\n".encode())
end = time.time() + 5
while time.time() < end:
    line = s.readline().decode(errors="replace").strip()
    if line.startswith("spotify:"):
        print("Bubo:", line)
    if line == "ok":
        break
s.close()
print("Done. Play a song on that account and Bubo will show it.")
