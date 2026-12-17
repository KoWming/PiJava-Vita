#!/usr/bin/env python3
"""HOST O2 + fatal ASan/UBSan verification for APP 00.67 Plan A:
  Stage 1: 4 upstream Fit41 M3G correctness fixes (near==far + Batch 4 mirror,
           setLight bounds + Transform copy, setLight(null) + m3g_lighting242,
           render queue growth > 64 preserving earlier items) with 0-diff parity
           between Pure Java and Batch 4/5 native paths.
  Stage 2: Upstream MascotME Micro3D (com.mascotcapsule.micro3d.v3) full
           rendering, BMP Texture, clip, reused oversized frameBuffer, alpha
           plane preservation, invalid-arg guards, and bit-exact + resver-exact
           parity between NEON prefix copy and scalar fallback.
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

HARNESS_JAVA = r"""
package org.pijava.compat67;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.midlet.MIDlet;
import javax.microedition.m3g.Appearance;
import javax.microedition.m3g.Background;
import javax.microedition.m3g.Camera;
import javax.microedition.m3g.CompositingMode;
import javax.microedition.m3g.Graphics3D;
import javax.microedition.m3g.Light;
import javax.microedition.m3g.Material;
import javax.microedition.m3g.Mesh;
import javax.microedition.m3g.PolygonMode;
import javax.microedition.m3g.Transform;
import javax.microedition.m3g.TriangleStripArray;
import javax.microedition.m3g.VertexArray;
import javax.microedition.m3g.VertexBuffer;
import javax.microedition.m3g.World;

public class Compat67Harness extends MIDlet {
    public static int passed = 0;
    public static int failed = 0;
    public static int m3gNearFarChecksum = 0;
    public static int m3gNullLightChecksum = 0;
    public static int m3gQueue75Checksum = 0;
    public static int micro3dScreenChecksum = 0;
    public static int micro3dClipImgChecksum = 0;
    public static Image lastM3gQueueImage = null;
    public static Image lastMicro3dImage = null;
    public static Graphics lastScreenG = null;

    private static void check(boolean cond, String tag) {
        if (cond) {
            passed++;
        } else {
            failed++;
            System.out.println("FAIL:" + tag);
        }
    }

    private static int checksumPixels(int[] rgb) {
        int h = 0x811c9dc5;
        for (int i = 0; i < rgb.length; i++) {
            h ^= (rgb[i] & 0x00FFFFFF);
            h *= 16777619;
        }
        return h;
    }

    private static Mesh makeQuadMesh(float x0, float y0, float x1, float y1,
                                     float z0, float z1, int argb,
                                     boolean withNormals, Material mat) {
        short[] pos = new short[] {
            (short) Math.round(x0 * 100f), (short) Math.round(y0 * 100f), (short) Math.round(z0 * 100f),
            (short) Math.round(x1 * 100f), (short) Math.round(y0 * 100f), (short) Math.round(z1 * 100f),
            (short) Math.round(x0 * 100f), (short) Math.round(y1 * 100f), (short) Math.round(z0 * 100f),
            (short) Math.round(x1 * 100f), (short) Math.round(y1 * 100f), (short) Math.round(z1 * 100f)
        };
        VertexArray va = new VertexArray(4, 3, 2);
        va.set(0, 4, pos);
        VertexBuffer vb = new VertexBuffer();
        vb.setPositions(va, 0.01f, null);
        vb.setDefaultColor(argb);
        if (withNormals) {
            byte[] nrm = new byte[] {
                0, 0, 127,
                0, 0, 127,
                0, 0, 127,
                0, 0, 127
            };
            VertexArray na = new VertexArray(4, 3, 1);
            na.set(0, 4, nrm);
            vb.setNormals(na);
        }
        TriangleStripArray tris = new TriangleStripArray(0, new int[] { 4 });
        Appearance app = new Appearance();
        PolygonMode pm = new PolygonMode();
        pm.setCulling(PolygonMode.CULL_NONE);
        app.setPolygonMode(pm);
        CompositingMode cm = new CompositingMode();
        cm.setDepthTestEnable(true);
        cm.setDepthWriteEnable(true);
        app.setCompositingMode(cm);
        if (mat != null) {
            app.setMaterial(mat);
        }
        return new Mesh(vb, tris, app);
    }

    // 1) M3G Fix 1: near == far degenerate depth range must collapse all depths to constant near*32200
    private static void testM3gNearEqualsFar() {
        Image img = Image.createImage(64, 64);
        Graphics g = img.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.resetLights();
        Camera cam = new Camera();
        cam.setParallel(2.0f, 1.0f, 1.0f, 10.0f);
        Transform camTr = new Transform();
        camTr.postTranslate(0f, 0f, 5f);
        g3d.setCamera(cam, camTr);

        Background bg = new Background();
        bg.setColor(0xFF101820);
        bg.setColorClearEnable(true);
        bg.setDepthClearEnable(true);

        // Slanted red quad: left at z=-2 (eye z=-7), right at z=+2 (eye z=-3).
        // Under degenerate depthRange(0.25, 0.25), EVERY pixel must get constant depth ~ 0.25.
        Mesh slantedRed = makeQuadMesh(-0.9f, -0.9f, 0.9f, 0.9f, -2.0f, 2.0f, 0xFFE02020, false, null);
        // Flat green quad at depthRange(0.35, 0.35) -> strictly FARTHER than 0.25, must NOT overwrite red!
        Mesh fartherGreen = makeQuadMesh(-0.5f, -0.5f, 0.5f, 0.5f, 2.0f, 2.0f, 0xFF20E020, false, null);
        // Small blue quad at depthRange(0.15, 0.15) -> strictly CLOSER than 0.25, MUST overwrite center!
        Mesh closerBlue = makeQuadMesh(-0.25f, -0.25f, 0.25f, 0.25f, -2.0f, -2.0f, 0xFF2040F0, false, null);

        g3d.bindTarget(g);
        g3d.setViewport(0, 0, 64, 64);
        g3d.clear(bg);
        g3d.setDepthRange(0.25f, 0.25f);
        g3d.render(slantedRed, null);
        g3d.setDepthRange(0.35f, 0.35f);
        g3d.render(fartherGreen, null);
        g3d.setDepthRange(0.15f, 0.15f);
        g3d.render(closerBlue, null);
        g3d.setDepthRange(0.0f, 1.0f);
        g3d.releaseTarget();

        int[] px = new int[64 * 64];
        img.getRGB(px, 0, 64, 0, 0, 64, 64);
        // Center (32,32) must be blue (closer 0.15 beat 0.25)
        int center = px[32 * 64 + 32] & 0x00FFFFFF;
        // Left-mid (18,32) and right-mid (46,32) must BOTH be red (0.25 beat 0.35 across ENTIRE slanted quad;
        // old bug with zScale=1 wrote varying Z so half the slanted quad failed against 0.35!)
        int leftMid = px[32 * 64 + 18] & 0x00FFFFFF;
        int rightMid = px[32 * 64 + 46] & 0x00FFFFFF;
        check(center == 0x2040F0, "m3g_near_eq_far_center_blue");
        check(leftMid == 0xE02020, "m3g_near_eq_far_left_red");
        check(rightMid == 0xE02020, "m3g_near_eq_far_right_red");
        m3gNearFarChecksum = checksumPixels(px);
    }

