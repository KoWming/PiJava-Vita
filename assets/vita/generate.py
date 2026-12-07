#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate Vita indexed PNGs with Python stdlib, using the supplied PiJava logo.

Run from anywhere: python3 -B assets/vita/generate.py
No Pillow, ImageMagick, SDK, network, random input, timestamps or system fonts.
The logo source is assets/icon.png; attribution is in assets/LOGO.md.
"""
from collections import Counter, deque
import math
from pathlib import Path
import struct
import zlib

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / "icon.png"

BAYER4 = (
    (0, 8, 2, 10),
    (12, 4, 14, 6),
    (3, 11, 1, 9),
    (15, 7, 13, 5),
)


def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)


def read_logo(path):
    """Decode the checked-in noninterlaced RGB8 PNG, including all PNG filters."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("logo source is not PNG")
    at, compressed, dimensions = 8, bytearray(), None
    while at < len(data):
        size, kind = struct.unpack_from(">I4s", data, at)
        payload = data[at + 8:at + 8 + size]
        crc = struct.unpack_from(">I", data, at + 8 + size)[0]
        if zlib.crc32(kind + payload) & 0xFFFFFFFF != crc:
            raise ValueError("logo PNG CRC failure")
        if kind == b"IHDR":
            w, h, depth, color, comp, filt, interlace = struct.unpack(">IIBBBBB", payload)
            if (w, h, depth, color, comp, filt, interlace) != (256, 256, 8, 2, 0, 0, 0):
                raise ValueError("logo source must remain noninterlaced 256x256 RGB8")
            dimensions = w, h
        elif kind == b"IDAT":
            compressed.extend(payload)
        at += size + 12
    if dimensions is None:
        raise ValueError("logo has no dimensions")
    w, h = dimensions
    raw = zlib.decompress(compressed)
    if len(raw) != h * (1 + 3 * w):
        raise ValueError("invalid logo scanlines")
    pixels, previous = [], bytearray(w * 3)
    for y in range(h):
        mode = raw[y * (w * 3 + 1)]
        row = bytearray(raw[y * (w * 3 + 1) + 1:(y + 1) * (w * 3 + 1)])
        if mode > 4:
            raise ValueError("invalid PNG filter")
        for x in range(w * 3):
            a, b, c = row[x - 3] if x >= 3 else 0, previous[x], previous[x - 3] if x >= 3 else 0
            p = a + b - c
            paeth = min(((abs(p - a), a), (abs(p - b), b), (abs(p - c), c)), key=lambda pair: pair[0])[1]
            row[x] = (row[x] + (0, a, b, (a + b) // 2, paeth)[mode]) & 255
        pixels.extend(tuple(row[x:x + 3]) for x in range(0, w * 3, 3))
        previous = row
    return pixels


def indexed_png(width, height, indices, palette, *, transparency=None):
    """Noninterlaced 8-bit indexed PNG; optional tRNS chunk for LiveArea startup."""
    raw = b"".join(b"\0" + indices[y * width:(y + 1) * width] for y in range(height))
    parts = [
        b"\x89PNG\r\n\x1a\n",
        chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3, 0, 0, 0)),
        chunk(b"PLTE", palette),
    ]
    if transparency is not None:
        parts.append(chunk(b"tRNS", transparency))
    parts.append(chunk(b"IDAT", zlib.compress(raw, 9)))
    parts.append(chunk(b"IEND", b""))
    return b"".join(parts)


