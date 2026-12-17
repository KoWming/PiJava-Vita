#!/usr/bin/env python3
"""Host O2 + ASan/UBSan regression & parity suite for Waves 1-4 Vita performance optimizations:
  Wave 1: Vita GXM 3-slot ring texture (zero fences + exact padding) & p7::Pool::parallel_3way stress.
  Wave 2: PagedStore<T, PageShift> pointer stability, iterators, resize/clear/swap.
  Wave 3: End-to-end M3G SkinnedMesh + World.animate() + descending sortZ parity, AND
          Mascot Capsule Micro3D v3 native C++/NEON/3-Core SMP vs 1-Core vs Pure Java
          bit-exact parity across all 8 triangle shaders, 4 blend modes, sprites, lines, points,
          lighting, toon shading, and environment mapping (plus measured speedup).
  Wave 4: 2D raster_region (all 8 transforms x opaque/alpha/clipped/self-blit),
          division-free raster_primitives::line & source_over, rgb_fill::rectangle,
          all 6 display_filter::render presets, and vita_scanlinesdx::Plan (1-core & 3-core SMP).
"""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

KERNEL_CPP = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "p7_worker.h"
#include "paged_store.h"
#include "raster_region.h"
#include "raster_primitives.h"
#include "rgb_fill.h"
#include "presentation/filters.h"
#include "vita/scanlinesdx.h"
#include "vita/vita_present.h"

static void test_wave1_gxm_ring_and_pool() {
    j2me_present_vita::Presenter p;
    assert(p.init_ring(3));
    assert(p.ring_slots() == 3);
    assert(g_tex_created == 3);
    std::vector<uint32_t> frame(240u * 320u, 0xff112233u);
    std::vector<uint8_t> rgb(240u * 320u * 3u, 0x42u);
    vita_frontend::Rect dst{240.0f, 0.0f, 480.0f, 544.0f};
    for (int f = 0; f < 20; ++f) {
        frame[0] = 0xff000000u | uint32_t(f * 13 + 7);
        frame[240u * 320u - 1u] = 0xff000000u | uint32_t(f * 29 + 3);
        if (f & 1) {
            rgb[0] = uint8_t(f);
            rgb[rgb.size() - 3] = uint8_t(f + 1);
            rgb[rgb.size() - 2] = uint8_t(f + 2);
            rgb[rgb.size() - 1] = uint8_t(f + 3);
            assert(p.upload(rgb, 240, 320));
        } else {
            assert(p.upload_rgba(frame, 240, 320));
        }
        p.draw_view(dst, 0);
        p.on_swap_buffers();
    }
    assert(g_fences == 0);
    assert(g_draws == 20);
    // Verify edge padding pixel written from cached RAM (bottom-right corner at [320][240])
    assert(g_last_drawn != nullptr);
    const unsigned stride_px = g_last_drawn->stride;
    const uint32_t exp_br = 0xff000000u | uint32_t(20u) | (uint32_t(21u) << 8) | (uint32_t(22u) << 16);
    assert(g_last_drawn->data[size_t(319) * stride_px + 240] == exp_br);
    assert(g_last_drawn->data[size_t(320) * stride_px + 239] == exp_br);
    assert(g_last_drawn->data[size_t(320) * stride_px + 240] == exp_br);
    // 2 uploads without swap: 1st uses retired slot (0 fence), 2nd hits in-flight slot (1 fence).
    assert(p.upload_rgba(frame, 240, 320));
    assert(g_fences == 0);
    assert(p.upload_rgba(frame, 240, 320));
    assert(g_fences == 1);
    p.shutdown();
    assert(g_tex_freed == 3);

    // Wave 1: p7::Pool::parallel_3way stress
    p7::pool().start();
    assert(p7::pool().enabled());
    for (int iter = 0; iter < 5000; ++iter) {
        std::atomic<int> mask{0};
        p7::pool().parallel_3way([&](int band) {
            mask.fetch_or(1 << band, std::memory_order_relaxed);
        });
        assert(mask.load() == 7);
    }
    // Mix submit + wait + parallel_3way
    for (int iter = 0; iter < 50; ++iter) {
        std::atomic<int> sum{0};
        uint64_t t1 = p7::pool().submit([&]() { sum.fetch_add(10); });
        uint64_t t2 = p7::pool().submit([&]() { sum.fetch_add(20); });
        p7::pool().wait(t1);
        p7::pool().wait(t2);
        assert(sum.load() == 30);
        p7::pool().parallel_3way([&](int b) { sum.fetch_add(b + 1); });
        assert(sum.load() == 36);
    }
    p7::pool().shutdown();
    std::printf("[UNIT] Wave 1 GXM 3-slot ring & p7 parallel_3way PASS\n");
}

static void test_wave2_paged_store() {
    struct Item {
        int id = 0;
        std::vector<int> payload;
        Item() = default;
        explicit Item(int v) : id(v), payload{v, v * 2} {}
    };
    PagedStore<Item, 4> store;
    std::vector<const Item*> ptrs;
    for (int i = 0; i < 400; ++i) {
        store.emplace_back(i);
        ptrs.push_back(&store[size_t(i)]);
    }
    assert(store.size() == 400);
    for (int i = 0; i < 400; ++i) {
        assert(&store[size_t(i)] == ptrs[size_t(i)]);
        assert(store[size_t(i)].id == i && store[size_t(i)].payload[1] == i * 2);
    }
    int idx = 0;
    for (const auto& it : store) {
        assert(it.id == idx++);
    }
    store.resize(50);
    assert(store.size() == 50);
    assert(&store[49] == ptrs[49]);
    PagedStore<Item, 4> other;
    other.emplace_back(999);
    store.swap(other);
    assert(store.size() == 1 && store[0].id == 999);
    assert(other.size() == 50 && other[49].id == 49);
    other.clear();
    assert(other.empty());
    std::printf("[UNIT] Wave 2 PagedStore PASS\n");
}

