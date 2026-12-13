import os
import sys
import time

import serial

port = os.environ.get("BUBO_PORT", "COM3")
s = serial.Serial()
s.port, s.baudrate, s.timeout = port, 115200, 0.3
s.dtr = False
s.rts = False
s.open()
time.sleep(0.2)
s.reset_input_buffer()
for cmd in sys.argv[1:]:
    print(f"> {cmd}", flush=True)
    s.write((cmd + "\n").encode())
    end = time.time() + 12
    while time.time() < end:
        line = s.readline().decode(errors="replace").rstrip()
        if line:
            print(line, flush=True)
            if line == "ok":
                break
    parts = cmd.split()
    if parts[0] == "touch":
        secs = int(parts[1]) if len(parts) > 1 else 10
        end = time.time() + secs + 0.5
        while time.time() < end:
            line = s.readline().decode(errors="replace").rstrip()
            if line:
                print(line, flush=True)
s.close()
