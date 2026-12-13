import os
import sys
import time

import serial

out = sys.argv[1] if len(sys.argv) > 1 else "shot.png"
s = serial.Serial()
s.port, s.baudrate, s.timeout = os.environ.get("BUBO_PORT", "COM3"), 115200, 2
s.dtr = False
s.rts = False
s.open()
time.sleep(0.2)
s.reset_input_buffer()
s.write(b"shot\n")
end = time.time() + 5
while time.time() < end:
    line = s.readline().decode(errors="replace").strip()
    if line.startswith("SHOT "):
        w, h, n = map(int, line.split()[1:])
        data = s.read(n)
        break
else:
    sys.exit("no SHOT header")
s.close()
if len(data) != n:
    sys.exit(f"short read {len(data)}/{n}")
px = bytearray()
for i in range(0, n, 2):
    v = (data[i] << 8) | data[i + 1]
    px += bytes(((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31))
if out.lower().endswith(".ppm"):
    with open(out, "wb") as fh:
        fh.write(f"P6 {w} {h} 255\n".encode() + bytes(px))
else:
    from PIL import Image

    Image.frombytes("RGB", (w, h), bytes(px)).save(out)
print("saved", out)