// Naive reference oracle for raster_region
static void ref_raster_region(const std::vector<uint8_t>& src, const std::vector<uint8_t>& alpha,
                              int sw, int sh, std::vector<uint8_t>& dst, int dw, int dh,
                              int sx, int sy, int w, int h, int tr, int dx, int dy,
                              const raster_region::Clip& clip) {
    int left = 0, top = 0, right = dw, bottom = dh;
    if (clip.on) {
        left = std::max(left, clip.x); top = std::max(top, clip.y);
        right = std::min(right, clip.x + clip.w); bottom = std::min(bottom, clip.y + clip.h);
    }
    const bool full_id = tr == 0 && sx >= 0 && sy >= 0 && sx + w <= sw && sy + h <= sh &&
                         dx >= left && dy >= top && dx + w <= right && dy + h <= bottom;
    for (int yy = 0; yy < h; ++yy) {
        for (int xx = 0; xx < w; ++xx) {
            const int sxx = sx + xx, syy = sy + yy;
            if (sxx < 0 || syy < 0 || sxx >= sw || syy >= sh) continue;
            int ox = xx, oy = yy;
            if (tr == 1) oy = h - 1 - yy;
            else if (tr == 2) ox = w - 1 - xx;
            else if (tr == 3) { ox = w - 1 - xx; oy = h - 1 - yy; }
            else if (tr == 4) { ox = yy; oy = xx; }
            else if (tr == 5) { ox = h - 1 - yy; oy = xx; }
            else if (tr == 6) { ox = yy; oy = w - 1 - xx; }
            else if (tr == 7) { ox = h - 1 - yy; oy = w - 1 - xx; }
            const int dxx = dx + ox, dyy = dy + oy;
            if (dxx < left || dxx >= right || dyy < top || dyy >= bottom) continue;
            const size_t si = (size_t(syy) * size_t(sw) + size_t(sxx)) * 3u;
            const size_t di = (size_t(dyy) * size_t(dw) + size_t(dxx)) * 3u;
            const unsigned a = alpha.empty() ? 255u : unsigned(alpha[si / 3u]);
            if (a == 0u) continue;
            if (a == 255u) {
                dst[di] = src[si]; dst[di + 1] = src[si + 1]; dst[di + 2] = src[si + 2];
            } else {
                for (int c = 0; c < 3; ++c) {
                    const unsigned v = unsigned(src[si + c]) * a + unsigned(dst[di + c]) * (255u - a);
                    dst[di + c] = full_id ? uint8_t(v >> 8) : uint8_t(v / 255u);
                }
            }
        }
    }
}

static void ref_filter(uint32_t* out, size_t pitch, const uint8_t* src, int w, int h, display_filter::Filter f) {
    using namespace display_filter;
    const auto* dx = f == Filter::ScanlinesDX ? detail::scanlinesdx_gains().data() : nullptr;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            uint32_t c;
            if (f == Filter::Bilinear) c = detail::bilinear(src, w, h, x, y);
            else if (f == Filter::Scale2x) c = detail::scale2x(src, w, h, x, y);
            else {
                const int sx = dx ? int(int64_t(2 * x + 1) * w / (2 * width)) : int(int64_t(x) * w / width);
                const int sy = dx ? int(int64_t(2 * y + 1) * h / (2 * height)) : int(int64_t(y) * h / height);
                c = detail::rgb(src, w, sx, sy);
                if (f == Filter::Lcd) {
                    uint32_t m = 0xff000000u;
                    for (int ch = 0; ch < 3; ++ch) {
                        unsigned v = (c >> (ch * 8)) & 255u;
                        if (ch != x % 3) v = v * 3 / 4;
                        if (y & 1) v = v * 7 / 8;
                        m |= v << (ch * 8);
                    }
                    c = m;
                } else if (f == Filter::Crt && (y & 1)) {
                    c = 0xff000000u | ((c & 255u) * 3 / 4) | ((((c >> 8) & 255u) * 3 / 4) << 8) | ((((c >> 16) & 255u) * 3 / 4) << 16);
                } else if (dx) {
                    c = detail::gain(c, dx[size_t(y & 63) * 48 + x % 48], 4096);
                }
            }
            out[size_t(y) * pitch + size_t(x)] = c;
        }
    }
}

