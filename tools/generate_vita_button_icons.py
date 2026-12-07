#!/usr/bin/env python3
"""Generate src/vita/vita_button_icons.h from assets/vita/button-icons-source.png.

Extracts all 15 PlayStation Vita button icons from the user-supplied sprite
sheet using exterior flood-fill background removal and white-matte color
unmixing (so icons composite cleanly with zero white halo on light, red, and
dark backgrounds). Encodes them into a compact 256-entry RGBA palette C++17
header with premultiplied area-averaged downscaling and directional overlays.
"""
from __future__ import annotations

import argparse
from collections import deque
import hashlib
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SRC = ROOT / "assets" / "vita" / "button-icons-source.png"
DEFAULT_OUT = ROOT / "src" / "vita" / "vita_button_icons.h"

# Exact verified bounding boxes (1px padded inside sheet bounds) for the 15 icons
# in assets/vita/button-icons-source.png (615x136, sha256: 59a48b9c...).
# Row 0: Circle, Cross, Triangle, Square, L, RearTL, R, RearTR, Start, Select
# Row 1: RearBR, RearBL, LStick, RStick, DPad
ICON_SPECS = [
    ("Circle",   4,  21, 52, 52),
    ("Cross",   61,  21, 51, 52),
    ("Triangle",117, 21, 52, 52),
    ("Square",  174, 21, 52, 52),
    ("L",       230, 29, 53, 35),
    ("RearTL",  287, 27, 52, 39),
    ("R",       343, 29, 53, 35),
    ("RearTR",  400, 27, 53, 39),
    ("Start",   458, 31, 70, 31),
    ("Select",  533, 31, 71, 31),
    ("RearBR",  230, 84, 53, 39),
    ("RearBL",  287, 84, 52, 39),
    ("LStick",  403, 75, 46, 46),
    ("RStick",  460, 75, 46, 46),
    ("DPad",    517, 80, 46, 46),
]


