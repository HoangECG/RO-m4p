# Ve bo icon cua man hinh chinh (thu vien, quan ly file, chuyen file, cai dat) va ghi ra firmware/main/icons.h.
# Icon ve bang net tron deu, khu rang cua bang cach lay mau 4x4 moi diem anh, roi doi sang 4 muc xam ma chu
# cua may dung (0, 3, 5, 15). Khong can thu vien ngoai.
# Dung: python make_icons.py [preview.png]   (them duong dan de xuat anh xem thu, phong to 3 lan)
import math
import struct
import sys
import zlib
from pathlib import Path

DESIGN = 88    # cac hinh duoi day ve tren luoi 88 x 88
SIZE = 72      # canh icon tren may, diem anh
STROKE = 4.3   # be day net tren luoi ve (khoang 3,5 diem anh tren may)
SS = 4         # lay mau SS x SS moi diem anh


def seg(px, py, ax, ay, bx, by):
    """Khoang cach toi doan thang a-b."""
    dx, dy = bx - ax, by - ay
    t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)
    t = max(0.0, min(1.0, t))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


def rrect(px, py, cx, cy, hw, hh, r, angle=0.0):
    """Khoang cach co dau toi hinh chu nhat bo goc, tam (cx, cy), nua canh hw x hh, xoay angle do."""
    x, y = px - cx, py - cy
    if angle:
        c, s = math.cos(math.radians(-angle)), math.sin(math.radians(-angle))
        x, y = x * c - y * s, x * s + y * c
    qx, qy = abs(x) - hw + r, abs(y) - hh + r
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - r


def line(d):
    """Net ve theo duong bien cua mot hinh (d = khoang cach co dau)."""
    return abs(d) - STROKE / 2


def stroke(d):
    """Net ve theo mot duong (d = khoang cach khong dau)."""
    return d - STROKE / 2


def library(x, y):
    # Ba cuon sach dung canh nhau: hai cuon thang, cuon thu ba nghieng tua vao.
    d = line(rrect(x, y, 17, 45, 10, 31, 4))
    d = min(d, line(rrect(x, y, 39.5, 50, 10, 26, 4)))
    d = min(d, line(rrect(x, y, 67.5, 49.5, 9.5, 26, 4, angle=-16)))
    d = min(d, stroke(seg(x, y, 9, 28, 25, 28)))    # dai ngang tren gay sach
    d = min(d, stroke(seg(x, y, 31.5, 62, 47.5, 62)))
    return d


def folder(x, y):
    # Thu muc: than bo goc, tai o goc tren trai, mot vach ngang ben trong.
    body = rrect(x, y, 44, 49, 35, 25, 7)
    tab = rrect(x, y, 26, 26, 17, 12, 6)
    d = line(min(body, tab))
    d = min(d, stroke(seg(x, y, 22, 40, 66, 40)))
    return d


def transfer(x, y):
    # Chuyen file: mui ten len ben trai, mui ten xuong ben phai.
    d = stroke(seg(x, y, 28, 14, 28, 70))
    d = min(d, stroke(seg(x, y, 28, 14, 13, 30)))
    d = min(d, stroke(seg(x, y, 28, 14, 43, 30)))
    d = min(d, stroke(seg(x, y, 60, 18, 60, 74)))
    d = min(d, stroke(seg(x, y, 60, 74, 45, 58)))
    d = min(d, stroke(seg(x, y, 60, 74, 75, 58)))
    return d


def settings(x, y):
    # Banh rang tam rang bo tron, lo tron o giua.
    dx, dy = x - 44, y - 44
    r = math.hypot(dx, dy)
    shape = r - 25
    for k in range(8):
        a = k * 45
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        shape = min(shape, rrect(x, y, 44 + 26 * c, 44 + 26 * s, 8.5, 6.5, 2.5, angle=a))
    return min(line(shape), line(r - 9.5))


ICONS = [("library", library), ("folder", folder), ("transfer", transfer), ("settings", settings)]


def render(shape):
    """Do phu 0..255 cua tung diem anh."""
    out = []
    for py in range(SIZE):
        for px in range(SIZE):
            hit = 0
            for sy in range(SS):
                for sx in range(SS):
                    if shape((px + (sx + 0.5) / SS) * DESIGN / SIZE, (py + (sy + 0.5) / SS) * DESIGN / SIZE) <= 0:
                        hit += 1
            out.append(hit * 255 // (SS * SS))
    return out


def to_gray(c):
    """Nhu coverage_to_gray trong font.c."""
    return 0 if c >= 192 else 3 if c >= 128 else 5 if c >= 64 else 15


def write_png(path, rows):
    raw = b"".join(b"\x00" + bytes(r) for r in rows)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    head = struct.pack(">IIBBBBB", len(rows[0]), len(rows), 8, 0, 0, 0, 0)
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def main():
    grays = [[to_gray(c) for c in render(shape)] for _, shape in ICONS]
    lines = [
        "// Tao boi tools/make_icons.py; dung sua tay. Moi byte la muc xam cua panel: 0 = den .. 15 = trang.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        f"#define ICON_SIZE {SIZE}",
        "",
        "static const uint8_t icon_data[%d][ICON_SIZE * ICON_SIZE] = {" % len(ICONS),
    ]
    for (name, _), g in zip(ICONS, grays):
        lines.append(f"    {{  // {name}")
        for y in range(SIZE):
            lines.append("        " + ",".join(str(v) for v in g[y * SIZE:(y + 1) * SIZE]) + ",")
        lines.append("    },")
    lines.append("};")
    out = Path(__file__).resolve().parent.parent / "firmware" / "main" / "icons.h"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("wrote", out)

    if len(sys.argv) > 1:
        zoom, gap = 3, 12
        width = (SIZE * len(ICONS) + gap * (len(ICONS) + 1)) * zoom
        rows = [[255] * width for _ in range((SIZE + 2 * gap) * zoom)]
        for i, g in enumerate(grays):
            for y in range(SIZE):
                for x in range(SIZE):
                    v = g[y * SIZE + x] * 17
                    for zy in range(zoom):
                        row = rows[(gap + y) * zoom + zy]
                        x0 = (gap + i * (SIZE + gap) + x) * zoom
                        row[x0:x0 + zoom] = [v] * zoom
        write_png(sys.argv[1], rows)
        print("wrote", sys.argv[1])


main()