static void test_wave4_2d_and_filters() {
    // 1. raster_region all 8 transforms x opaque/alpha x full/clipped
    const int sw = 53, sh = 41, dw = 97, dh = 83;
    std::vector<uint8_t> src(size_t(sw * sh * 3)), alpha(size_t(sw * sh));
    for (size_t i = 0; i < src.size(); ++i) src[i] = uint8_t((i * 37 + 13) & 255);
    for (size_t i = 0; i < alpha.size(); ++i) {
        int m = int(i % 23);
        alpha[i] = (m < 6) ? 0 : (m < 14 ? 255 : uint8_t((i * 29 + 11) & 255));
    }
    std::vector<uint8_t> empty_a;
    for (int tr = 0; tr < 8; ++tr) {
        for (int use_a = 0; use_a < 2; ++use_a) {
            for (int mode = 0; mode < 2; ++mode) {
                std::vector<uint8_t> d_ref(size_t(dw * dh * 3), 0x42), d_got = d_ref;
                raster_region::Clip clip = mode == 0 ? raster_region::Clip{false, 0, 0, 0, 0}
                                                     : raster_region::Clip{true, 7, 5, 61, 53};
                const int dx = mode == 0 ? 10 : -5, dy = mode == 0 ? 8 : -3;
                const auto& al = use_a ? alpha : empty_a;
                ref_raster_region(src, al, sw, sh, d_ref, dw, dh, 3, 2, 45, 35, tr, dx, dy, clip);
                raster_region::draw(src, al, sw, sh, d_got, dw, dh, 3, 2, 45, 35, tr, dx, dy, clip);
                assert(d_ref == d_got);
            }
        }
    }

    // 2. raster_primitives::line (division-free vs reference division) & source_over
    for (unsigned a = 0; a <= 255; a += 17) {
        for (unsigned c = 0; c <= 255; c += 51) {
            for (unsigned d = 0; d <= 255; d += 51) {
                const uint32_t s = (a << 24) | (c << 16) | (((c + 19) & 255) << 8) | ((c + 73) & 255);
                const uint32_t dst = (d << 16) | (((d + 31) & 255) << 8) | ((d + 97) & 255);
                const uint32_t got = raster_primitives::source_over(s, dst, true);
                uint32_t exp = 0;
                if (a == 255) exp = s & 0xffffff;
                else if (a == 0) exp = dst & 0xffffff;
                else {
                    for (int sh2 = 0; sh2 <= 16; sh2 += 8) {
                        unsigned v = ((s >> sh2) & 255) * a + ((dst >> sh2) & 255) * (255 - a);
                        exp |= (v / 255) << sh2;
                    }
                }
                assert(got == exp);
            }
        }
    }
    const int lw = 64, lh = 64;
    std::vector<uint8_t> lp_got(size_t(lw * lh * 3), 0), lp_ref(size_t(lw * lh * 3), 0);
    uint32_t rng = 0x12345678u;
    auto rnd = [&]() -> int { rng = rng * 1664525u + 1013904223u; return int(rng >> 16) - 32768; };
    for (int t = 0; t < 200; ++t) {
        const int64_t x0 = rnd() % 140 - 40, y0 = rnd() % 140 - 40;
        const int64_t x1 = rnd() % 140 - 40, y1 = rnd() % 140 - 40;
        const uint32_t col = uint32_t(t * 977 + 0x102030u) & 0xffffffu;
        const bool dot = (t & 1) != 0;
        raster_primitives::Surface sg{lp_got, lw, lh, {4, 6, 58, 60}, nullptr, 255};
        raster_primitives::Surface sr{lp_ref, lw, lh, {4, 6, 58, 60}, nullptr, 255};
        raster_primitives::line(sg, x0, y0, x1, y1, col, dot);
        // Independent division oracle
        int64_t ax0 = x0, ay0 = y0, ax1 = x1, ay1 = y1;
        int64_t dx = std::abs(ax1 - ax0), dy = std::abs(ay1 - ay0);
        bool swp = dy > dx;
        if (swp) { std::swap(ax0, ay0); std::swap(ax1, ay1); std::swap(dx, dy); }
        int64_t sx = ax0 < ax1 ? 1 : -1, sy = ay0 < ay1 ? 1 : -1;
        auto b = sr.bounds();
        int64_t lo = swp ? b.top : b.left, hi = swp ? b.bottom : b.right;
        int64_t bg = std::max<int64_t>(0, sx > 0 ? lo - ax0 : ax0 - hi + 1);
        int64_t en = std::min<int64_t>(dx, sx > 0 ? hi - 1 - ax0 : ax0 - lo);
        for (int64_t i = bg; i <= en; ++i) {
            uint64_t mn = dx ? (uint64_t(i) * uint64_t(dy) + uint64_t(dx / 2)) / uint64_t(dx) : 0;
            int64_t xx = ax0 + sx * i, yy = ay0 + sy * int64_t(mn);
            if (!dot || !(i & 1)) { if (swp) sr.put(yy, xx, col); else sr.put(xx, yy, col); }
        }
    }
    assert(lp_got == lp_ref);

    // 3. rgb_fill::rectangle
    std::vector<uint8_t> fb(40u * 30u * 3u, 0);
    rgb_fill::rectangle(fb.data() + (3u * 40u + 5u) * 3u, 40u * 3u, 27, 15, 0xAB, 0xCD, 0xEF);
    for (int y = 0; y < 30; ++y) for (int x = 0; x < 40; ++x) {
        size_t o = (size_t(y) * 40u + size_t(x)) * 3u;
        bool in = x >= 5 && x < 32 && y >= 3 && y < 18;
        assert(fb[o] == (in ? 0xAB : 0) && fb[o + 1] == (in ? 0xCD : 0) && fb[o + 2] == (in ? 0xEF : 0));
    }

    // 4. All 6 display_filter::render presets + vita_scanlinesdx::Plan (1-core & 3-core SMP)
    const int fw = 240, fh = 320;
    std::vector<uint8_t> fsrc(size_t(fw * fh * 3));
    for (size_t i = 0; i < fsrc.size(); ++i) fsrc[i] = uint8_t((i * 53 + 7) & 255);
    std::vector<uint32_t> o_ref(size_t(display_filter::width) * size_t(display_filter::height));
    std::vector<uint32_t> o_got(o_ref.size());
    for (int fi = 0; fi < display_filter::count; ++fi) {
        auto f = static_cast<display_filter::Filter>(fi);
        ref_filter(o_ref.data(), display_filter::width, fsrc.data(), fw, fh, f);
        display_filter::render(o_got.data(), display_filter::width, fsrc.data(), fw, fh, f);
        assert(o_ref == o_got);
    }
    vita_scanlinesdx::Plan plan;
    ref_filter(o_ref.data(), display_filter::width, fsrc.data(), fw, fh, display_filter::Filter::ScanlinesDX);
    assert(plan.render(o_got.data(), display_filter::width, fsrc.data(), fw, fh));
    assert(o_ref == o_got);
    // Test 3-core SMP vita_scanlinesdx::Plan
    p7::pool().start();
    std::fill(o_got.begin(), o_got.end(), 0u);
    assert(plan.render(o_got.data(), display_filter::width, fsrc.data(), fw, fh));
    assert(o_ref == o_got);
    p7::pool().shutdown();
    std::printf("[UNIT] Wave 4 2D blitters, line, rgb_fill & all 6 display filters (1-core & 3-core SMP) PASS\n");
}