    // 2) M3G Fix 2: setLight bounds check against currLights.size() + defensive Transform copy
    private static void testM3gSetLightBoundsAndCopy() {
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.resetLights();
        Light l0 = new Light();
        boolean threwEmpty = false;
        try {
            g3d.setLight(0, l0, null);
        } catch (IndexOutOfBoundsException e) {
            threwEmpty = true;
        }
        check(threwEmpty, "m3g_setLight_empty_throws");

        int idx = g3d.addLight(l0, null);
        check(idx == 0 && g3d.getLightCount() == 1, "m3g_addLight_idx0");

        boolean threwOob = false;
        try {
            g3d.setLight(1, l0, null);
        } catch (IndexOutOfBoundsException e) {
            threwOob = true;
        }
        check(threwOob, "m3g_setLight_oob1_throws");

        boolean threwNeg = false;
        try {
            g3d.setLight(-1, l0, null);
        } catch (IndexOutOfBoundsException e) {
            threwNeg = true;
        }
        check(threwNeg, "m3g_setLight_neg_throws");

        Transform tr = new Transform();
        tr.postTranslate(3.0f, 4.0f, 5.0f);
        g3d.setLight(0, l0, tr);
        // Mutate caller transform after setLight!
        tr.setIdentity();
        tr.postTranslate(-99.0f, -88.0f, -77.0f);
        Transform got = new Transform();
        Light returned = g3d.getLight(0, got);
        float[] m = new float[16];
        got.get(m);
        check(returned == l0, "m3g_setLight_same_ref");
        check(m[3] == 3.0f && m[7] == 4.0f && m[11] == 5.0f, "m3g_setLight_transform_copied");
        g3d.resetLights();
    }

    // 3) M3G Fix 3: setLight(0, null, null) empty slot must NOT NPE in Java or native m3g_lighting242
    private static void testM3gNullLightSlot() {
        Image img = Image.createImage(64, 64);
        Graphics g = img.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.resetLights();
        Camera cam = new Camera();
        cam.setParallel(2.0f, 1.0f, 1.0f, 10.0f);
        Transform camTr = new Transform();
        camTr.postTranslate(0f, 0f, 5f);
        g3d.setCamera(cam, camTr);

        Light l0 = new Light();
        l0.setMode(Light.AMBIENT);
        l0.setColor(0x00FF0000);
        Light l1 = new Light();
        l1.setMode(Light.AMBIENT);
        l1.setColor(0x0000C040);
        g3d.addLight(l0, null);
        g3d.addLight(l1, null);
        // Clear slot 0 to null, leaving slot 1 active!
        g3d.setLight(0, null, null);
        check(g3d.getLight(0, null) == null && g3d.getLight(1, null) == l1, "m3g_null_light_slot_set");

        Material mat = new Material();
        mat.setColor(Material.AMBIENT, 0x00FFFFFF);
        mat.setColor(Material.DIFFUSE, 0xFFFFFFFF);
        Mesh litQuad = makeQuadMesh(-0.8f, -0.8f, 0.8f, 0.8f, 0.0f, 0.0f, 0xFFFFFFFF, true, mat);

        Background bg = new Background();
        bg.setColor(0xFF000000);
        bg.setColorClearEnable(true);
        bg.setDepthClearEnable(true);

        g3d.bindTarget(g);
        g3d.setViewport(0, 0, 64, 64);
        g3d.clear(bg);
        g3d.render(litQuad, null);
        g3d.releaseTarget();

        int[] px = new int[64 * 64];
        img.getRGB(px, 0, 64, 0, 0, 64, 64);
        int center = px[32 * 64 + 32] & 0x00FFFFFF;
        int cr = (center >> 16) & 0xFF;
        int cg = (center >> 8) & 0xFF;
        int cb = center & 0xFF;
        // Must have NO red (slot 0 nulled!) and strong green + blue from slot 1 (0x00C040)
        check(cr == 0 && cg >= 0xB0 && cb >= 0x38, "m3g_null_light_color_ok");
        m3gNullLightChecksum = checksumPixels(px);
        g3d.resetLights();
    }