def png(width, height, pixels):
    """Legacy RGB332 encoding kept as a regression reference."""
    palette = bytes(component for r in range(8) for g in range(8) for b in range(4)
                    for component in (r * 255 // 7, g * 255 // 7, b * 255 // 3))
    indices = bytes(((r * 7 + 127) // 255 << 5) | ((g * 7 + 127) // 255 << 2) | ((b * 3 + 127) // 255)
                    for r, g, b in pixels)
    return indexed_png(width, height, indices, palette)


def _median_cut(histogram, budget, dims, weights):
    def box(colors):
        ranges = [max(c[k] for c in colors) - min(c[k] for c in colors) for k in range(dims)]
        axis = max(range(dims), key=lambda k: ranges[k] * weights[k])
        population = sum(histogram[c] for c in colors)
        span = ranges[axis] * weights[axis]
        return (population * span * span, axis, population, colors)

    boxes = [box(sorted(histogram))] if histogram else []
    while boxes and len(boxes) < budget:
        index = max(range(len(boxes)), key=lambda i: boxes[i][0])
        score, axis, population, colors = boxes[index]
        if score <= 0:
            break
        colors.sort(key=lambda c: (c[axis], c))
        seen, middle = 0, 0
        for c in colors[:-1]:
            seen += histogram[c]
            middle += 1
            if 2 * seen >= population:
                break
        boxes[index:index + 1] = [box(colors[:middle]), box(colors[middle:])]

    return {
        tuple((sum(histogram[c] * c[k] for c in colors) + population // 2) // population for k in range(dims))
        for _, _, population, colors in boxes
    }


def _dither_rgb(width, height, pixels, amplitude):
    if amplitude <= 0.0:
        return [
            (min(255, max(0, int(round(r)))),
             min(255, max(0, int(round(g)))),
             min(255, max(0, int(round(b)))))
            for r, g, b in pixels
        ]
    out = []
    scale = amplitude / 15.0
    half = 0.5 * amplitude
    for y in range(height):
        brow = BAYER4[y & 3]
        base = y * width
        for x in range(width):
            r, g, b = pixels[base + x]
            # Damp dithering slightly on vivid red accents to keep edges crisp.
            sat = r - 0.5 * (g + b)
            amp = 0.35 if sat > 95.0 else 1.0
            off = (brow[x & 3] * scale - half) * amp
            ri = int(r + off + 0.5)
            gi = int(g + off + 0.5)
            bi = int(b + off + 0.5)
            out.append((255 if ri > 255 else (0 if ri < 0 else ri),
                        255 if gi > 255 else (0 if gi < 0 else gi),
                        255 if bi > 255 else (0 if bi < 0 else bi)))
    return out


def adaptive_png(width, height, pixels, *, exact_colors=(), dither=0.0):
    """Weighted median cut with optional exact swatches and Bayer 4x4 dithering."""
    quantized = _dither_rgb(width, height, pixels, dither)
    reserved = set(exact_colors)
    histogram = Counter(quantized)
    for color in reserved:
        histogram.pop(color, None)
    budget = 256 - len(reserved)
    if budget < 0 or (histogram and not budget):
        raise ValueError("no palette space for artwork")

    palette = sorted(reserved | _median_cut(histogram, budget, 3, (1, 1, 1)))
    color_index = {c: i for i, c in enumerate(palette)}
    for c in histogram:
        if c not in color_index:
            r, g, b = c
            best_i, best_d = 0, 1 << 30
            for i, (pr, pg, pb) in enumerate(palette):
                dr, dg, db = r - pr, g - pg, b - pb
                d = dr * dr + dg * dg + db * db
                if d < best_d:
                    best_d, best_i = d, i
            color_index[c] = best_i
    return indexed_png(width, height, bytes(color_index[c] for c in quantized),
                       bytes(channel for c in palette for channel in c))


def logo_at(pixels, width, x, y, size, logo):
    """Exact overlap-area RGB downsampler for the 256x256 source icon."""
    weights = []
    for dest in range(size):
        lo, hi = dest * 256, (dest + 1) * 256
        weights.append([(src, min(hi, (src + 1) * size) - max(lo, src * size))
                        for src in range(lo // size, (hi + size - 1) // size)])
    for dy, vertical in enumerate(weights):
        for dx, horizontal in enumerate(weights):
            samples = [(logo[sy * 256 + sx], wy * wx)
                       for sy, wy in vertical for sx, wx in horizontal]
            pixels[(y + dy) * width + x + dx] = tuple(
                sum(rgb[k] * weight for rgb, weight in samples) // (256 * 256) for k in range(3))


def extract_logo_rgba(logo):
    """Separate the native PiJava snake + 'Pi Java' foreground and studio gradient."""
    w = h = 256

    def fit_quadratic(pts, vals):
        mat = [[0.0] * 7 for _ in range(6)]
        for (px, py), val in zip(pts, vals):
            u, v = px / w, py / h
            feats = (1.0, u, v, u * u, u * v, v * v)
            for i in range(6):
                row = mat[i]
                fi = feats[i]
                for j in range(6):
                    row[j] += fi * feats[j]
                row[6] += fi * val
        for i in range(6):
            piv = mat[i][i]
            row_i = mat[i]
            for j in range(i, 7):
                row_i[j] /= piv
            for k in range(6):
                if k != i:
                    fac = mat[k][i]
                    row_k = mat[k]
                    for j in range(i, 7):
                        row_k[j] -= fac * row_i[j]
        return tuple(mat[i][6] for i in range(6))

    bpts, brs, bgs, bbs = [], [], [], []
    for y in range(h):
        for x in range(w):
            if x < 16 or x >= w - 16 or y < 16 or y >= h - 16:
                bpts.append((x, y))
                r, g, b = logo[y * w + x]
                brs.append(r)
                bgs.append(g)
                bbs.append(b)
    qr = fit_quadratic(bpts, brs)
    qg = fit_quadratic(bpts, bgs)
    qb = fit_quadratic(bpts, bbs)

    def bg_eval(u, v):
        u2, uv, v2 = u * u, u * v, v * v
        r = qr[0] + qr[1] * u + qr[2] * v + qr[3] * u2 + qr[4] * uv + qr[5] * v2
        g = qg[0] + qg[1] * u + qg[2] * v + qg[3] * u2 + qg[4] * uv + qg[5] * v2
        b = qb[0] + qb[1] * u + qb[2] * v + qb[3] * u2 + qb[4] * uv + qb[5] * v2
        return (min(255.0, max(0.0, r)), min(255.0, max(0.0, g)), min(255.0, max(0.0, b)))

    bg = [bg_eval(x / w, y / h) for y in range(h) for x in range(w)]
    f_red = (211.0, 16.0, 40.0)
    f_red_r = f_red[0] - 0.5 * (f_red[1] + f_red[2])

    bg_mask = [False] * (w * h)
    q = deque()
    for y in range(h):
        base = y * w
        for x in range(w):
            idx = base + x
            r, g, b = logo[idx]
            br, bg_, bb = bg[idx]
            rd = (r - 0.5 * (g + b)) - (br - 0.5 * (bg_ + bb))
            if x == 0 or y == 0 or x == w - 1 or y == h - 1 or (y >= 185 and rd <= 14.0):
                bg_mask[idx] = True
                q.append((x, y))
    while q:
        x, y = q.popleft()
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            nx, ny = x + dx, y + dy
            if 0 <= nx < w and 0 <= ny < h:
                idx = ny * w + nx
                if not bg_mask[idx]:
                    r, g, b = logo[idx]
                    br, bg_, bb = bg[idx]
                    rd = (r - 0.5 * (g + b)) - (br - 0.5 * (bg_ + bb))
                    ld = (r + g + b - br - bg_ - bb) / 3.0
                    if rd <= 14.0 and ld <= 18.0:
                        bg_mask[idx] = True
                        q.append((nx, ny))

    # Drop stray 1-2px background speckles while keeping all genuine logo components.
    fg_cc = [0] * (w * h)
    cid = 0
    sizes = {}
    for y in range(h):
        base = y * w
        for x in range(w):
            idx = base + x
            if not bg_mask[idx] and fg_cc[idx] == 0:
                cid += 1
                qq = deque([(x, y)])
                fg_cc[idx] = cid
                cnt = 0
                while qq:
                    cx, cy = qq.popleft()
                    cnt += 1
                    for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                        nx, ny = cx + dx, cy + dy
                        if 0 <= nx < w and 0 <= ny < h:
                            nidx = ny * w + nx
                            if not bg_mask[nidx] and fg_cc[nidx] == 0:
                                fg_cc[nidx] = cid
                                qq.append((nx, ny))
                sizes[cid] = cnt
    for idx in range(w * h):
        if fg_cc[idx] and sizes[fg_cc[idx]] < 15:
            bg_mask[idx] = True

    touch_bg = [False] * (w * h)
    adj_fg = [False] * (w * h)
    for y in range(h):
        base = y * w
        for x in range(w):
            idx = base + x
            if not bg_mask[idx]:
                for dy in (-1, 0, 1):
                    ny = y + dy
                    if 0 <= ny < h:
                        nbase = ny * w
                        for dx in (-1, 0, 1):
                            nx = x + dx
                            if 0 <= nx < w and bg_mask[nbase + nx]:
                                touch_bg[idx] = True
                                break
                        if touch_bg[idx]:
                            break
            else:
                for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                    nx, ny = x + dx, y + dy
                    if 0 <= nx < w and 0 <= ny < h and not bg_mask[ny * w + nx]:
                        adj_fg[idx] = True
                        break

    rgba = []
    for y in range(h):
        base = y * w
        for x in range(w):
            idx = base + x
            r, g, b = logo[idx]
            br, bg_, bb = bg[idx]
            bg_r = br - 0.5 * (bg_ + bb)
            rd = (r - 0.5 * (g + b)) - bg_r
            ld = (r + g + b - br - bg_ - bb) / 3.0
            if bg_mask[idx]:
                if adj_fg[idx] and rd > 4.0:
                    a = min(1.0, max(0.0, rd / max(1.0, f_red_r - bg_r)))
                    rgba.append((f_red[0], f_red[1], f_red[2], a))
                elif adj_fg[idx] and y < 185 and ld > 10.0:
                    denom = 255.0 - (br + bg_ + bb) / 3.0
                    if denom > 10.0:
                        rgba.append((255.0, 255.0, 255.0, min(1.0, max(0.0, ld / denom))))
                    else:
                        rgba.append((0.0, 0.0, 0.0, 0.0))
                else:
                    rgba.append((0.0, 0.0, 0.0, 0.0))
            elif touch_bg[idx]:
                if rd >= 10.0:
                    a = min(1.0, max(0.0, rd / max(1.0, f_red_r - bg_r)))
                    if a > 0.88:
                        rgba.append((float(r), float(g), float(b), 1.0))
                    else:
                        inv = 1.0 - a
                        da = max(a, 0.05)
                        fr = min(255.0, max(0.0, (r - inv * br) / da))
                        fg = min(255.0, max(0.0, (g - inv * bg_) / da))
                        fb = min(255.0, max(0.0, (b - inv * bb) / da))
                        rgba.append((0.65 * f_red[0] + 0.35 * fr,
                                     0.65 * f_red[1] + 0.35 * fg,
                                     0.65 * f_red[2] + 0.35 * fb, a))
                else:
                    denom = max(10.0, 255.0 - (br + bg_ + bb) / 3.0)
                    rgba.append((255.0, 255.0, 255.0, min(1.0, max(0.0, ld / denom))))
            else:
                rgba.append((float(r), float(g), float(b), 1.0))
    return rgba, bg_eval


def scale_rgba_box(src, sw, sh, dw, dh):
    """Exact overlap-area premultiplied RGBA downsampler."""
    wx_list = []
    for dx in range(dw):
        lo, hi = dx * sw, (dx + 1) * sw
        wx_list.append([(sx, min(hi, (sx + 1) * dw) - max(lo, sx * dw))
                        for sx in range(lo // dw, (hi + dw - 1) // dw)])
    wy_list = []
    for dy in range(dh):
        lo, hi = dy * sh, (dy + 1) * sh
        wy_list.append([(sy, min(hi, (sy + 1) * dh) - max(lo, sy * dh))
                        for sy in range(lo // dh, (hi + dh - 1) // dh)])
    denom = float(sw * sh)
    out = []
    for vert in wy_list:
        for horiz in wx_list:
            sr = sg = sb = sa = 0.0
            for sy, wy in vert:
                row = sy * sw
                for sx, wx in horiz:
                    r, g, b, a = src[row + sx]
                    wt = wx * wy * a
                    sr += r * wt
                    sg += g * wt
                    sb += b * wt
                    sa += wt
            aa = sa / denom
            if aa > 1e-4:
                inv = 1.0 / sa
                out.append((min(255.0, sr * inv), min(255.0, sg * inv), min(255.0, sb * inv), min(1.0, aa)))
            else:
                out.append((0.0, 0.0, 0.0, 0.0))
    return out


def _sd_round_box(px, py, cx, cy, hw, hh, radius):
    qx = abs(px - cx) - (hw - radius)
    qy = abs(py - cy) - (hh - radius)
    dx = qx if qx > 0.0 else 0.0
    dy = qy if qy > 0.0 else 0.0
    return math.hypot(dx, dy) + (qx if qx > qy else qy if qy < 0.0 else 0.0) - radius if (qx < 0.0 and qy < 0.0) else math.hypot(dx, dy) - radius


def _sd_dpad(px, py, cx, cy, arm_len, arm_half, radius):
    a = _sd_round_box(px, py, cx, cy, arm_len, arm_half, radius)
    b = _sd_round_box(px, py, cx, cy, arm_half, arm_len, radius)
    return a if a < b else b


def _sd_segment(px, py, ax, ay, bx, by):
    pax, pay = px - ax, py - ay
    bax, bay = bx - ax, by - ay
    t = (pax * bax + pay * bay) / (bax * bax + bay * bay)
    if t < 0.0:
        t = 0.0
    elif t > 1.0:
        t = 1.0
    return math.hypot(pax - bax * t, pay - bay * t), t


def _cov(sd, aa=1.0):
    v = 0.5 - sd / aa
    return 0.0 if v <= 0.0 else (1.0 if v >= 1.0 else v)


def _blend_rgb(r, g, b, fr, fg, fb, a):
    ia = 1.0 - a
    return r * ia + fr * a, g * ia + fg * a, b * ia + fb * a


def render_icon0(rgba_256, bg_eval):
    """128x128 bubble preserving the native PiJava logo inside Vita's circular safe zone."""
    lsize = 114
    logo_s = scale_rgba_box(rgba_256, 256, 256, lsize, lsize)
    lx0, ly0 = (128 - lsize) // 2, (128 - lsize) // 2 - 1
    pixels = []
    for y in range(128):
        v = y / 127.0
        dy = (y - 46.0) / 76.0
        dy2 = dy * dy
        ly = y - ly0
        in_y = 0 <= ly < lsize
        lrow = ly * lsize if in_y else 0
        for x in range(128):
            r, g, b = bg_eval(x / 127.0, v)
            dx = (x - 56.0) / 76.0
            glow = 1.0 - (dx * dx + dy2)
            if glow > 0.0:
                r = min(255.0, r + 6.0 * glow)
                g = min(255.0, g + 5.0 * glow)
                b = min(255.0, b + 4.0 * glow)
            if in_y:
                lx = x - lx0
                if 0 <= lx < lsize:
                    fr, fg, fb, fa = logo_s[lrow + lx]
                    if fa > 1e-4:
                        r, g, b = _blend_rgb(r, g, b, fr, fg, fb, fa)
            pixels.append((r, g, b))
    return pixels


def render_background():
    """840x500 LiveArea backdrop harmonizing Vita midnight slate with PiJava crimson."""
    w, h = 840, 500
    c1, s1 = math.cos(-0.22), math.sin(-0.22)
    c2, s2 = math.cos(0.18), math.sin(0.18)
    hypot = math.hypot
    cos = math.cos
    pi = math.pi
    sparks = (
        (225, 134, 4.5, 238.0, 62.0, 82.0, 0.55),
        (236, 124, 2.5, 240.0, 236.0, 232.0, 0.42),
        (596, 126, 3.5, 240.0, 236.0, 232.0, 0.36),
        (610, 114, 2.5, 238.0, 62.0, 82.0, 0.48),
        (194, 376, 3.0, 240.0, 236.0, 232.0, 0.32),
        (614, 372, 4.0, 238.0, 62.0, 82.0, 0.45),
        (626, 362, 2.5, 240.0, 236.0, 232.0, 0.35),
    )
    ribbons = (
        (205.0, 64.0, pi / 64.0, 0.075, 240.0, 232.0, 224.0),
        (352.0, 32.0, pi / 32.0, 0.055, 255.0, 255.0, 255.0),
        (608.0, 80.0, pi / 80.0, 0.075, 211.0, 16.0, 40.0),
    )
    us = [x / (w - 1.0) for x in range(w)]
    cdxs = [((x - 215.0) / 365.0) ** 2 for x in range(w)]
    rdxs = [((x - 675.0) / 345.0) ** 2 for x in range(w)]
    hdxs = [((x - 420.0) / 270.0) ** 2 for x in range(w)]
    edge_ws = [min(1.0, max(0.0, (abs(x - 420.0) - 160.0) / 155.0)) for x in range(w)]
    x_dot = [(x % 14) <= 1 for x in range(w)]
    x_diag = [x * 0.42 for x in range(w)]

    pixels = [None] * (w * h)
    for y in range(h):
        v = y / (h - 1.0)
        iv = 1.0 - v
        cdy2 = ((y - 365.0) / 285.0) ** 2
        rdy2 = ((y - 108.0) / 245.0) ** 2
        hdy2 = ((y - 220.0) / 175.0) ** 2
        y_dot = (y % 14) <= 1
        y_diag = y * 0.91
        y_dpad = 80 < y < 445
        y_btns = 75 < y < 430
        y_slash = y > 380
        y_sparks = [s for s in sparks if abs(y - s[1]) <= s[2] + 1.5]
        base_r = 21.0 + 6.0 * iv
        base_g = 25.0 + 8.0 * iv
        base_b = 37.0 + 14.0 * iv
        dy1 = y - 262.0
        dy2 = y - 252.0
        row_off = y * w

        for x in range(w):
            iu = 1.0 - us[x]
            r = base_r + 13.0 * iu
            g = base_g + 15.0 * iu
            b = base_b + 21.0 * iu

            cg = 1.0 - (cdxs[x] + cdy2)
            if cg > 0.0:
                cg *= cg
                r += 58.0 * cg
                g += 8.0 * cg
                b += 18.0 * cg
            rg = 1.0 - (rdxs[x] + rdy2)
            if rg > 0.0:
                rg *= rg
                r += 16.0 * rg
                g += 24.0 * rg
                b += 44.0 * rg
            hg = 1.0 - (hdxs[x] + hdy2)
            if hg > 0.0:
                hg *= hg
                r += 19.0 * hg
                g += 21.0 * hg
                b += 30.0 * hg

            diag = x_diag[x] + y_diag
            for center, halfw, kpi, strength, tr, tg, tb in ribbons:
                dist = abs(diag - center)
                if dist < halfw:
                    a = strength * 0.5 * (1.0 + cos(dist * kpi))
                    r, g, b = _blend_rgb(r, g, b, tr, tg, tb, a)

            if y_dot and x_dot[x]:
                ew = edge_ws[x]
                if ew > 0.02:
                    r, g, b = _blend_rgb(r, g, b, 215.0, 225.0, 245.0, 0.08 * ew)

            if y_dpad and x < 280:
                dx = x - 122.0
                rx = dx * c1 - dy1 * s1
                ry = dx * s1 + dy1 * c1
                sd = _sd_dpad(rx, ry, 0.0, 0.0, 74.0, 25.0, 10.0)
                if sd < 2.0:
                    r, g, b = _blend_rgb(r, g, b, 240.0, 236.0, 232.0, 0.075 * _cov(sd, 1.5))
                asd = abs(sd)
                if asd < 2.0:
                    t = 1.0 - asd / 1.8
                    if t > 0.0:
                        r, g, b = _blend_rgb(r, g, b, 235.0, 238.0, 248.0, 0.165 * t)
                cd = hypot(rx, ry) - 14.0
                if cd < 1.5:
                    r, g, b = _blend_rgb(r, g, b, 14.0, 16.0, 24.0, 0.26 * _cov(cd, 1.5))

            if y_btns and x > 560:
                dx = x - 716.0
                rx = dx * c2 - dy2 * s2
                ry = dx * s2 + dy2 * c2
                rr = hypot(rx, ry)
                ring_d = abs(rr - 96.0) - 1.2
                if ring_d < 1.5:
                    r, g, b = _blend_rgb(r, g, b, 220.0, 230.0, 248.0, 0.13 * _cov(ring_d, 1.5))
                ring_d2 = abs(rr - 126.0) - 0.8
                if ring_d2 < 1.5:
                    r, g, b = _blend_rgb(r, g, b, 228.0, 32.0, 56.0, 0.21 * _cov(ring_d2, 1.5))
                bd1 = hypot(rx + 38.0, ry - 16.0) - 31.0
                if bd1 < 2.0:
                    r, g, b = _blend_rgb(r, g, b, 232.0, 238.0, 248.0, 0.08 * _cov(bd1, 1.5))
                if abs(bd1) < 1.8:
                    r, g, b = _blend_rgb(r, g, b, 235.0, 240.0, 250.0, 0.20 * (1.0 - abs(bd1) / 1.8))
                bd2 = hypot(rx - 36.0, ry + 16.0) - 31.0
                if bd2 < 2.0:
                    r, g, b = _blend_rgb(r, g, b, 225.0, 28.0, 52.0, 0.16 * _cov(bd2, 1.5))
                if abs(bd2) < 1.8:
                    r, g, b = _blend_rgb(r, g, b, 238.0, 52.0, 74.0, 0.42 * (1.0 - abs(bd2) / 1.8))

            if y_sparks:
                for sx, sy, sh, sr, sg, sb, sa in y_sparks:
                    if abs(x - sx) <= sh + 1.5:
                        sd = _sd_round_box(x, y, sx, sy, sh, sh, 1.0)
                        if sd < 1.2:
                            r, g, b = _blend_rgb(r, g, b, sr, sg, sb, sa * _cov(sd, 1.2))

            if y_slash and x < 230:
                d1, h1 = _sd_segment(x, y, 42.0, 502.0, 148.0, 396.0)
                if d1 < 4.5:
                    fade = max(0.0, 1.0 - h1)
                    r, g, b = _blend_rgb(r, g, b, 224.0, 28.0, 52.0, 0.82 * (fade ** 0.7) * _cov(d1 - 2.6, 1.2))
                d2, h2 = _sd_segment(x, y, 66.0, 502.0, 158.0, 410.0)
                if d2 < 2.5:
                    fade = max(0.0, 1.0 - h2)
                    r, g, b = _blend_rgb(r, g, b, 238.0, 234.0, 228.0, 0.34 * (fade ** 0.8) * _cov(d2 - 1.0, 1.2))

            pixels[row_off + x] = (r, g, b)
    return pixels


def render_startup(rgba_256, bg_eval):
    """Full-bleed opaque 280x158 LiveArea gate filling the entire Vita frame."""
    w, h = 280, 158
    # Keep visible snake + "Pi Java" (source y=26..229) within y=12..103 so Vita's
    # bottom-center Start button (y~119..150 in 1:1 gate coordinates) never overlaps it.
    lsize = 114
    logo_s = scale_rgba_box(rgba_256, 256, 256, lsize, lsize)
    lx0 = (w - lsize) // 2
    ly0 = 1

    cx = w / 2.0
    motif_y = 60.0
    hypot = math.hypot
    us = [x / (w - 1.0) for x in range(w)]
    pixels = []
    for y in range(h):
        v = y / (h - 1.0)
        ly = y - ly0
        in_y = 0 <= ly < lsize
        lrow = ly * lsize if in_y else 0
        gdy2 = ((y - 36.0) / 86.0) ** 2
        for x in range(w):
            r, g, b = bg_eval(us[x], v)
            sheen = 1.0 - (((x - cx) / 145.0) ** 2 + gdy2)
            if sheen > 0.0:
                r = min(255.0, r + 14.0 * sheen)
                g = min(255.0, g + 13.0 * sheen)
                b = min(255.0, b + 12.0 * sheen)

            if x < 72 and 24 <= y <= 96:
                d_l = _sd_dpad(x, y, 40.0, motif_y, 16.5, 5.5, 2.4)
                if d_l < 1.2:
                    r, g, b = _blend_rgb(r, g, b, 156.0, 156.0, 166.0, 0.24 * _cov(d_l, 1.2))
                if d_l >= 0.0:
                    d_l_hi = _sd_dpad(x - 1.0, y - 1.0, 40.0, motif_y, 16.5, 5.5, 2.4)
                    if d_l_hi < 1.0:
                        r, g, b = _blend_rgb(r, g, b, 255.0, 255.0, 255.0, 0.40 * _cov(d_l_hi, 1.0))

            if x > 206 and 24 <= y <= 96:
                for bx, by, is_r in ((228.0, motif_y + 5.0, False), (246.0, motif_y - 6.0, True)):
                    bd = hypot(x - bx, y - by) - 7.0
                    if bd < 1.2:
                        if is_r:
                            r, g, b = _blend_rgb(r, g, b, 211.0, 16.0, 40.0, 0.24 * _cov(bd, 1.2))
                        else:
                            r, g, b = _blend_rgb(r, g, b, 142.0, 152.0, 170.0, 0.24 * _cov(bd, 1.2))
                    if bd >= 0.0:
                        bd_hi = hypot(x - 1.0 - bx, y - 1.0 - by) - 7.0
                        if bd_hi < 1.0:
                            r, g, b = _blend_rgb(r, g, b, 255.0, 255.0, 255.0, 0.35 * _cov(bd_hi, 1.0))

            if in_y:
                lx = x - lx0
                if 0 <= lx < lsize:
                    fr, fg, fb, fa = logo_s[lrow + lx]
                    if fa > 1e-4:
                        r, g, b = _blend_rgb(r, g, b, fr, fg, fb, fa)

            pixels.append((r, g, b))
    return pixels


def resources():
    logo = read_logo(SOURCE)
    rgba_256, bg_eval = extract_logo_rgba(logo)
    icon_pixels = render_icon0(rgba_256, bg_eval)
    bg_pixels = render_background()
    startup_pixels = render_startup(rgba_256, bg_eval)
    return {
        "icon0.png": adaptive_png(128, 128, icon_pixels),
        "livearea/contents/startup.png": adaptive_png(280, 158, startup_pixels, exact_colors=((206, 161, 169),)),
        "livearea/contents/bg.png": adaptive_png(840, 500, bg_pixels, dither=2.2),
    }


def main():
    for name, data in resources().items():
        target = HERE / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        print("Generated", target.relative_to(HERE), len(data), "bytes")


if __name__ == "__main__":
    main()