int main() {
    test_wave1_gxm_ring_and_pool();
    test_wave2_paged_store();
    test_wave4_2d_and_filters();
    std::printf("ALL_KERNEL_WAVES_PASS\n");
    return 0;
}
"""

WAVE3_JAVA = r"""
package org.pijava.wave3;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.midlet.MIDlet;
import javax.microedition.m3g.AnimationController;
import javax.microedition.m3g.AnimationTrack;
import javax.microedition.m3g.Appearance;
import javax.microedition.m3g.Background;
import javax.microedition.m3g.Camera;
import javax.microedition.m3g.CompositingMode;
import javax.microedition.m3g.Graphics3D;
import javax.microedition.m3g.Group;
import javax.microedition.m3g.KeyframeSequence;
import javax.microedition.m3g.Light;
import javax.microedition.m3g.Material;
import javax.microedition.m3g.Mesh;
import javax.microedition.m3g.PolygonMode;
import javax.microedition.m3g.SkinnedMesh;
import javax.microedition.m3g.Transform;
import javax.microedition.m3g.TriangleStripArray;
import javax.microedition.m3g.VertexArray;
import javax.microedition.m3g.VertexBuffer;
import javax.microedition.m3g.World;

public class Wave3Harness extends MIDlet {
    public static int passed = 0, failed = 0;
    public static int skinChecksum = 0;
    public static int sortChecksum = 0;
    public static int micro3dChecksum = 0;

    private static void check(boolean c, String tag) {
        if (c) passed++;
        else { failed++; System.out.println("FAIL:" + tag); }
    }

    private static int checksumImg(Image img) {
        int w = img.getWidth(), h = img.getHeight();
        int[] rgb = new int[w * h];
        img.getRGB(rgb, 0, w, 0, 0, w, h);
        int hsh = 0x811c9dc5;
        for (int i = 0; i < rgb.length; i++) {
            hsh ^= (rgb[i] & 0x00ffffff);
            hsh *= 16777619;
        }
        return hsh;
    }

    // Build an 8-bit indexed uncompressed BMP (model or sphere envmap)
    private static byte[] makeBmp(int w, int h, boolean env) {
        int stride = (w + 3) & ~3;
        int palOff = 54;
        int pixOff = palOff + 256 * 4;
        byte[] b = new byte[pixOff + stride * h];
        b[0] = 'B'; b[1] = 'M';
        putLE32(b, 2, b.length);
        putLE32(b, 10, pixOff);
        putLE32(b, 14, 40);
        putLE32(b, 18, w);
        putLE32(b, 22, h);
        b[26] = 1; b[28] = 8;
        putLE32(b, 46, 256);
        for (int i = 0; i < 256; i++) {
            int p = palOff + i * 4;
            if (i == 0) {
                b[p] = 0; b[p + 1] = 0; b[p + 2] = 0;
            } else if (env) {
                int v = (i * 3) & 255;
                b[p] = (byte)(v / 2); b[p + 1] = (byte)(v * 3 / 4); b[p + 2] = (byte)v;
            } else {
                b[p] = (byte)((i * 7 + 20) & 255);
                b[p + 1] = (byte)((i * 11 + 40) & 255);
                b[p + 2] = (byte)((i * 5 + 60) & 255);
            }
        }
        for (int y = 0; y < h; y++) {
            int row = pixOff + (h - 1 - y) * stride;
            for (int x = 0; x < w; x++) {
                int idx = ((x * 5 + y * 7) % 255) + 1;
                if (((x + y) & 15) == 0) idx = 0; // exercises colorkey & firstColorIsBlack!
                b[row + x] = (byte) idx;
            }
        }
        return b;
    }

    private static void putLE32(byte[] b, int off, int v) {
        b[off] = (byte)(v & 255); b[off + 1] = (byte)((v >> 8) & 255);
        b[off + 2] = (byte)((v >> 16) & 255); b[off + 3] = (byte)((v >> 24) & 255);
    }

    // 1) M3G SkinnedMesh + World.animate() across 5 frames (exercises frame-1 duplicate + frames 2..5 native skinning)
    private static void runSkinnedMesh() {
        Image img = Image.createImage(128, 128);
        Graphics g = img.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();

        short[] pos = new short[] {
            -100, -100, 0,   100, -100, 0,   -100, 0, 0,   100, 0, 0,
            -100,  100, 0,   100,  100, 0
        };
        byte[] nrm = new byte[] {
            0, 0, 127,  0, 0, 127,  0, 0, 127,  0, 0, 127,  0, 0, 127,  0, 0, 127
        };
        VertexArray pva = new VertexArray(6, 3, 2); pva.set(0, 6, pos);
        VertexArray nva = new VertexArray(6, 3, 1); nva.set(0, 6, nrm);
        VertexBuffer vb = new VertexBuffer();
        vb.setPositions(pva, 0.01f, new float[]{0f, 0f, 0f});
        vb.setNormals(nva);
        vb.setDefaultColor(0xff44cc88);

        TriangleStripArray tris = new TriangleStripArray(0, new int[]{6});
        Appearance app = new Appearance();
        PolygonMode pm = new PolygonMode(); pm.setCulling(PolygonMode.CULL_NONE); app.setPolygonMode(pm);
        Material mat = new Material();
        mat.setColor(Material.DIFFUSE, 0xff55cc99);
        mat.setColor(Material.AMBIENT, 0xff224433);
        app.setMaterial(mat);

        Group skel = new Group();
        Group boneA = new Group();
        Group boneB = new Group();
        boneB.setTranslation(0f, 0.5f, 0f);
        boneA.addChild(boneB);
        skel.addChild(boneA);

        // Animate boneB rotation via KeyframeSequence + AnimationTrack
        KeyframeSequence ks = new KeyframeSequence(2, 4, KeyframeSequence.SLERP);
        ks.setKeyframe(0, 0, new float[]{0f, 0f, 0f, 1f});
        ks.setKeyframe(1, 100, new float[]{0f, 0f, 0.3826834f, 0.9238795f});
        ks.setDuration(100);
        AnimationController ctl = new AnimationController();
        AnimationTrack trk = new AnimationTrack(ks, AnimationTrack.ORIENTATION);
        trk.setController(ctl);
        boneB.addAnimationTrack(trk);

        SkinnedMesh sm = new SkinnedMesh(vb, tris, app, skel);
        sm.addTransform(boneA, 10, 0, 4);
        sm.addTransform(boneB, 20, 2, 4);

        World world = new World();
        Camera cam = new Camera();
        cam.setPerspective(55f, 1f, 0.5f, 50f);
        cam.setTranslation(0f, 0f, 4.5f);
        world.addChild(cam);
        world.setActiveCamera(cam);
        Light light = new Light();
        light.setMode(Light.DIRECTIONAL);
        light.setColor(0xffffff);
        light.setIntensity(1.0f);
        world.addChild(light);
        world.addChild(sm);
        Background bg = new Background(); bg.setColor(0xff101824); world.setBackground(bg);

        int acc = 0;
        for (int f = 0; f < 5; f++) {
            world.animate(f * 25);
            g3d.bindTarget(g, true, Graphics3D.TRUE_COLOR);
            try { g3d.render(world); } finally { g3d.releaseTarget(); }
            acc ^= checksumImg(img) * (f + 1);
        }
        skinChecksum = acc;
        check(skinChecksum != 0, "skin_nonzero");
    }

