# Sao luu flash theo tung khuc, tu ket noi lai khi cong USB bi dut.
# Moi khuc duoc stub kiem MD5 truoc khi chap nhan.
# Dung: python backup_flash.py COM3 out.bin
import sys
import time

from serial import SerialException, serialwin32

_orig = serialwin32.Serial._reconfigure_port
_opened = [False]


def _patched(self):
    # usbser tu choi SetCommState (loi 31) khi dang nhan du lieu; timeout da duoc dat truoc do.
    try:
        _orig(self)
        _opened[0] = True
    except SerialException:
        if not _opened[0]:
            raise


serialwin32.Serial._reconfigure_port = _patched

from esptool.cmds import attach_flash, detect_chip, run_stub  # noqa: E402

PORT, OUT = sys.argv[1], sys.argv[2]
TOTAL = 0x1000000
CHUNK = 0x20000


def connect():
    _opened[0] = False
    esp = detect_chip(PORT)
    esp = run_stub(esp)
    attach_flash(esp)
    return esp


esp = None
data = bytearray()
failures = 0
start = time.time()
while len(data) < TOTAL:
    offset = len(data)
    try:
        if esp is None:
            esp = connect()
        t = time.time()
        data += esp.read_flash(offset, CHUNK)
        print(f"OK   {offset:#08x} {time.time() - t:.1f}s  (t+{time.time() - start:.0f}s)", flush=True)
    except Exception as e:  # noqa: BLE001
        failures += 1
        print(f"FAIL {offset:#08x} (t+{time.time() - start:.0f}s): {str(e)[:120]}", flush=True)
        if failures > 60:
            sys.exit("too many failures")
        try:
            if esp is not None:
                esp._port.close()
        except Exception:  # noqa: BLE001
            pass
        esp = None
        time.sleep(3)

with open(OUT, "wb") as f:
    f.write(data)
try:
    esp._port.close()  # o lai trong che do nap, khong reset
except Exception:  # noqa: BLE001
    pass
print(f"DONE {len(data)} bytes, {failures} failures, {time.time() - start:.0f}s")
