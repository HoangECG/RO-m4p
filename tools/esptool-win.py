# Chay esptool voi mot cach vong: tren Windows, driver usbser cua cong USB-Serial/JTAG
# tu choi SetCommState (loi 31) khi dang nhan du lieu. pyserial dat timeout (SetCommTimeouts)
# truoc khi goi SetCommState, nen bo qua loi nay khi cong da mo la an toan.
import sys
from serial import serialwin32, SerialException
orig = serialwin32.Serial._reconfigure_port
state = {"opened": False, "ignored": 0}
def patched(self):
    try:
        orig(self)
        state["opened"] = True
    except SerialException:
        if not state["opened"]:
            raise
        state["ignored"] += 1
serialwin32.Serial._reconfigure_port = patched
import esptool
sys.argv = ["esptool"] + sys.argv[1:]
try:
    esptool._main()
finally:
    print("reconfigure errors ignored:", state["ignored"])