    // 2) M3G sortZ descending order on overlapping translucent triangles (verifies P0 fix vs Java!)
    private static void runSortZOrder() {
        Image img = Image.createImage(96, 96);
        Graphics g = img.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();
        // 3 overlapping translucent triangles at distinct Z in ONE submesh
        short[] pos = new short[] {
            -80, -80,  -50,   80, -80,  -50,   0, 80,  -50,
            -70, -70, -150,   70, -70, -150,   0, 70, -150,
            -60, -60, -100,   60, -60, -100,   0, 60, -100
        };
        byte[] cols = new byte[] {
            (byte)220, (byte)40,  (byte)40,  (byte)128,
            (byte)220, (byte)40,  (byte)40,  (byte)128,
            (byte)220, (byte)40,  (byte)40,  (byte)128,
            (byte)40,  (byte)220, (byte)40,  (byte)128,
            (byte)40,  (byte)220, (byte)40,  (byte)128,
            (byte)40,  (byte)220, (byte)40,  (byte)128,
            (byte)40,  (byte)60,  (byte)230, (byte)128,
            (byte)40,  (byte)60,  (byte)230, (byte)128,
            (byte)40,  (byte)60,  (byte)230, (byte)128
        };
        VertexArray pva = new VertexArray(9, 3, 2); pva.set(0, 9, pos);
        VertexArray cva = new VertexArray(9, 4, 1); cva.set(0, 9, cols);
        VertexBuffer vb = new VertexBuffer();
        vb.setPositions(pva, 0.01f, null);
        vb.setColors(cva);
        TriangleStripArray tris = new TriangleStripArray(0, new int[]{3, 3, 3});
        Appearance app = new Appearance();
        PolygonMode pm = new PolygonMode(); pm.setCulling(PolygonMode.CULL_NONE); app.setPolygonMode(pm);
        CompositingMode cm = new CompositingMode();
        cm.setBlending(CompositingMode.ALPHA);
        cm.setDepthTestEnable(false);
        cm.setDepthWriteEnable(false);
        app.setCompositingMode(cm);

        Camera cam = new Camera();
        cam.setPerspective(60f, 1f, 0.1f, 50f);
        Transform camTr = new Transform(); camTr.postTranslate(0f, 0f, 3.0f);
        Background bg = new Background(); bg.setColor(0xff080c12);

        g3d.bindTarget(g, true, 0);
        try {
            g3d.setCamera(cam, camTr);
            g3d.clear(bg);
            g3d.render(vb, tris, app, null);
        } finally {
            g3d.releaseTarget();
        }
        sortChecksum = checksumImg(img);
        check(sortChecksum != 0, "sort_nonzero");
    }

