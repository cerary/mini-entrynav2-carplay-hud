#!/usr/bin/env python3
"""Generate 6x supersampled monochrome 63x54 RGBA row icon (57001.png) for CarPlayHudApp.

Styled to match JCW Gauge's minimalist white-on-transparent line-art aesthetic
(45x35 px visual footprint centered in 63x54, pure #FFFFFF strokes, zero outer badge),
depicting the iconic MINI F56 pop-up combiner HUD glass emerging above the domed
instrument binnacle with a crisp right-turn navigation arrow inside.
"""
import math
import struct
import zlib
from pathlib import Path


def write_png_rgba(path: Path, width: int, height: int, pixels: bytearray) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(pixels[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )
    path.write_bytes(png)


def _dist_seg(px: float, py: float, x1: float, y1: float, x2: float, y2: float) -> float:
    dx, dy = x2 - x1, y2 - y1
    l2 = dx * dx + dy * dy
    if l2 < 1e-9:
        return math.hypot(px - x1, py - y1)
    t = max(0.0, min(1.0, ((px - x1) * dx + (py - y1) * dy) / l2))
    return math.hypot(px - (x1 + t * dx), py - (y1 + t * dy))


def _dist_polyline(px: float, py: float, pts: list) -> float:
    best = 1e9
    for i in range(len(pts) - 1):
        d = _dist_seg(px, py, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1])
        if d < best:
            best = d
    return best


def build_icon(out_path: Path) -> None:
    w, h = 63, 54
    ss = 6
    sw, sh = w * ss, h * ss
    alpha_hi = bytearray(sw * sh)
    cx = 31.5

    # 1. MINI F56 pop-up combiner glass (gently arched top, rounded upper corners, tapered walls, crisp base)
    glass_pts = [
        (15.0, 28.4),
        (13.9, 27.1),
        (14.9, 13.4),
    ]
    for k in range(1, 13):
        ang = math.radians(180.0 - 80.0 * k / 12.0)
        glass_pts.append((19.5 + 4.6 * math.cos(ang), 13.4 - 4.6 * math.sin(ang)))
    for k in range(1, 20):
        u = -1.0 + 2.0 * k / 20.0
        glass_pts.append((cx + u * 11.2, 8.1 + 0.8 * (u * u)))
    for k in range(1, 13):
        ang = math.radians(80.0 - 80.0 * k / 12.0)
        glass_pts.append((43.5 + 4.6 * math.cos(ang), 13.4 - 4.6 * math.sin(ang)))
    glass_pts.extend([
        (49.1, 27.1),
        (48.0, 28.4),
        (15.0, 28.4),
    ])

    # 2. MINI domed instrument binnacle arch beneath the combiner (clean ~2.8px separation at apex)
    hood_pts = []
    for k in range(37):
        u = -1.0 + 2.0 * k / 36.0
        hood_pts.append((cx + u * 21.1, 33.8 + 5.6 * (u * u)))

    # 3. Bold right-turn navigation arrow centered inside the combiner glass
    def in_turn_arrow(x: float, y: float) -> bool:
        in_stem = 24.0 <= x <= 27.5 and 15.2 <= y <= 24.4
        in_arm = 26.2 <= x <= 34.4 and 15.2 <= y <= 18.7
        if 24.0 <= x < 26.2 and 15.2 <= y < 17.4:
            if math.hypot(x - 26.2, y - 17.4) > 2.2:
                return False
        in_head = 33.6 <= x <= 40.3 and abs(y - 16.95) <= (40.3 - x) * 0.76
        return in_stem or in_arm or in_head

    glass_half_w = 1.32
    hood_half_w = 1.35

    for sy in range(sh):
        y = (sy + 0.5) / ss
        row = sy * sw
        for sx in range(sw):
            x = (sx + 0.5) / ss
            if (
                _dist_polyline(x, y, glass_pts) <= glass_half_w
                or _dist_polyline(x, y, hood_pts) <= hood_half_w
                or in_turn_arrow(x, y)
            ):
                alpha_hi[row + sx] = 255

    # Box-filter downsample 6x6 -> 1x1 (pure white monochrome #FFFFFF with anti-aliased alpha)
    out = bytearray(w * h * 4)
    n = ss * ss
    for y in range(h):
        for x in range(w):
            sa = 0
            for dy in range(ss):
                rbase = (y * ss + dy) * sw + x * ss
                for dx in range(ss):
                    sa += alpha_hi[rbase + dx]
            oa = int(round(sa / n))
            oidx = (y * w + x) * 4
            if oa > 0:
                out[oidx + 0] = 255
                out[oidx + 1] = 255
                out[oidx + 2] = 255
                out[oidx + 3] = oa

    out_path.parent.mkdir(parents=True, exist_ok=True)
    write_png_rgba(out_path, w, h, out)


if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    build_icon(root / "row_icon_63x54.png")
    print("Generated", root / "row_icon_63x54.png")
