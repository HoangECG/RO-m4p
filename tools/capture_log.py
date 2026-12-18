# Bat log tu cong USB-Serial/JTAG, tu mo lai cong khi thiet bi khoi dong lai.
# Dung: python capture_log.py COM3 so_giay out.txt [reset]
import sys
import time

import serial

PORT, SECONDS, OUT = sys.argv[1], float(sys.argv[2]), sys.argv[3]
RESET = len(sys.argv) > 4

end = time.time() + SECONDS
port = None
did_reset = not RESET
with open(OUT, "ab") as f:
    while time.time() < end:
        try:
            if port is None:
                port = serial.Serial()
                port.port = PORT
                port.baudrate = 115200
                port.timeout = 0.2
                port.dtr = True  # may chi gui log khi DTR bat
                port.rts = False
                port.open()
                if not did_reset:
                    # Trinh tu reset cua USB-Serial/JTAG: RTS len roi xuong, DTR giu thap.
                    if sys.platform == "win32":
                        # Tren Windows, RTS chi duoc gui di khi DTR cung duoc dat lai.
                        port.rts = True
                        port.dtr = port.dtr
                        time.sleep(0.2)
                        port.rts = False
                        port.dtr = port.dtr
                    else:
                        # macOS / Linux: (RTS=1, DTR=1) khong lam gi ca, nen phai ha DTR truoc.
                        # Ha DTR khi RTS con thap de di qua (0,0): may khoi dong thuong, khong vao che do nap.
                        port.dtr = False
                        port.rts = True
                        time.sleep(0.2)
                        port.rts = False
                        port.dtr = True  # bat lai de may gui log
                    did_reset = True
            data = port.read(4096)
            if data:
                f.write(data)
                f.flush()
                sys.stdout.write(data.decode("utf-8", "replace"))
                sys.stdout.flush()
        except (serial.SerialException, OSError):
            try:
                port.close()
            except Exception:  # noqa: BLE001
                pass
            port = None
            time.sleep(0.3)
