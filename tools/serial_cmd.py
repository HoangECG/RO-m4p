# Gui cac ky tu lenh toi firmware thu qua cong log va ghi lai log.
# Dung: python serial_cmd.py COM3 out.txt "b" 30   (gui "b", ghi log 30 giay)
#       nhieu lenh: "+:8,+:8,b:30" = gui "+", cho 8 giay, gui "+", cho 8 giay, gui "b", cho 30 giay
import sys
import time

import serial

PORT, OUT, SCRIPT = sys.argv[1], sys.argv[2], sys.argv[3]
steps = []
for part in SCRIPT.split(","):
    cmd, _, wait = part.partition(":")
    steps.append((cmd, float(wait or (sys.argv[4] if len(sys.argv) > 4 else 5))))

port = serial.Serial()
port.port = PORT
port.baudrate = 115200
port.timeout = 0.2
port.dtr = True  # may chi gui log khi DTR bat
port.rts = False
port.open()
with open(OUT, "ab") as f:
    for cmd, wait in steps:
        port.write(cmd.encode())
        end = time.time() + wait
        while time.time() < end:
            data = port.read(4096)
            if data:
                f.write(data)
                f.flush()
                sys.stdout.write(data.decode("utf-8", "replace"))
                sys.stdout.flush()