    // 3) Micro3D v3 full matrix: all 8 triangle shaders (T, TL, TE, TLE, C, CL, CE, CLE)
    //    x all 4 blend modes (normal, half, add, sub) x colorkey x toon x sprites x lines x points
    private static void runMicro3DMatrix(Graphics screenG, int iterations) {
        com.mascotcapsule.micro3d.v3.Graphics3D m3 = new com.mascotcapsule.micro3d.v3.Graphics3D();
        com.mascotcapsule.micro3d.v3.Texture modelTex = new com.mascotcapsule.micro3d.v3.Texture(makeBmp(32, 32, false), true);
        com.mascotcapsule.micro3d.v3.Texture sphereTex = new com.mascotcapsule.micro3d.v3.Texture(makeBmp(32, 32, true), false);
        com.mascotcapsule.micro3d.v3.FigureLayout layout = new com.mascotcapsule.micro3d.v3.FigureLayout();
        layout.setCenter(120, 160);
        layout.setPerspective(10, 4000, 512);
        com.mascotcapsule.micro3d.v3.AffineTrans af = new com.mascotcapsule.micro3d.v3.AffineTrans(
            4096, 0, 0, 0,
            0, 4096, 0, 0,
            0, 0, 4096, 420
        );
        layout.setAffineTrans(af);

        com.mascotcapsule.micro3d.v3.Light light = new com.mascotcapsule.micro3d.v3.Light(
            new com.mascotcapsule.micro3d.v3.Vector3D(1200, -1800, -3400), 3600, 700
        );
        int[] blends = new int[] {
            com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_NORMAL,
            com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_HALF,
            com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_ADD,
            com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_SUB
        };
        int[] uvs = new int[] { 0, 0, 31, 0, 31, 31, 0, 31 };
        int[] normsPerVtx = new int[] { 2000, 1500, -3000, -2500, 1000, -2800, 0, -2800, -2500, 1200, -1000, -3200 };
        int[] normsPerFace = new int[] { 1000, 1000, -3600 };
        int[] cols = new int[] { 0xffd06030 };
        int[] empty = new int[0];

        screenG.setColor(0x182436);
        screenG.fillRect(0, 0, 240, 320);

        for (int it = 0; it < iterations; it++) {
            m3.bind(screenG);
            try {
                // Submit 32 quads (64 triangles) covering all 8 shaders x 4 blend modes + colorkey
                for (int b = 0; b < 4; b++) {
                    for (int mode = 0; mode < 8; mode++) {
                        boolean isTex = (mode & 1) != 0;
                        boolean isLit = (mode & 2) != 0;
                        boolean isSmooth = (mode & 2) != 0 && ((mode & 4) == 0 || b >= 2);
                        boolean isEnv = (mode & 4) != 0;
                        int bx = -110 + mode * 28 + ((it & 3) * 2);
                        int by = -130 + b * 64;
                        int bz = (b * 8 + mode) * 4;
                        int[] verts = new int[] {
                            bx, by, bz,
                            bx + 36, by + 4, bz + 8,
                            bx + 32, by + 56, bz - 4,
                            bx - 4, by + 52, bz + 12
                        };
                        com.mascotcapsule.micro3d.v3.Effect3D efx = new com.mascotcapsule.micro3d.v3.Effect3D(
                            isLit ? light : null,
                            (b == 1 && mode == 6) ? com.mascotcapsule.micro3d.v3.Effect3D.TOON_SHADING
                                                  : com.mascotcapsule.micro3d.v3.Effect3D.NORMAL_SHADING,
                            true,
                            isEnv ? sphereTex : null
                        );
                        int cmd = com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_QUADS | blends[b];
                        if (isTex) {
                            cmd |= com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_TEXURE_COORD;
                            if ((b & 1) == 1) cmd |= com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_COLORKEY;
                        } else {
                            cmd |= com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_COLOR_PER_COMMAND;
                        }
                        if (isLit) {
                            cmd |= com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_LIGHTING;
                            cmd |= isSmooth ? com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_NORMAL_PER_VERTEX
                                            : com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_NORMAL_PER_FACE;
                        }
                        if (isEnv && isLit) cmd |= com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_SPHERE_MAP;
                        m3.renderPrimitives(
                            isTex ? modelTex : null, 0, 0, layout, efx, cmd, 1,
                            verts,
                            isLit ? (isSmooth ? normsPerVtx : normsPerFace) : empty,
                            isTex ? uvs : empty,
                            isTex ? empty : cols
                        );
                    }
                }
                // Points, Lines, and Rotated Point Sprites
                com.mascotcapsule.micro3d.v3.Effect3D plain = new com.mascotcapsule.micro3d.v3.Effect3D(null, 0, true, null);
                int[] pts = new int[] { -80, -80, 0,  0, 0, 10,  80, 80, 20 };
                int[] pcols = new int[] { 0xffff0000, 0xff00ff00, 0xff0088ff };
                m3.renderPrimitives(null, 0, 0, layout, plain,
                    com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_POINTS |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_COLOR_PER_FACE |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_ADD,
                    3, pts, empty, empty, pcols);
                int[] lns = new int[] { -90, -100, 0, 90, 100, 10,  -90, 100, 5, 90, -100, 15 };
                int[] lcols = new int[] { 0xffffff00, 0xff00ffff };
                m3.renderPrimitives(null, 0, 0, layout, plain,
                    com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_LINES |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_COLOR_PER_FACE |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_HALF,
                    2, lns, empty, empty, lcols);
                int[] sprV = new int[] { -40, 20, 10,  50, -30, 20 };
                int[] sprP = new int[] {
                    40, 40, 256, 0, 0, 31, 31, com.mascotcapsule.micro3d.v3.Graphics3D.POINT_SPRITE_PIXEL_SIZE,
                    48, 36, 768, 0, 0, 31, 31, com.mascotcapsule.micro3d.v3.Graphics3D.POINT_SPRITE_PIXEL_SIZE
                };
                m3.renderPrimitives(modelTex, 0, 0, layout, plain,
                    com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_POINT_SPRITES |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_POINT_SPRITE_PARAMS_PER_VERTEX |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_COLORKEY |
                    com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_BLEND_NORMAL,
                    2, sprV, empty, sprP, empty);
                m3.flush();
            } finally {
                m3.release(screenG);
            }
        }
        m3.dispose();
    }

    public static int benchIters = 1;
    protected void startApp() {
        Display.getDisplay(this).setCurrent(new Canvas() {
            protected void paint(Graphics g) {
                runSkinnedMesh();
                runSortZOrder();
                runMicro3DMatrix(g, benchIters);
            }
        });
    }
    protected void pauseApp() {}
    protected void destroyApp(boolean u) {}
}
"""

WAVE3_DRIVER_CPP = r"""
#define main j2mevm_main_unused
#include "j2mevm.cpp"
#undef main

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static uint32_t fnv(const uint8_t* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static int read_static_i(const std::string& cls, const std::string& fld) {
    int cid = ensure_class(cls);
    if (cid < 0) return -999;
    Field* f = find_field(cid, fld, "I");
    if (!f || !f->is_static) return -999;
    return VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].i;
}