    // 4) M3G Fix 4: World with 75 meshes (> initial 64 queue cap) must preserve ALL 75 items on growth
    private static void testM3gRenderQueueGrowth75() {
        Image img = Image.createImage(160, 128);
        Graphics g = img.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.resetLights();

        World world = new World();
        Camera cam = new Camera();
        cam.setParallel(16.0f, 160.0f / 128.0f, 1.0f, 20.0f);
        cam.setTranslation(0f, 0f, 10f);
        world.addChild(cam);
        world.setActiveCamera(cam);
        Background bg = new Background();
        bg.setColor(0xFF080C14);
        bg.setColorClearEnable(true);
        bg.setDepthClearEnable(true);
        world.setBackground(bg);

        // Place 75 meshes in a 10x8 grid (row 0..7, col 0..9 -> 75 tiles; indices 0..63 are pre-growth, 64..74 post-growth).
        int[] expectedColors = new int[75];
        for (int i = 0; i < 75; i++) {
            int col = i % 10;
            int row = i / 10;
            float x0 = -9.6f + col * 1.92f + 0.15f;
            float x1 = x0 + 1.55f;
            float y1 = 7.6f - row * 1.90f - 0.15f;
            float y0 = y1 - 1.55f;
            int r = 64 + ((i * 29) & 0xBF);
            int gr = 64 + ((i * 53) & 0xBF);
            int b = 64 + ((i * 97) & 0xBF);
            int rgb = (r << 16) | (gr << 8) | b;
            expectedColors[i] = rgb;
            Mesh tile = makeQuadMesh(x0, y0, x1, y1, 0f, 0f, 0xFF000000 | rgb, false, null);
            world.addChild(tile);
        }

        g3d.bindTarget(g);
        g3d.setViewport(0, 0, 160, 128);
        g3d.render(world);
        g3d.releaseTarget();

        int[] px = new int[160 * 128];
        img.getRGB(px, 0, 160, 0, 0, 160, 128);
        int matchedPre64 = 0;
        int matchedPost64 = 0;
        for (int i = 0; i < 75; i++) {
            int col = i % 10;
            int row = i / 10;
            int sx = 8 + col * 15;
            int sy = 8 + row * 15;
            // Sample a small 3x3 neighborhood around projected tile center to avoid rounding edge
            boolean found = false;
            int cx = (int) Math.round(((-9.6f + col * 1.92f + 0.925f) / 10.0f * 0.5f + 0.5f) * 160.0f);
            int cy = (int) Math.round((0.5f - ((7.6f - row * 1.90f - 0.925f) / 8.0f * 0.5f)) * 128.0f);
            for (int dy = -2; dy <= 2 && !found; dy++) {
                for (int dx = -2; dx <= 2 && !found; dx++) {
                    int x = cx + dx, y = cy + dy;
                    if (x >= 0 && x < 160 && y >= 0 && y < 128) {
                        if ((px[y * 160 + x] & 0x00FFFFFF) == expectedColors[i]) found = true;
                    }
                }
            }
            if (found) {
                if (i < 64) matchedPre64++; else matchedPost64++;
            }
        }
        check(matchedPre64 == 64, "m3g_queue75_all_64_pre_growth_survived_" + matchedPre64);
        check(matchedPost64 == 11, "m3g_queue75_all_11_post_growth_rendered_" + matchedPost64);
        m3gQueue75Checksum = checksumPixels(px);
        lastM3gQueueImage = img;
    }