def read_png_rgba(path: Path) -> tuple[int, int, list[list[tuple[int, int, int, int]]]]:
    raw = path.read_bytes()
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"not a PNG: {path}")
    pos = 8
    idat = bytearray()
    ihdr = None
    while pos < len(raw):
        ln, tag = struct.unpack(">I4s", raw[pos:pos + 8])
        body = raw[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if tag == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    assert ihdr is not None
    w, h, bd, ct, comp, flt, inter = ihdr
    assert bd == 8 and ct in (2, 6) and comp == 0 and flt == 0 and inter == 0
    bpp = 4 if ct == 6 else 3
    data = zlib.decompress(bytes(idat))
    stride = w * bpp
    prev = bytes(stride)
    idx = 0
    img: list[list[tuple[int, int, int, int]]] = []
    for _ in range(h):
        ft = data[idx]
        idx += 1
        row = bytearray(data[idx:idx + stride])
        idx += stride
        if ft == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        elif ft != 0:
            raise ValueError(f"bad filter {ft}")
        prev = bytes(row)
        pixels = []
        for x in range(w):
            o = x * bpp
            pixels.append((row[o], row[o + 1], row[o + 2], row[o + 3] if bpp == 4 else 255))
        img.append(pixels)
    return w, h, img


def write_png_rgb(path: Path, w: int, h: int, buf: list[int]) -> None:
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        base = y * w
        for x in range(w):
            c = buf[base + x]
            rows.append(c & 0xFF)
            rows.append((c >> 8) & 0xFF)
            rows.append((c >> 16) & 0xFF)

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


def extract_icon_rgba(
    img: list[list[tuple[int, int, int, int]]],
    img_w: int,
    img_h: int,
    x0: int,
    y0: int,
    cw: int,
    ch: int,
) -> tuple[int, int, list[tuple[int, int, int, int]]]:
    # Pad crop by 2px so the exterior flood-fill always reaches all 4 sides.
    pad = 2
    pw, ph = cw + 2 * pad, ch + 2 * pad
    grid = [[(255, 255, 255, 255)] * pw for _ in range(ph)]
    for yy in range(ph):
        sy = y0 - pad + yy
        for xx in range(pw):
            sx = x0 - pad + xx
            if 0 <= sx < img_w and 0 <= sy < img_h:
                grid[yy][xx] = img[sy][sx]

    # Step 1: Exterior flood fill for pure/near-white background (min(r,g,b) >= 244).
    bg = [[False] * pw for _ in range(ph)]
    q: deque[tuple[int, int]] = deque()
    for x in range(pw):
        for y in (0, ph - 1):
            bg[y][x] = True
            q.append((x, y))
    for y in range(ph):
        for x in (0, pw - 1):
            if not bg[y][x]:
                bg[y][x] = True
                q.append((x, y))
    while q:
        cx, cy = q.popleft()
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            nx, ny = cx + dx, cy + dy
            if 0 <= nx < pw and 0 <= ny < ph and not bg[ny][nx]:
                r, g, b, a = grid[ny][nx]
                if a < 16 or (r >= 242 and g >= 242 and b >= 242):
                    bg[ny][nx] = True
                    q.append((nx, ny))

    # Step 2: Identify soft anti-aliased fringe (1-2 pixels deep from exterior bg)
    # whose luminance is brighter than the dark bezel (#18202a..#4a5666) and de-matte
    # them cleanly against white (255, 255, 255). Interior pixels (sealed behind the
    # dark outer bezel) stay 100% opaque so white glyphs (○, ×, △, □, L, R, START)
    # are never touched!
    dist = [[99] * pw for _ in range(ph)]
    dq: deque[tuple[int, int]] = deque()
    for y in range(ph):
        for x in range(pw):
            if bg[y][x]:
                dist[y][x] = 0
                dq.append((x, y))
    while dq:
        cx, cy = dq.popleft()
        d = dist[cy][cx]
        if d >= 2:
            continue
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            nx, ny = cx + dx, cy + dy
            if 0 <= nx < pw and 0 <= ny < ph and dist[ny][nx] > d + 1:
                # Only propagate fringe into bright neutral pixels blended with white.
                r, g, b, _ = grid[ny][nx]
                lum = 0.299 * r + 0.587 * g + 0.114 * b
                chroma = max(r, g, b) - min(r, g, b)
                if lum > 88.0 and chroma < 38:
                    dist[ny][nx] = d + 1
                    dq.append((nx, ny))

    # Estimate local dark bezel ink for each fringe pixel from nearby interior opaque pixels.
    out_grid = [[(0, 0, 0, 0)] * pw for _ in range(ph)]
    for y in range(ph):
        for x in range(pw):
            if bg[y][x]:
                out_grid[y][x] = (0, 0, 0, 0)
                continue
            r, g, b, a = grid[y][x]
            if dist[y][x] <= 2:
                lum = 0.299 * r + 0.587 * g + 0.114 * b
                chroma = max(r, g, b) - min(r, g, b)
                if lum > 78.0 and chroma < 38:
                    # Find darkest nearby interior bezel reference within radius 3.
                    ref_r, ref_g, ref_b = 34.0, 41.0, 50.0
                    best_lum = 999.0
                    for oy in range(max(0, y - 3), min(ph, y + 4)):
                        for ox in range(max(0, x - 3), min(pw, x + 4)):
                            if not bg[oy][ox] and dist[oy][ox] > 2:
                                rr, gg, bb, _ = grid[oy][ox]
                                rl = 0.299 * rr + 0.587 * gg + 0.114 * bb
                                if rl < best_lum:
                                    best_lum = rl
                                    ref_r, ref_g, ref_b = float(rr), float(gg), float(bb)
                    ref_lum = max(12.0, min(95.0, 0.299 * ref_r + 0.587 * ref_g + 0.114 * ref_b))
                    alpha_f = max(0.0, min(1.0, (255.0 - lum) / max(1.0, 255.0 - ref_lum)))
                    ia = int(round(alpha_f * 255.0))
                    if ia <= 8:
                        out_grid[y][x] = (0, 0, 0, 0)
                    else:
                        af = ia / 255.0
                        ur = int(round(max(0.0, min(255.0, (r - (1.0 - af) * 255.0) / af))))
                        ug = int(round(max(0.0, min(255.0, (g - (1.0 - af) * 255.0) / af))))
                        ub = int(round(max(0.0, min(255.0, (b - (1.0 - af) * 255.0) / af))))
                        out_grid[y][x] = (ur, ug, ub, ia)
                    continue
            out_grid[y][x] = (r, g, b, 255)

    # Tightly trim transparent border around the extracted sprite.
    min_x, max_x = pw, -1
    min_y, max_y = ph, -1
    for y in range(ph):
        for x in range(pw):
            if out_grid[y][x][3] > 0:
                min_x = min(min_x, x)
                max_x = max(max_x, x)
                min_y = min(min_y, y)
                max_y = max(max_y, y)
    assert min_x <= max_x and min_y <= max_y
    tw = max_x - min_x + 1
    th = max_y - min_y + 1
    flat = []
    for y in range(min_y, max_y + 1):
        for x in range(min_x, max_x + 1):
            flat.append(out_grid[y][x])
    return tw, th, flat


def build_palette_256(sprites: list[tuple[str, int, int, list[tuple[int, int, int, int]]]]) -> tuple[list[tuple[int, int, int, int]], list[bytes], float]:
    """Deterministic median-cut RGBA palette (index 0 = exact transparent)."""
    counts: dict[tuple[int, int, int, int], int] = {}
    for _, _, _, pix in sprites:
        for rgba in pix:
            if rgba[3] == 0:
                continue
            counts[rgba] = counts.get(rgba, 0) + 1

    # Median cut in premultiplied-weighted RGBA space into 255 buckets + slot 0 transparent.
    items = sorted(counts.items())
    if len(items) <= 255:
        palette = [(0, 0, 0, 0)] + [c for c, _ in items]
    else:
        buckets: list[list[tuple[tuple[int, int, int, int], int]]] = [items]
        while len(buckets) < 255:
            best_i = -1
            best_score = -1.0
            best_ch = 0
            for i, b in enumerate(buckets):
                if len(b) <= 1:
                    continue
                total_w = sum(w for _, w in b)
                ranges = []
                for ch in range(4):
                    vals = [c[ch] for c, _ in b]
                    ranges.append((max(vals) - min(vals), ch))
                max_r, ch = max(ranges)
                if max_r == 0:
                    continue
                # Weight alpha and luminance range slightly higher to preserve crisp edges.
                score = float(max_r) * math.sqrt(float(total_w)) * (1.2 if ch == 3 else 1.0)
                if score > best_score:
                    best_score = score
                    best_i = i
                    best_ch = ch
            if best_i < 0:
                break
            b = buckets.pop(best_i)
            b.sort(key=lambda kv: (kv[0][best_ch], kv[0]))
            total_w = sum(w for _, w in b)
            acc = 0
            split = 1
            for k, (_, w) in enumerate(b):
                acc += w
                if acc * 2 >= total_w and k + 1 < len(b):
                    split = k + 1
                    break
            buckets.append(b[:split])
            buckets.append(b[split:])

        palette = [(0, 0, 0, 0)]
        for b in buckets:
            tw = sum(w for _, w in b)
            r = int(round(sum(c[0] * w for c, w in b) / tw))
            g = int(round(sum(c[1] * w for c, w in b) / tw))
            bl = int(round(sum(c[2] * w for c, w in b) / tw))
            a = int(round(sum(c[3] * w for c, w in b) / tw))
            palette.append((r, g, bl, a))
        # Ensure pure white opaque exists verbatim for crisp symbols.
        if (255, 255, 255, 255) not in palette:
            palette[-1] = (255, 255, 255, 255)

    # Map every pixel to nearest palette entry (exact 0 for alpha==0).
    lut: dict[tuple[int, int, int, int], int] = {}
    encoded: list[bytes] = []
    sq_err = 0.0
    n_vis = 0
    for _, _, _, pix in sprites:
        arr = bytearray(len(pix))
        for i, rgba in enumerate(pix):
            if rgba[3] == 0:
                arr[i] = 0
                continue
            idx = lut.get(rgba)
            if idx is None:
                best_d = 10**18
                best_j = 1
                r, g, b, a = rgba
                for j in range(1, len(palette)):
                    pr, pg, pb, pa = palette[j]
                    d = (r - pr) ** 2 + (g - pg) ** 2 + (b - pb) ** 2 + 2 * (a - pa) ** 2
                    if d < best_d:
                        best_d = d
                        best_j = j
                idx = best_j
                lut[rgba] = idx
            arr[i] = idx
            pr, pg, pb, pa = palette[idx]
            sq_err += ((rgba[0] - pr) ** 2 + (rgba[1] - pg) ** 2 + (rgba[2] - pb) ** 2 + (rgba[3] - pa) ** 2) / 4.0
            n_vis += 1
        encoded.append(bytes(arr))
    rmse = math.sqrt(sq_err / max(1, n_vis))
    return palette, encoded, rmse


def emit_header(
    out_path: Path,
    src_sha: str,
    palette: list[tuple[int, int, int, int]],
    sprites: list[tuple[str, int, int, list[tuple[int, int, int, int]]]],
    encoded: list[bytes],
) -> None:
    lines = [
        "#pragma once",
        "// Auto-generated by tools/generate_vita_button_icons.py from",
        f"// assets/vita/button-icons-source.png (sha256: {src_sha}).",
        "// Embeds all 15 PlayStation Vita button sprites in a 256-entry RGBA palette",
        "// with premultiplied area-averaged downscaling and optional directional highlights.",
        "#include <algorithm>",
        "#include <cmath>",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "namespace vita_button_icons {",
        "",
        "enum class Icon : uint8_t {",
    ]
    for idx, (name, _, _, _) in enumerate(sprites):
        lines.append(f"    {name} = {idx},")
    lines += [
        f"    Count = {len(sprites)},",
        "};",
        "",
        "struct SpriteDesc {",
        "    uint16_t width;",
        "    uint16_t height;",
        "    uint32_t offset;",
        "};",
        "",
        f"inline constexpr uint32_t kPalette[{len(palette)}] = {{",
    ]
    # Store as ABGR (matching host_menu::color(): 0xAA_BB_GG_RR).
    for i in range(0, len(palette), 8):
        chunk = palette[i:i + 8]
        vals = ", ".join(
            f"0x{(a << 24) | (b << 16) | (g << 8) | r:08x}u"
            for r, g, b, a in chunk
        )
        lines.append(f"    {vals},")
    lines.append("};")
    lines.append("")

    total_bytes = sum(len(b) for b in encoded)
    lines.append(f"inline constexpr SpriteDesc kSprites[{len(sprites)}] = {{")
    off = 0
    for (name, w, h, _), enc in zip(sprites, encoded):
        lines.append(f"    {{{w}u, {h}u, {off}u}}, // {name}")
        off += len(enc)
    lines.append("};")
    lines.append("")

    blob = b"".join(encoded)
    assert len(blob) == total_bytes
    lines.append(f"inline constexpr uint8_t kPixels[{total_bytes}] = {{")
    for i in range(0, total_bytes, 24):
        vals = ",".join(str(b) for b in blob[i:i + 24])
        lines.append(f"    {vals},")
    lines += [
        "};",
        "",
        "inline const SpriteDesc& desc(Icon icon) {",
        "    const size_t i = static_cast<size_t>(icon);",
        "    return kSprites[i < static_cast<size_t>(Icon::Count) ? i : 0u];",
        "}",
        "",
        "inline int scaled_width(Icon icon, int target_h) {",
        "    const auto& s = desc(icon);",
        "    if (target_h <= 0 || s.height == 0) return 0;",
        "    return std::max(1, int((int64_t(s.width) * target_h + s.height / 2) / s.height));",
        "}",
        "",
        "inline int scaled_height_for_box(Icon icon, int max_w, int max_h) {",
        "    const auto& s = desc(icon);",
        "    if (max_w <= 0 || max_h <= 0 || s.width == 0 || s.height == 0) return 0;",
        "    const int h_from_w = std::max(1, int((int64_t(s.height) * max_w) / s.width));",
        "    return std::min(max_h, h_from_w);",
        "}",
        "",
        "// Premultiplied-alpha box/bilinear resample onto a 1280x720 ABGR surface.",
        "// dir_highlight: -1 = none, 0 = Up, 1 = Down, 2 = Left, 3 = Right.",
        "inline bool draw(uint32_t* frame, size_t pitch, int cx, int cy, int target_h, Icon icon,",
        "                 int dir_highlight = -1, int surface_w = 1280, int surface_h = 720) {",
        "    if (!frame || pitch < size_t(surface_w) || target_h <= 0) return false;",
        "    const auto& s = desc(icon);",
        "    const int sw = int(s.width), sh = int(s.height);",
        "    if (sw <= 0 || sh <= 0) return false;",
        "    const int dw = scaled_width(icon, target_h);",
        "    const int dh = target_h;",
        "    const int x0 = cx - dw / 2;",
        "    const int y0 = cy - dh / 2;",
        "    const uint8_t* src = kPixels + s.offset;",
        "    const float scale_x = float(sw) / float(dw);",
        "    const float scale_y = float(sh) / float(dh);",
        "    const int yy0 = std::max(0, y0), yy1 = std::min(surface_h, y0 + dh);",
        "    const int xx0 = std::max(0, x0), xx1 = std::min(surface_w, x0 + dw);",
        "    for (int dy = yy0; dy < yy1; ++dy) {",
        "        const float fy0 = float(dy - y0) * scale_y;",
        "        const float fy1 = fy0 + scale_y;",
        "        const int sy0 = std::max(0, int(std::floor(fy0)));",
        "        const int sy1 = std::min(sh - 1, int(std::floor(fy1 - 1e-4f)));",
        "        uint32_t* dst_row = frame + size_t(dy) * pitch;",
        "        for (int dx = xx0; dx < xx1; ++dx) {",
        "            const float fx0 = float(dx - x0) * scale_x;",
        "            const float fx1 = fx0 + scale_x;",
        "            const int sx0 = std::max(0, int(std::floor(fx0)));",
        "            const int sx1 = std::min(sw - 1, int(std::floor(fx1 - 1e-4f)));",
        "            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f, wsum = 0.0f;",
        "            for (int sy = sy0; sy <= sy1; ++sy) {",
        "                const float wy = std::min(fy1, float(sy + 1)) - std::max(fy0, float(sy));",
        "                if (wy <= 0.0f) continue;",
        "                const uint8_t* srow = src + size_t(sy) * size_t(sw);",
        "                for (int sx = sx0; sx <= sx1; ++sx) {",
        "                    const float wx = std::min(fx1, float(sx + 1)) - std::max(fx0, float(sx));",
        "                    if (wx <= 0.0f) continue;",
        "                    const float w = wx * wy;",
        "                    wsum += w;",
        "                    const uint32_t c = kPalette[srow[sx]];",
        "                    const float a = float((c >> 24) & 255u) * (1.0f / 255.0f);",
        "                    if (a > 0.0f) {",
        "                        const float aw = a * w;",
        "                        pr += float(c & 255u) * aw;",
        "                        pg += float((c >> 8) & 255u) * aw;",
        "                        pb += float((c >> 16) & 255u) * aw;",
        "                        pa += aw;",
        "                    }",
        "                }",
        "            }",
        "            if (wsum <= 0.0f || pa <= 1e-4f) continue;",
        "            const float a = std::min(1.0f, pa / wsum);",
        "            const float inv_pa = 1.0f / pa;",
        "            const float sr = pr * inv_pa;",
        "            const float sg = pg * inv_pa;",
        "            const float sb = pb * inv_pa;",
        "            const uint32_t dst = dst_row[dx];",
        "            const float dr = float(dst & 255u);",
        "            const float dg = float((dst >> 8) & 255u);",
        "            const float db = float((dst >> 16) & 255u);",
        "            const uint32_t or_ = uint32_t(std::clamp(dr + (sr - dr) * a + 0.5f, 0.0f, 255.0f));",
        "            const uint32_t og = uint32_t(std::clamp(dg + (sg - dg) * a + 0.5f, 0.0f, 255.0f));",
        "            const uint32_t ob = uint32_t(std::clamp(db + (sb - db) * a + 0.5f, 0.0f, 255.0f));",
        "            dst_row[dx] = 0xff000000u | (ob << 16) | (og << 8) | or_;",
        "        }",
        "    }",
        "    // Optional crisp sky-blue directional accent dot for D-Pad / L-Stick / R-Stick bindings.",
        "    if (dir_highlight >= 0 && dir_highlight <= 3) {",
        "        static constexpr int kDirX[4] = {0, 0, -1, 1};",
        "        static constexpr int kDirY[4] = {-1, 1, 0, 0};",
        "        const float offset = float(std::min(dw, dh)) * 0.34f;",
        "        const float hx = float(cx) + float(kDirX[dir_highlight]) * offset;",
        "        const float hy = float(cy) + float(kDirY[dir_highlight]) * offset;",
        "        const float rad = std::max(2.3f, float(dh) * 0.14f);",
        "        const float ring = rad + 1.2f;",
        "        const int rx0 = std::max(0, int(std::floor(hx - ring - 1.0f)));",
        "        const int rx1 = std::min(surface_w - 1, int(std::ceil(hx + ring + 1.0f)));",
        "        const int ry0 = std::max(0, int(std::floor(hy - ring - 1.0f)));",
        "        const int ry1 = std::min(surface_h - 1, int(std::ceil(hy + ring + 1.0f)));",
        "        for (int yy = ry0; yy <= ry1; ++yy) {",
        "            uint32_t* dst_row = frame + size_t(yy) * pitch;",
        "            for (int xx = rx0; xx <= rx1; ++xx) {",
        "                const float d = std::hypot(float(xx) + 0.5f - hx, float(yy) + 0.5f - hy);",
        "                if (d > ring + 0.6f) continue;",
        "                const float cov_outer = std::clamp(ring + 0.5f - d, 0.0f, 1.0f);",
        "                const float cov_inner = std::clamp(rad + 0.5f - d, 0.0f, 1.0f);",
        "                // Dark outline + bright sky-blue dot matching the Vita rear-touchpad cyan.",
        "                const float sr = 24.0f + (108.0f - 24.0f) * cov_inner;",
        "                const float sg = 32.0f + (212.0f - 32.0f) * cov_inner;",
        "                const float sb = 42.0f + (255.0f - 42.0f) * cov_inner;",
        "                const uint32_t dst = dst_row[xx];",
        "                const float dr = float(dst & 255u);",
        "                const float dg = float((dst >> 8) & 255u);",
        "                const float db = float((dst >> 16) & 255u);",
        "                const uint32_t or_ = uint32_t(std::clamp(dr + (sr - dr) * cov_outer + 0.5f, 0.0f, 255.0f));",
        "                const uint32_t og = uint32_t(std::clamp(dg + (sg - dg) * cov_outer + 0.5f, 0.0f, 255.0f));",
        "                const uint32_t ob = uint32_t(std::clamp(db + (sb - db) * cov_outer + 0.5f, 0.0f, 255.0f));",
        "                dst_row[xx] = 0xff000000u | (ob << 16) | (og << 8) | or_;",
        "            }",
        "        }",
        "    }",
        "    return true;",
        "}",
        "",
        "inline bool draw_in_box(uint32_t* frame, size_t pitch, int cx, int cy, int max_w, int max_h, Icon icon,",
        "                        int dir_highlight = -1, int surface_w = 1280, int surface_h = 720) {",
        "    const int th = scaled_height_for_box(icon, max_w, max_h);",
        "    return th > 0 && draw(frame, pitch, cx, cy, th, icon, dir_highlight, surface_w, surface_h);",
        "}",
        "",
        "} // namespace vita_button_icons",
        "",
    ]
    out_path.write_text("\n".join(lines), encoding="utf-8")


def render_contact_sheet(
    path: Path,
    palette: list[tuple[int, int, int, int]],
    sprites: list[tuple[str, int, int, list[tuple[int, int, int, int]]]],
    encoded: list[bytes],
) -> None:
    """Render all 15 quantized sprites on light (#f5f5f5), PiJava red (#d91526), and dark (#303842)."""
    bgs = [(245, 245, 245), (217, 21, 38), (48, 56, 66)]
    cols = len(sprites)
    cell_w, cell_h = 84, 68
    w = cols * cell_w
    h = len(bgs) * cell_h
    buf = [0xFF000000] * (w * h)
    for row_i, (br, bg, bb) in enumerate(bgs):
        fill = 0xFF000000 | (bb << 16) | (bg << 8) | br
        for y in range(row_i * cell_h, (row_i + 1) * cell_h):
            base = y * w
            for x in range(w):
                buf[base + x] = fill
        for col_i, ((_, sw, sh, _), enc) in enumerate(zip(sprites, encoded)):
            ox = col_i * cell_w + (cell_w - sw) // 2
            oy = row_i * cell_h + (cell_h - sh) // 2
            for sy in range(sh):
                for sx in range(sw):
                    pr, pg, pb, pa = palette[enc[sy * sw + sx]]
                    if pa == 0:
                        continue
                    dst = buf[(oy + sy) * w + (ox + sx)]
                    dr, dg, db = dst & 255, (dst >> 8) & 255, (dst >> 16) & 255
                    or_ = (dr * (255 - pa) + pr * pa + 127) // 255
                    og = (dg * (255 - pa) + pg * pa + 127) // 255
                    ob = (db * (255 - pa) + pb * pa + 127) // 255
                    buf[(oy + sy) * w + (ox + sx)] = 0xFF000000 | (ob << 16) | (og << 8) | or_
    write_png_rgb(path, w, h, buf)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=DEFAULT_SRC)
    ap.add_argument("--output", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--contact-sheet", type=Path, default=None)
    args = ap.parse_args()

    src_bytes = args.source.read_bytes()
    src_sha = hashlib.sha256(src_bytes).hexdigest()
    w, h, img = read_png_rgba(args.source)
    sprites = []
    for name, x0, y0, cw, ch in ICON_SPECS:
        tw, th, pix = extract_icon_rgba(img, w, h, x0, y0, cw, ch)
        sprites.append((name, tw, th, pix))
    palette, encoded, rmse = build_palette_256(sprites)
    emit_header(args.output, src_sha, palette, sprites, encoded)
    if args.contact_sheet:
        args.contact_sheet.parent.mkdir(parents=True, exist_ok=True)
        render_contact_sheet(args.contact_sheet, palette, sprites, encoded)
    total_px = sum(len(e) for e in encoded)
    print(
        f"GENERATED {args.output} icons={len(sprites)} palette={len(palette)} "
        f"pixels={total_px} header_bytes={args.output.stat().st_size} rmse={rmse:.3f}"
    )
    for name, tw, th, _ in sprites:
        print(f"  {name:10s} {tw:2d}x{th:2d}")


if __name__ == "__main__":
    main()