static void write_static_i(const std::string& cls, const std::string& fld, int val) {
    int cid = ensure_class(cls);
    if (cid < 0) return;
    Field* f = find_field(cid, fld, "I");
    if (f && f->is_static) VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].i = val;
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string jar = argv[1];
    const std::string mode = argv[2]; // "ref", "cand1", "cand3"
    const int iters = std::atoi(argv[3]);

    const bool is_ref = (mode == "ref");
    const bool use_p7 = (mode == "cand3");
    setenv("J2ME_P7_WORKER", use_p7 ? "1" : "0", 1);
    setenv("J2ME_M3G_SUBMESH242", is_ref ? "0" : "1", 1);
    setenv("J2ME_M3G_HALF_FUSED", is_ref ? "0" : "1", 1);
    setenv("J2ME_M3G_BATCH4_REFERENCE", is_ref ? "1" : "0", 1);
    setenv("J2ME_M3G_BATCH5_REFERENCE", is_ref ? "1" : "0", 1);
    setenv("J2ME_M3G_PRIMITIVE_FILL_REFERENCE", is_ref ? "1" : "0", 1);
    setenv("J2ME_MICRO3D_NATIVE_REFERENCE", is_ref ? "1" : "0", 1);

    std::vector<uint8_t> jbytes;
    if (!read_whole(jar, jbytes)) return 10;
    const std::string id = rms_jar_identity(jbytes.data(), jbytes.size());
    std::string err;
    if (!unzip(jbytes, VMS_CL(g_jar_files), err)) return 11;
    load_props();
    std::string main_cls = manifest_midlet();
    for (char& c : main_cls) if (c == '.') c = '/';
    configure_runtime_diagnostics();
    VMS_CL(g_classpath).clear();
    VMS_CL(g_classpath).push_back("romfs/classes");
    VMS_RS(g_screen_w) = 240;
    VMS_RS(g_screen_h) = 320;
    VMS_RS(g_fb).assign(240u * 320u * 3u, 0);
    launch_class(main_cls, id, false);

    const bool fast = !is_ref;
    VMS_RS(m3g_primitive_fill).reference = is_ref;
    VMS_RS(m3g_primitive_fill).enabled = fast;
    VMS_RS(g_m3g_submesh242_enabled) = fast;
    m3g_batch4::clear_enabled = fast;
    m3g_submesh242::near_clip_enabled = fast;
    m3g_submesh242::base208_enabled = fast;
    m3g_batch4::frontend_enabled = fast;
    m3g_batch4::leaf5_enabled = fast;
    m3g_batch4::scene5_enabled = fast;
    m3g_row240::m3g_half_fused::batch5_raster_enabled = fast;
    micro3d_native::enabled = fast;
    micro3d_native::parallel_enabled = use_p7;
    micro3d_native::stats = {};
    m3g_batch4::stats = {};

    write_static_i("org/pijava/wave3/Wave3Harness", "benchIters", iters);
    const auto t0 = std::chrono::steady_clock::now();
    VMS_RS(g_repaint) = true;
    repaint_current();
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    const std::string cls = "org/pijava/wave3/Wave3Harness";
    const int passed = read_static_i(cls, "passed");
    const int failed = read_static_i(cls, "failed");
    const int skin = read_static_i(cls, "skinChecksum");
    const int sortz = read_static_i(cls, "sortChecksum");
    const uint32_t fb_hash = fnv(VMS_RS(g_fb).data(), VMS_RS(g_fb).size());

    std::printf("WAVE3 mode=%s ms=%.2f passed=%d failed=%d skin=%08x sortz=%08x fb=%08x "
                "skin_hits=%llu skin_blends=%llu anim_hits=%llu "
                "m3d_flush=%llu/%llu m3d_par=%llu m3d_sort=%llu m3d_vtx=%llu m3d_lit=%llu\n",
                mode.c_str(), ms, passed, failed, skin, sortz, fb_hash,
                (unsigned long long)m3g_batch4::stats.skin_hits,
                (unsigned long long)m3g_batch4::stats.skin_blends,
                (unsigned long long)m3g_batch4::stats.animate_hits,
                (unsigned long long)micro3d_native::stats.flush_hits,
                (unsigned long long)micro3d_native::stats.flush_fallbacks,
                (unsigned long long)micro3d_native::stats.flush_parallel,
                (unsigned long long)micro3d_native::stats.sort_hits,
                (unsigned long long)micro3d_native::stats.vtx_hits,
                (unsigned long long)micro3d_native::stats.light_hits);
    if (failed != 0 || passed < 2) return 20;
    if (fast) {
        if (m3g_batch4::stats.skin_hits == 0 || m3g_batch4::stats.skin_blends == 0 ||
            m3g_batch4::stats.animate_hits == 0) {
            std::fprintf(stderr, "FAIL SkinnedMesh/animate native path not hit!\n");
            return 21;
        }
        if (micro3d_native::stats.flush_hits == 0 || micro3d_native::stats.flush_fallbacks != 0 ||
            micro3d_native::stats.sort_hits == 0 || micro3d_native::stats.vtx_hits == 0 ||
            micro3d_native::stats.light_hits == 0) {
            std::fprintf(stderr, "FAIL Micro3D native path incomplete!\n");
            return 22;
        }
        if (use_p7 && micro3d_native::stats.flush_parallel == 0) {
            std::fprintf(stderr, "FAIL Micro3D 3-core SMP did not trigger!\n");
            return 23;
        }
    }
    return 0;
}
"""


def build_wave3_jar(stage: Path) -> Path:
    src = stage / "java" / "org" / "pijava" / "wave3" / "Wave3Harness.java"
    cls = stage / "classes"
    src.parent.mkdir(parents=True)
    cls.mkdir(parents=True)
    src.write_text(WAVE3_JAVA, encoding="utf-8")
    boot = ROOT / "romfs" / "classes"
    subprocess.run(
        ["javac", "-source", "8", "-target", "8", "-encoding", "UTF-8",
         "-bootclasspath", str(boot), "-classpath", str(boot),
         "-d", str(cls), str(src)],
        check=True,
    )
    jar = stage / "Wave3.jar"
    mf = (
        "Manifest-Version: 1.0\r\n"
        "MIDlet-Name: Wave3\r\n"
        "MIDlet-Version: 1.0.0\r\n"
        "MIDlet-Vendor: PiJava\r\n"
        "MIDlet-1: Wave3, , org.pijava.wave3.Wave3Harness\r\n"
        "MicroEdition-Profile: MIDP-2.0\r\n"
        "MicroEdition-Configuration: CLDC-1.1\r\n"
    ).encode("ascii")
    with zipfile.ZipFile(jar, "w", compression=zipfile.ZIP_STORED) as z:
        z.writestr("META-INF/MANIFEST.MF", mf)
        for p in sorted(cls.rglob("*.class")):
            z.write(p, p.relative_to(cls).as_posix())
    return jar


def parse_kv(line: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for tok in line.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="pijava-perf-waves-") as td:
        tmp = Path(td)
        # Part 1: Fast Waves 1/2/4 kernel suite under O2 AND fatal ASan/UBSan
        (tmp / "vita2d.h").write_text(
            r"""#pragma once