    // Build a valid 16x16 uncompressed 8-bit indexed BMP in memory for Micro3D Texture(byte[], boolean)
    private static byte[] makeCheckerBmp16() {
        int w = 16, h = 16;
        int numColors = 4;
        int rasterOff = 54 + numColors * 4;
        int imgSize = w * h;
        int fileSize = rasterOff + imgSize;
        byte[] b = new byte[fileSize];
        b[0] = 'B'; b[1] = 'M';
        b[2] = (byte) (fileSize & 0xFF); b[3] = (byte) ((fileSize >> 8) & 0xFF);
        b[10] = (byte) (rasterOff & 0xFF); b[11] = (byte) ((rasterOff >> 8) & 0xFF);
        b[14] = 40; // BITMAPINFOHEADER
        b[18] = (byte) w;
        b[22] = (byte) h;
        b[26] = 1;  // planes
        b[28] = 8;  // 8-bit indexed
        b[34] = (byte) (imgSize & 0xFF); b[35] = (byte) ((imgSize >> 8) & 0xFF);
        b[46] = (byte) numColors;
        // Palette (BGRA): 0=black, 1=amber/gold, 2=cyan, 3=white
        int p = 54;
        b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00; b[p++] = 0x00;
        b[p++] = 0x20; b[p++] = (byte) 0xC8; b[p++] = (byte) 0xF5; b[p++] = 0x00;
        b[p++] = (byte) 0xF0; b[p++] = (byte) 0xB8; b[p++] = 0x28; b[p++] = 0x00;
        b[p++] = (byte) 0xFF; b[p++] = (byte) 0xFF; b[p++] = (byte) 0xFF; b[p++] = 0x00;
        int off = rasterOff;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                boolean alt = (((x >> 2) ^ (y >> 2)) & 1) != 0;
                b[off++] = (byte) (alt ? 1 : 2);
            }
        }
        return b;
    }

    // 5) Stage 2: Micro3D full compatibility: screen bind + textured/shaded primitives + smaller clipped mutable Image reuse
    private static void testMicro3dPipeline(Graphics screenG) {
        com.mascotcapsule.micro3d.v3.Graphics3D mg = new com.mascotcapsule.micro3d.v3.Graphics3D();
        com.mascotcapsule.micro3d.v3.FigureLayout layout = new com.mascotcapsule.micro3d.v3.FigureLayout();
        layout.setCenter(120, 160);
        layout.setPerspective(10, 4096, 512);
        com.mascotcapsule.micro3d.v3.AffineTrans view = new com.mascotcapsule.micro3d.v3.AffineTrans();
        view.setIdentity();
        view.m23 = 400;
        layout.setAffineTrans(view);

        com.mascotcapsule.micro3d.v3.Effect3D effect = new com.mascotcapsule.micro3d.v3.Effect3D();
        com.mascotcapsule.micro3d.v3.Light mlight = new com.mascotcapsule.micro3d.v3.Light();
        effect.setLight(mlight);
        effect.setShadingType(com.mascotcapsule.micro3d.v3.Effect3D.NORMAL_SHADING);

        com.mascotcapsule.micro3d.v3.Texture tex = new com.mascotcapsule.micro3d.v3.Texture(makeCheckerBmp16(), true);
        check(tex != null, "micro3d_bmp_texture_parsed");
        check(com.mascotcapsule.micro3d.v3.Util3D.sqrt(144) == 12, "micro3d_util3d_sqrt");

        // Part A: Render onto VM Screen Graphics (240x320)
        screenG.setClip(0, 0, 240, 320);
        screenG.setColor(0x182436);
        screenG.fillRect(0, 0, 240, 320);

        mg.bind(screenG);
        // Flat colored triangle (left/top)
        int[] triVerts = new int[] {
            -120, -100, 0,
             120, -100, 0,
               0,  110, 0
        };
        int[] triNormals = new int[] { 0, 0, 4096 };
        int[] triTex = new int[] { 0, 0, 15, 0, 8, 15 };
        int[] triColors = new int[] { 0xFF3366 };
        int triCmd = com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_TRIANGLES
                   | com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_COLOR_PER_FACE;
        mg.renderPrimitives(null, 0, 0, layout, effect, triCmd, 1, triVerts, triNormals, triTex, triColors);

        // Textured quad (foreground, closer Z=-40)
        int[] quadVerts = new int[] {
            -70, -60, -40,
             70, -60, -40,
             70,  60, -40,
            -70,  60, -40
        };
        int[] quadTex = new int[] { 0, 0, 15, 0, 15, 15, 0, 15 };
        int quadCmd = com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_QUADS
                    | com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_TEXURE_COORD
                    | com.mascotcapsule.micro3d.v3.Graphics3D.PATTR_LIGHTING;
        mg.renderPrimitives(tex, 0, 0, layout, effect, quadCmd, 1, quadVerts, triNormals, quadTex, triColors);
        mg.flush();
        mg.release(screenG);

        // Part B: Re-bind the SAME Micro3D Graphics3D onto a SMALLER 96x80 mutable Image with clip!
        // Exercises frameBuffer.length (76,800) > target pixels (7,680) -> import/export_m3g_rgb_prefix!
        Image small = Image.createImage(96, 80);
        Graphics ig = small.getGraphics();
        ig.setColor(0x223344);
        ig.fillRect(0, 0, 96, 80);
        ig.setClip(12, 10, 50, 40);

        com.mascotcapsule.micro3d.v3.FigureLayout smallLayout = new com.mascotcapsule.micro3d.v3.FigureLayout();
        smallLayout.setCenter(37, 30);
        smallLayout.setPerspective(10, 4096, 512);
        smallLayout.setAffineTrans(view);

        mg.bind(ig);
        int[] bigQuad = new int[] {
            -180, -180, 0,
             180, -180, 0,
             180,  180, 0,
            -180,  180, 0
        };
        int[] quadColors = new int[] { 0x44DD88 };
        int bigCmd = com.mascotcapsule.micro3d.v3.Graphics3D.PRIMITVE_QUADS
                   | com.mascotcapsule.micro3d.v3.Graphics3D.PDATA_COLOR_PER_FACE;
        mg.renderPrimitives(null, 0, 0, smallLayout, effect, bigCmd, 1, bigQuad, triNormals, quadTex, quadColors);
        mg.flush();
        mg.release(ig);

        int[] spx = new int[96 * 80];
        small.getRGB(spx, 0, 96, 0, 0, 96, 80);
        // Outside clip must stay exact background 0x223344
        check((spx[2 * 96 + 2] & 0x00FFFFFF) == 0x223344, "micro3d_clip_outside_topleft");
        check((spx[75 * 96 + 90] & 0x00FFFFFF) == 0x223344, "micro3d_clip_outside_botright");
        check((spx[10 * 96 + 11] & 0x00FFFFFF) == 0x223344, "micro3d_clip_left_border");
        check((spx[50 * 96 + 30] & 0x00FFFFFF) == 0x223344, "micro3d_clip_bottom_border");
        // Inside clip (37, 30) must be green 0x44DD88
        check((spx[30 * 96 + 37] & 0x00FFFFFF) == 0x44DD88, "micro3d_clip_inside_green");
        micro3dClipImgChecksum = checksumPixels(spx);
        lastMicro3dImage = small;
    }

    private final Canvas canvas = new Canvas() {
        protected void paint(Graphics g) {
            lastScreenG = g;
            testM3gNearEqualsFar();
            testM3gSetLightBoundsAndCopy();
            testM3gNullLightSlot();
            testM3gRenderQueueGrowth75();
            testMicro3dPipeline(g);
        }
    };

    protected void startApp() {
        Display.getDisplay(this).setCurrent(canvas);
    }
    protected void pauseApp() {}
    protected void destroyApp(boolean u) {}
}
"""

HOST_DRIVER_CPP = r"""
#define main j2me_desktop_main
#include "j2mevm.cpp"
#undef main
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static bool write_ppm(const std::string& path, int w, int h, const std::vector<uint8_t>& rgb) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << "P6\n" << w << " " << h << "\n255\n";
    out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
    return out.good();
}

static bool write_argb_ppm(const std::string& path, int w, int h, const std::vector<uint8_t>& rgb) {
    return write_ppm(path, w, h, rgb);
}

static uint32_t fnv_bytes(const uint8_t* data, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= data[i]; h *= 16777619u; }
    return h;
}

static int read_static_i(const std::string& cls, const std::string& field) {
    int cid = ensure_class(cls);
    if (cid < 0) return -999999;
    auto* f = find_field(cid, field, "I");
    if (!f || !f->is_static) return -999999;
    return VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].i;
}

static int read_static_ref(const std::string& cls, const std::string& field, const std::string& desc) {
    int cid = ensure_class(cls);
    if (cid < 0) return 0;
    auto* f = find_field(cid, field, desc);
    if (!f || !f->is_static) return 0;
    return VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].ref;
}

