#!/usr/bin/env python3
"""Generate 4x supersampled crisp 63x54 RGBA row icon (57001.png) for CarPlayHudApp."""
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


def build_icon(out_path: Path) -> None:
    w, h = 63, 54
    ss = 4
    sw, sh = w * ss, h * ss
    hi = bytearray(sw * sh * 4)

    def blend(px: bytearray, bw: int, bh: int, x: int, y: int, r: int, g: int, b: int, a: int) -> None:
        if x < 0 or x >= bw or y < 0 or y >= bh or a <= 0:
            return
        idx = (y * bw + x) * 4
        sa = a / 255.0
        da = px[idx + 3] / 255.0
        oa = sa + da * (1.0 - sa)
        if oa <= 0.0:
            return
        px[idx + 0] = int(round((r * sa + px[idx + 0] * da * (1.0 - sa)) / oa))
        px[idx + 1] = int(round((g * sa + px[idx + 1] * da * (1.0 - sa)) / oa))
        px[idx + 2] = int(round((b * sa + px[idx + 2] * da * (1.0 - sa)) / oa))
        px[idx + 3] = int(round(oa * 255.0))

    # Draw at 4x resolution in logical [0..63) x [0..54) coordinates
    for sy in range(sh):
        y = (sy + 0.5) / ss
        for sx in range(sw):
            x = (sx + 0.5) / ss

            # 1. Outer rounded badge + JCW red border
            cx = min(max(x, 12.5), 50.5)
            cy = min(max(y, 12.5), 41.5)
            dist = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
            if dist <= 8.8:
                blend(hi, sw, sh, sx, sy, 22, 26, 34, 240)
            if 7.3 <= dist <= 9.0:
                blend(hi, sw, sh, sx, sy, 224, 46, 46, 235)

            # 2. HUD combiner glass trapezoid (y in 12..38, centered at x=31.5)
            if 11.8 <= y <= 38.2:
                t = (y - 12.0) / 26.0
                xl = 16.5 - 5.0 * t
                xr = 46.5 + 5.0 * t
                if xl <= x <= xr:
                    is_edge = (
                        y <= 13.4 or y >= 36.6
                        or (x - xl) <= 1.6 or (xr - x) <= 1.6
                    )
                    if is_edge:
                        blend(hi, sw, sh, sx, sy, 235, 240, 248, 240)
                    else:
                        blend(hi, sw, sh, sx, sy, 36, 72, 118, 125)

            # 3. Centered white right-turn navigation arrow (visual span x=22..41, center=31.5)
            in_stem = (22.2 <= x <= 26.8 and 20.5 <= y <= 34.0)
            in_arm = (22.2 <= x <= 35.8 and 19.8 <= y <= 24.4)
            in_head = (34.8 <= x <= 41.5 and abs(y - 22.1) <= (41.5 - x) * 0.85)
            if in_stem or in_arm or in_head:
                blend(hi, sw, sh, sx, sy, 255, 255, 255, 255)

            # 4. Projector base bar (centered at x=31.5)
            if 41.0 <= y <= 43.8 and 18.0 <= x <= 45.0:
                blend(hi, sw, sh, sx, sy, 215, 222, 232, 235)

    # Box-filter downsample 4x4 -> 1x1 (premultiplied alpha)
    out = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            sr = sg = sb = sa = 0.0
            for dy in range(ss):
                row = (y * ss + dy) * sw
                for dx in range(ss):
                    idx = (row + x * ss + dx) * 4
                    a = hi[idx + 3] / 255.0
                    sr += hi[idx + 0] * a
                    sg += hi[idx + 1] * a
                    sb += hi[idx + 2] * a
                    sa += a
            n = ss * ss
            oa = sa / n
            oidx = (y * w + x) * 4
            if oa > 1e-6:
                out[oidx + 0] = int(round(min(255.0, (sr / n) / oa)))
                out[oidx + 1] = int(round(min(255.0, (sg / n) / oa)))
                out[oidx + 2] = int(round(min(255.0, (sb / n) / oa)))
                out[oidx + 3] = int(round(min(255.0, oa * 255.0)))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    write_png_rgba(out_path, w, h, out)


if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    build_icon(root / "row_icon_63x54.png")
    print("Generated", root / "row_icon_63x54.png")