#include <cstdint>
#include <vector>
struct vita2d_texture {
    unsigned w, h, stride;
    std::vector<uint32_t> data;
};
inline int g_tex_created = 0, g_tex_freed = 0, g_fences = 0, g_draws = 0;
inline const vita2d_texture* g_last_drawn = nullptr;
inline vita2d_texture* vita2d_create_empty_texture_format(unsigned w, unsigned h, int) {
    ++g_tex_created;
    auto* t = new vita2d_texture{w, h, (w + 15u) & ~15u, {}};
    t->data.assign(size_t(t->stride) * size_t(h), 0xDEADBEEFu);
    return t;
}
inline void vita2d_free_texture(vita2d_texture* t) { ++g_tex_freed; delete t; }
inline void vita2d_texture_set_filters(vita2d_texture*, int, int) {}
inline void* vita2d_texture_get_datap(const vita2d_texture* t) { return const_cast<uint32_t*>(t->data.data()); }
inline unsigned vita2d_texture_get_stride(const vita2d_texture* t) { return t->stride * 4u; }
inline void vita2d_wait_rendering_done() { ++g_fences; }
inline void vita2d_clear_screen() {}
inline void vita2d_draw_texture_scale(const vita2d_texture* t, float, float, float, float) { ++g_draws; g_last_drawn = t; }
inline void vita2d_draw_texture_part_scale(const vita2d_texture* t, float, float, float, float, float, float, float, float) { ++g_draws; g_last_drawn = t; }
inline void vita2d_draw_texture_part_scale_rotate(const vita2d_texture* t, float, float, float, float, float, float, float, float, float) { ++g_draws; g_last_drawn = t; }
#define SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR 0
#define SCE_GXM_TEXTURE_FILTER_POINT 0
#define SCE_GXM_TEXTURE_FILTER_LINEAR 1
""",
            encoding="utf-8",
        )
        kcpp = tmp / "kernels.cpp"
        kcpp.write_text(KERNEL_CPP, encoding="utf-8")
        for label, flags in [
            ("O2", ["-O2"]),
            ("ASAN", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]),
        ]:
            kbin = tmp / f"kernels_{label}"
            subprocess.run(
                ["g++", "-std=gnu++17", f"-I{tmp}", f"-I{ROOT / 'src'}", *flags, str(kcpp), "-lm", "-lpthread", "-o", str(kbin)],
                check=True,
            )
            r = subprocess.run([str(kbin)], check=True, capture_output=True, text=True)
            print(f"[KERNELS {label}]\n{r.stdout.strip()}")
            assert "ALL_KERNEL_WAVES_PASS" in r.stdout

        # Part 2: Full VM Wave 3 end-to-end M3G SkinnedMesh + sortZ + Micro3D v3 (ref vs 1-core vs 3-core SMP)
        jar = build_wave3_jar(tmp)
        puff_o = tmp / "puff.o"
        subprocess.run(["gcc", "-O2", "-c", str(ROOT / "src" / "puff.c"), "-o", str(puff_o)], check=True)
        dcpp = tmp / "wave3_driver.cpp"
        dcpp.write_text(WAVE3_DRIVER_CPP, encoding="utf-8")
        dbin = tmp / "wave3_driver"
        subprocess.run(
            ["g++", "-std=gnu++17", "-fno-exceptions", "-O2", "-ffp-contract=off",
             '-DJ2ME_VERSION="wave3-test"', "-DJ2ME_ENABLE_JIT=0", "-DJ2ME_ENABLE_FFMPEG=0",
             f"-I{ROOT / 'src'}", str(dcpp), str(puff_o), "-lm", "-lpthread", "-o", str(dbin)],
            check=True,
        )

        results: dict[str, dict[str, str]] = {}
        for mode in ("ref", "cand1", "cand3"):
            r = subprocess.run([str(dbin), str(jar), mode, "3"], cwd=str(ROOT), check=True, capture_output=True, text=True)
            line = [ln for ln in r.stdout.splitlines() if ln.startswith("WAVE3 ")][-1]
            print(line)
            results[mode] = parse_kv(line)

        for key in ("skin", "sortz", "fb"):
            v_ref = results["ref"][key]
            v_c1 = results["cand1"][key]
            v_c3 = results["cand3"][key]
            assert v_ref == v_c1 == v_c3, f"Parity mismatch on {key}: ref={v_ref} cand1={v_c1} cand3={v_c3}"

        ms_ref = float(results["ref"]["ms"])
        ms_c1 = float(results["cand1"]["ms"])
        ms_c3 = float(results["cand3"]["ms"])
        print(f"WAVE3_BIT_EXACT_PARITY_PASS speedup_1core={ms_ref / max(ms_c1, 0.01):.2f}x speedup_3core={ms_ref / max(ms_c3, 0.01):.2f}x")
    print("ALL_VITA_PERF_WAVES_TESTS_PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