struct ModeResult {
    int passed = 0;
    int failed = 0;
    int near_far = 0;
    int null_light = 0;
    int queue75 = 0;
    int m3d_clip = 0;
    std::vector<uint8_t> screen_rgb;
    std::vector<uint8_t> queue_rgb;
    uint64_t g3d_b5_pin_ok = 0;
    uint64_t a2_draws = 0;
    uint64_t submesh_hits = 0;
    uint64_t m3d_flush_hits = 0;
    uint64_t m3d_flush_fb = 0;
    uint64_t m3d_vtx_hits = 0;
};

static ModeResult run_compat_mode(const std::string& jar_path, bool pure_java_ref,
                                  const std::string& dump_dir) {
    setenv("J2ME_M3G_SUBMESH242", pure_java_ref ? "0" : "1", 1);
    setenv("J2ME_M3G_HALF_FUSED", pure_java_ref ? "0" : "1", 1);
    setenv("J2ME_M3G_BATCH4_REFERENCE", pure_java_ref ? "1" : "0", 1);
    setenv("J2ME_M3G_BATCH5_REFERENCE", pure_java_ref ? "1" : "0", 1);
    setenv("J2ME_M3G_PRIMITIVE_FILL_REFERENCE", pure_java_ref ? "1" : "0", 1);
    setenv("J2ME_MICRO3D_NATIVE_REFERENCE", pure_java_ref ? "1" : "0", 1);

    std::vector<uint8_t> jbytes;
    if (!read_whole(jar_path, jbytes)) {
        std::fprintf(stderr, "read_whole failed: %s\n", jar_path.c_str());
        std::exit(10);
    }
    const std::string id = rms_jar_identity(jbytes.data(), jbytes.size());
    std::string err;
    if (!unzip(jbytes, VMS_CL(g_jar_files), err)) {
        std::fprintf(stderr, "unzip failed: %s\n", err.c_str());
        std::exit(11);
    }
    load_props();
    load_sidecar_jad(jar_path);
    std::string main_cls = manifest_midlet();
    for (char& c : main_cls) if (c == '.') c = '/';
    configure_runtime_diagnostics();
    VMS_CL(g_classpath).clear();
    VMS_CL(g_classpath).push_back("romfs/classes");
    VMS_RS(g_screen_w) = 240;
    VMS_RS(g_screen_h) = 320;
    VMS_RS(g_fb).assign(240u * 320u * 3u, 0);
    launch_class(main_cls, id, false);

    // Configure reference vs candidate paths explicitly
    const bool enable_fast = !pure_java_ref;
    VMS_RS(m3g_primitive_fill).reference = pure_java_ref;
    VMS_RS(m3g_primitive_fill).enabled = enable_fast;
    VMS_RS(g_m3g_submesh242_enabled) = enable_fast;
    m3g_batch4::clear_enabled = enable_fast;
    m3g_submesh242::near_clip_enabled = enable_fast;
    m3g_submesh242::base208_enabled = enable_fast;
    m3g_batch4::frontend_enabled = enable_fast;
    m3g_batch4::leaf5_enabled = enable_fast;
    m3g_batch4::scene5_enabled = enable_fast;
    m3g_row240::m3g_half_fused::batch5_raster_enabled = enable_fast;
    micro3d_native::enabled = enable_fast;
    micro3d_native::stats = {};
    m3g_batch4::stats = {};
    m3g_submesh242::calls = 0;

    // Trigger canvas paint cleanly
    VMS_RS(g_repaint) = true;
    repaint_current();

    ModeResult r;
    const std::string cls = "org/pijava/compat67/Compat67Harness";
    r.passed = read_static_i(cls, "passed");
    r.failed = read_static_i(cls, "failed");
    r.near_far = read_static_i(cls, "m3gNearFarChecksum");
    r.null_light = read_static_i(cls, "m3gNullLightChecksum");
    r.queue75 = read_static_i(cls, "m3gQueue75Checksum");
    r.m3d_clip = read_static_i(cls, "micro3dClipImgChecksum");
    r.screen_rgb = VMS_RS(g_fb);
    r.submesh_hits = m3g_batch4::stats.submesh_hits;
    r.a2_draws = m3g_submesh242::calls;
    r.m3d_flush_hits = micro3d_native::stats.flush_hits;
    r.m3d_flush_fb = micro3d_native::stats.flush_fallbacks;
    r.m3d_vtx_hits = micro3d_native::stats.vtx_hits;

    int g3d_cid = ensure_class("javax/microedition/m3g/Graphics3D");
    if (g3d_cid >= 0 && VMS_CL(g_classes)[size_t(g3d_cid)].batch5_class == m3g_batch4::B5Graphics3D) {
        r.g3d_b5_pin_ok = 1;
    }

    int qimg = read_static_ref(cls, "lastM3gQueueImage", "Ljavax/microedition/lcdui/Image;");
    if (qimg > 0 && size_t(qimg) < VMS_HEAP(g_heap).size()) {
        r.queue_rgb = VMS_HEAP(g_heap)[size_t(qimg)].pixels;
    }

    if (!dump_dir.empty()) {
        write_ppm(dump_dir + "/micro3d_screen.ppm", 240, 320, r.screen_rgb);
        if (r.queue_rgb.size() == 160u * 128u * 3u) {
            write_ppm(dump_dir + "/m3g_queue75.ppm", 160, 128, r.queue_rgb);
        }
    }

    // Direct C++ unit test on micro3d_support.h: alpha plane + oversized buffer + resver parity + invalid args
    {
        int img_cid = ensure_class("javax/microedition/lcdui/Image");
        int gfx_cid = ensure_class("javax/microedition/lcdui/Graphics");
        int img_ref = alloc_obj(img_cid);
        int gfx_ref = alloc_obj(gfx_cid);
        auto& img_obj = VMS_HEAP(g_heap)[size_t(img_ref)];
        img_obj.width = 17;
        img_obj.height = 11;
        const size_t cnt = 17u * 11u;
        img_obj.pixels.resize(cnt * 3u);
        img_obj.alpha.resize(cnt);
        for (size_t i = 0; i < cnt; ++i) {
            img_obj.pixels[i * 3u + 0u] = uint8_t((i * 13u + 5u) & 0xFFu);
            img_obj.pixels[i * 3u + 1u] = uint8_t((i * 29u + 7u) & 0xFFu);
            img_obj.pixels[i * 3u + 2u] = uint8_t((i * 47u + 11u) & 0xFFu);
            img_obj.alpha[i] = uint8_t((i * 71u + 3u) & 0xFFu);
        }
        if (auto* mf = find_field(img_cid, "mutable", "Z")) {
            img_obj.fields[size_t(mf->slot)].i = 1;
        }
        VMS_RS(g_gfx_target)[gfx_ref] = img_ref;

        // Oversized [I buffer (cnt + 53) to verify prefix-bounded NEON read & scalar write
        int arr_ref = alloc_array("[I", cnt + 53u);
        for (size_t i = cnt; i < cnt + 53u; ++i) {
            VMS_HEAP(g_heap)[size_t(arr_ref)].elems.set(i, Value::of_i(int_bits(0xDEADBEEFu)));
        }

        // Compare NEON vs scalar read on alpha image + exact resver delta
        int arr_scalar = alloc_array("[I", cnt + 53u);
        for (size_t i = cnt; i < cnt + 53u; ++i) {
            VMS_HEAP(g_heap)[size_t(arr_scalar)].elems.set(i, Value::of_i(int_bits(0xDEADBEEFu)));
        }

        VMS_RS(m3g_primitive_fill).reference = true;
        const uint64_t clk0 = resver::g_clock;
        const uint64_t ac0 = resver::g_stats.array_content;
        bool ok_rs = micro3d_read_target(gfx_ref, arr_scalar);
        const uint64_t clk_s = resver::g_clock - clk0;
        const uint64_t ac_s = resver::g_stats.array_content - ac0;

        VMS_RS(m3g_primitive_fill).reference = false;
        VMS_RS(m3g_primitive_fill).enabled = true;
        const uint64_t clk1 = resver::g_clock;
        const uint64_t ac1 = resver::g_stats.array_content;
        bool ok_rn = micro3d_read_target(gfx_ref, arr_ref);
        const uint64_t clk_n = resver::g_clock - clk1;
        const uint64_t ac_n = resver::g_stats.array_content - ac1;

        if (!ok_rs || !ok_rn || clk_s != cnt || clk_n != cnt || ac_s != cnt || ac_n != cnt) {
            std::fprintf(stderr, "FAIL micro3d alpha read/resver: rs=%d rn=%d clk=%llu/%llu ac=%llu/%llu\n",
                         int(ok_rs), int(ok_rn), (unsigned long long)clk_s, (unsigned long long)clk_n,
                         (unsigned long long)ac_s, (unsigned long long)ac_n);
            std::exit(20);
        }
        for (size_t i = 0; i < cnt + 53u; ++i) {
            int vs = VMS_HEAP(g_heap)[size_t(arr_scalar)].elems.get(i).i;
            int vn = VMS_HEAP(g_heap)[size_t(arr_ref)].elems.get(i).i;
            if (vs != vn) {
                std::fprintf(stderr, "FAIL micro3d read mismatch at %zu: %08x vs %08x\n", i, vs, vn);
                std::exit(21);
            }
        }
        // Verify tail sentinel untouched
        if (VMS_HEAP(g_heap)[size_t(arr_ref)].elems.get(cnt).i != int_bits(0xDEADBEEFu)) {
            std::fprintf(stderr, "FAIL micro3d tail sentinel clobbered\n");
            std::exit(22);
        }

        // Write back with inverted pixels & alpha on a sub-clip (3, 2, 9, 5)
        for (size_t i = 0; i < cnt; ++i) {
            uint32_t v = uint32_t(VMS_HEAP(g_heap)[size_t(arr_ref)].elems.get(i).i) ^ 0x55AA33CCu;
            VMS_HEAP(g_heap)[size_t(arr_ref)].elems.set(i, Value::of_i(int_bits(v)));
        }
        auto orig_px = VMS_HEAP(g_heap)[size_t(img_ref)].pixels;
        auto orig_al = VMS_HEAP(g_heap)[size_t(img_ref)].alpha;
        if (!micro3d_write_target(gfx_ref, arr_ref, 3, 2, 9, 5)) {
            std::fprintf(stderr, "FAIL micro3d alpha write returned false\n");
            std::exit(23);
        }
        for (int yy = 0; yy < 11; ++yy) {
            for (int xx = 0; xx < 17; ++xx) {
                size_t i = size_t(yy) * 17u + size_t(xx);
                bool inside = (xx >= 3 && xx < 12 && yy >= 2 && yy < 7);
                if (inside) {
                    uint32_t want = uint32_t(VMS_HEAP(g_heap)[size_t(arr_ref)].elems.get(i).i);
                    const auto& o = VMS_HEAP(g_heap)[size_t(img_ref)];
                    if (o.pixels[i * 3] != uint8_t(want >> 16) ||
                        o.pixels[i * 3 + 1] != uint8_t(want >> 8) ||
                        o.pixels[i * 3 + 2] != uint8_t(want) ||
                        o.alpha[i] != uint8_t(want >> 24)) {
                        std::fprintf(stderr, "FAIL micro3d alpha write pixel/alpha mismatch at %d,%d\n", xx, yy);
                        std::exit(24);
                    }
                } else {
                    const auto& o = VMS_HEAP(g_heap)[size_t(img_ref)];
                    if (o.pixels[i * 3] != orig_px[i * 3] ||
                        o.pixels[i * 3 + 1] != orig_px[i * 3 + 1] ||
                        o.pixels[i * 3 + 2] != orig_px[i * 3 + 2] ||
                        o.alpha[i] != orig_al[i]) {
                        std::fprintf(stderr, "FAIL micro3d alpha write outside clip modified at %d,%d\n", xx, yy);
                        std::exit(25);
                    }
                }
            }
        }

        // Test opaque image NEON write vs scalar write exact equivalence (odd stride 17, clip 3,2,9,5)
        VMS_HEAP(g_heap)[size_t(img_ref)].alpha.clear();
        auto opaque_base = VMS_HEAP(g_heap)[size_t(img_ref)].pixels;
        VMS_RS(m3g_primitive_fill).reference = true;
        if (!micro3d_write_target(gfx_ref, arr_ref, 3, 2, 9, 5)) std::exit(26);
        auto out_scalar = VMS_HEAP(g_heap)[size_t(img_ref)].pixels;
        VMS_HEAP(g_heap)[size_t(img_ref)].pixels = opaque_base;
        VMS_RS(m3g_primitive_fill).reference = false;
        if (!micro3d_write_target(gfx_ref, arr_ref, 3, 2, 9, 5)) std::exit(27);
        auto out_neon = VMS_HEAP(g_heap)[size_t(img_ref)].pixels;
        if (out_scalar != out_neon) {
            std::fprintf(stderr, "FAIL micro3d opaque write NEON != scalar\n");
            std::exit(28);
        }

        // Invalid argument guards
        if (micro3d_target_dimension(0, false) != 0 || micro3d_target_dimension(-1, true) != 0) std::exit(29);
        if (micro3d_read_target(0, arr_ref) || micro3d_write_target(gfx_ref, arr_ref, 0, 0, -1, 5)) std::exit(30);
        int short_arr = alloc_array("[I", cnt - 1u);
        if (micro3d_read_target(gfx_ref, short_arr) || micro3d_write_target(gfx_ref, short_arr, 0, 0, 5, 5)) std::exit(31);
        // Non-mutable Image must be rejected
        if (auto* mf = find_field(img_cid, "mutable", "Z")) {
            VMS_HEAP(g_heap)[size_t(img_ref)].fields[size_t(mf->slot)].i = 0;
        }
        if (micro3d_target_dimension(gfx_ref, false) != 0 ||
            micro3d_read_target(gfx_ref, arr_ref) ||
            micro3d_write_target(gfx_ref, arr_ref, 0, 0, 5, 5)) std::exit(32);
    }

    return r;
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string jar = argv[1];
    const bool pure_java_ref = (std::string(argv[2]) == "ref");
    const std::string dump_dir = argv[3];

    ModeResult r = run_compat_mode(jar, pure_java_ref, dump_dir);
    size_t non_bg = 0;
    for (size_t i = 0; i + 2 < r.screen_rgb.size(); i += 3) {
        if (r.screen_rgb[i] != 0x18 || r.screen_rgb[i + 1] != 0x24 || r.screen_rgb[i + 2] != 0x36) {
            ++non_bg;
        }
    }
    std::printf("RESULT mode=%s passed=%d failed=%d nf=%08x nl=%08x q75=%08x clip=%08x scr=%08x pin=%llu a2=%llu sm=%llu m3df=%llu/%llu m3dv=%llu non_bg=%zu\n",
                pure_java_ref ? "ref" : "cand",
                r.passed, r.failed, r.near_far, r.null_light, r.queue75, r.m3d_clip,
                fnv_bytes(r.screen_rgb.data(), r.screen_rgb.size()),
                (unsigned long long)r.g3d_b5_pin_ok, (unsigned long long)r.a2_draws,
                (unsigned long long)r.submesh_hits,
                (unsigned long long)r.m3d_flush_hits, (unsigned long long)r.m3d_flush_fb,
                (unsigned long long)r.m3d_vtx_hits, non_bg);
    if (r.failed != 0 || r.passed < 18) {
        std::fprintf(stderr, "FAIL test counts: %d/%d\n", r.passed, r.failed);
        return 1;
    }
    if (!pure_java_ref && r.g3d_b5_pin_ok != 1) {
        std::fprintf(stderr, "FAIL Batch 5 Graphics3D SHA-256 pin did NOT match updated Graphics3D.class!\n");
        return 3;
    }
    if (!pure_java_ref && (r.submesh_hits == 0 || r.a2_draws == 0)) {
        std::fprintf(stderr, "FAIL native M3G paths did not execute: submesh=%llu a2=%llu\n",
                     (unsigned long long)r.submesh_hits, (unsigned long long)r.a2_draws);
        return 4;
    }
    if (!pure_java_ref && (r.m3d_flush_hits == 0 || r.m3d_flush_fb != 0 || r.m3d_vtx_hits == 0)) {
        std::fprintf(stderr, "FAIL native Micro3D paths did not execute cleanly: flush=%llu fb=%llu vtx=%llu\n",
                     (unsigned long long)r.m3d_flush_hits, (unsigned long long)r.m3d_flush_fb,
                     (unsigned long long)r.m3d_vtx_hits);
        return 6;
    }
    if (non_bg < 2000) {
        std::fprintf(stderr, "FAIL Micro3D screen had too few rendered pixels: %zu\n", non_bg);
        return 5;
    }
    return 0;
}
"""


def ppm_to_png(ppm_path: Path, png_path: Path) -> None:
    raw = ppm_path.read_bytes()
    parts = raw.split(b"\n", 3)
    assert parts[0] == b"P6"
    w, h = map(int, parts[1].decode().split())
    assert parts[2] == b"255"
    rgb = parts[3]
    assert len(rgb) == w * h * 3

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    rows = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(rows, 6))
        + chunk(b"IEND", b"")
    )
    png_path.write_bytes(png)


def build_jar(stage: Path) -> Path:
    src_dir = stage / "java"
    cls_dir = stage / "classes"
    src_dir.mkdir(parents=True)
    cls_dir.mkdir(parents=True)
    java_file = src_dir / "org" / "pijava" / "compat67" / "Compat67Harness.java"
    java_file.parent.mkdir(parents=True)
    java_file.write_text(HARNESS_JAVA, encoding="utf-8")
    boot = ROOT / "romfs" / "classes"
    subprocess.run(
        ["javac", "-source", "8", "-target", "8", "-encoding", "UTF-8",
         "-bootclasspath", str(boot), "-classpath", str(boot),
         "-d", str(cls_dir), str(java_file)],
        check=True,
    )
    jar = stage / "Compat67.jar"
    mf = (
        "Manifest-Version: 1.0\r\n"
        "MIDlet-Name: Compat67\r\n"
        "MIDlet-Version: 1.0.0\r\n"
        "MIDlet-Vendor: PiJava\r\n"
        "MIDlet-1: Compat67, , org.pijava.compat67.Compat67Harness\r\n"
        "MicroEdition-Profile: MIDP-2.0\r\n"
        "MicroEdition-Configuration: CLDC-1.1\r\n"
    ).encode("ascii")
    with zipfile.ZipFile(jar, "w", compression=zipfile.ZIP_STORED) as z:
        z.writestr("META-INF/MANIFEST.MF", mf)
        for p in sorted(cls_dir.rglob("*.class")):
            z.write(p, p.relative_to(cls_dir).as_posix())
    return jar


def run_build(stage: Path, jar: Path, label: str, flags: list[str], dump_dir: Path | None) -> None:
    driver = stage / f"driver_{label}.cpp"
    driver.write_text(HOST_DRIVER_CPP, encoding="utf-8")
    puff_o = stage / f"puff_{label}.o"
    bin_path = stage / f"compat67_{label}"
    subprocess.run(["gcc", "-O2", "-std=c11", "-c", str(ROOT / "src" / "puff.c"), "-o", str(puff_o)], check=True)
    subprocess.run(
        ["g++", "-std=gnu++17", "-fno-exceptions", "-DJ2ME_VERSION=\"test67\"",
         "-DJ2ME_ENABLE_JIT=0", "-DJ2ME_ENABLE_FFMPEG=0",
         "-I" + str(ROOT / "src"), *flags, str(driver), str(puff_o), "-lm", "-lpthread", "-o", str(bin_path)],
        check=True,
    )
    parsed = {}
    for mode in ("ref", "cand"):
        mdump = stage / f"dump_{label}_{mode}"
        mdump.mkdir(parents=True, exist_ok=True)
        env = os.environ.copy()
        env["J2ME_RMS_DIR"] = str(stage / f"rms_{label}_{mode}")
        env["J2ME_P7_WORKER"] = "0"
        res = subprocess.run([str(bin_path), str(jar), mode, str(mdump)],
                             cwd=ROOT, env=env, capture_output=True, text=True)
        print(f"[{label}/{mode}] rc={res.returncode}")
        if res.stdout:
            print(res.stdout.strip())
        if res.returncode != 0:
            if res.stderr:
                print(f"[{label}/{mode} stderr]\n{res.stderr.strip()}", file=sys.stderr)
            raise SystemExit(res.returncode)
        if "asan" in label and ("Sanitizer" in res.stderr or "runtime error:" in res.stderr):
            print(res.stderr.strip(), file=sys.stderr)
            raise SystemExit(f"sanitizer diagnostic in {label}/{mode}")
        rline = [ln for ln in res.stdout.splitlines() if ln.startswith("RESULT ")]
        assert len(rline) == 1, f"missing RESULT line in {label}/{mode}"
        kv = dict(tok.split("=", 1) for tok in rline[0].split()[1:])
        parsed[mode] = (kv, mdump)

    ref_kv, ref_dir = parsed["ref"]
    cand_kv, cand_dir = parsed["cand"]
    for key in ("passed", "failed", "nf", "nl", "q75", "clip", "scr", "non_bg"):
        assert ref_kv[key] == cand_kv[key], f"[{label}] mismatch on {key}: ref={ref_kv[key]} cand={cand_kv[key]}"
    for ppm in ("micro3d_screen.ppm", "m3g_queue75.ppm"):
        assert (ref_dir / ppm).read_bytes() == (cand_dir / ppm).read_bytes(), f"[{label}] PPM byte diff on {ppm}"
    if dump_dir is not None:
        dump_dir.mkdir(parents=True, exist_ok=True)
        for ppm in ("micro3d_screen.ppm", "m3g_queue75.ppm"):
            shutil.copyfile(cand_dir / ppm, dump_dir / ppm)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview-dir", type=Path, default=None)
    args = ap.parse_args()

    # Check exact class inventory = 337 (R53-fit12 full J2ME API suite + Vita M3G/Micro3D)
    # and MascotME licenses exist.
    classes = sorted((ROOT / "romfs" / "classes").rglob("*.class"))
    assert len(classes) == 337, f"expected 337 classes, got {len(classes)}"
    names = {p.relative_to(ROOT / "romfs" / "classes").as_posix() for p in classes}
    for required in (
        "java/lang/ref/Reference.class",
        "java/lang/ref/WeakReference.class",
        "javax/microedition/lcdui/DateField.class",
        "javax/microedition/lcdui/Spacer.class",
        "javax/microedition/media/PlayerEvent.class",
        "javax/microedition/io/file/FileConnection.class",
        "javax/bluetooth/LocalDevice.class",
        "javax/microedition/pim/PIM.class",
        "javax/microedition/sensor/SensorManager.class",
    ):
        assert required in names, f"missing bundled class {required}"
    assert (ROOT / "licenses" / "mascotme.txt").is_file()
    assert (ROOT / "licenses" / "mascotme-source.json").is_file()

    with tempfile.TemporaryDirectory(prefix="pijava-compat67-") as tmp:
        stage = Path(tmp)
        jar = build_jar(stage)
        dump_dir = stage / "dumps"
        run_build(stage, jar, "o2", ["-O2"], dump_dir)
        run_build(stage, jar, "asan_ubsan",
                  ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"],
                  None)
        if args.preview_dir is not None:
            args.preview_dir.mkdir(parents=True, exist_ok=True)
            for stem in ("micro3d_screen", "m3g_queue75"):
                ppm_to_png(dump_dir / f"{stem}.ppm", args.preview_dir / f"{stem}.png")
    print("ALL_COMPAT67_HOST_TESTS_PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
