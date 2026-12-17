import base64, hashlib, json, re, shutil, subprocess, sys
from pathlib import Path

if len(sys.argv) < 2:
    sys.exit('usage: python tools/release.py "what is new" [private-key.pem]')
fw = Path(__file__).resolve().parents[1]
key = Path(sys.argv[2]) if len(sys.argv) > 2 else Path.home() / "bubo-update-key.pem"
out = fw.parent / "docs" / "fw"
note = sys.argv[1]
openssl = shutil.which("openssl")
if not openssl:
    sys.exit("stopped: openssl is not on the PATH")
if not key.is_file():
    sys.exit(f"stopped: no private key at {key}")
if fw.parent in key.resolve().parents:
    sys.exit("stopped: keep the private key outside the repository")
v = int(re.search(r"FW_VERSION = (\d+)", (fw / "src/version.h").read_text()).group(1))
data = (fw / ".pio/build/bubo/firmware.bin").read_bytes()
for word in (b"\\Users\\", b"C:/Users", str(Path.home()).encode()):
    if word in data:
        sys.exit(f"stopped: the file contains {word!r}")
sha = hashlib.sha256(data).hexdigest()
text = f"bubo-fw\n{v}\n{len(data)}\n{sha}\n{note}".encode()
sig = subprocess.run([openssl, "dgst", "-sha256", "-sign", str(key)], input=text, capture_output=True, check=True).stdout
out.mkdir(exist_ok=True)
(out / f"bubo-{v}.bin").write_bytes(data)
(out / "latest.json").write_text(
    json.dumps({"v": v, "size": len(data), "sha256": sha, "note": note, "sig": base64.b64encode(sig).decode()}, indent=2),
    encoding="utf-8")
print(f"version {v}, {len(data)} bytes, signed -> {out}")
