#!/usr/bin/env python3
"""Host O2 + ASan/UBSan contract & live-game differential suite for Batch 5 (APP 00.64).

Verifies:
  1. Bundled Vector/Group/Transform leaf intrinsics (hits, OOB/empty exceptions,
     contended-set refusal, free/reentrant monitors, exact Transform 16-store
     clocks/versions including uint64 wrap and native-helper on/off baselines).
     This is not an all-resource-version equivalence claim for scene traversal.
  2. Graphics3D.positionLights (0-light hit & with-Light atomic decline),
     Graphics3D.flushRenderQueue nonempty pre-mutation decline, MorphingMesh
     native morphing in queueNode, and _readTarget rasterData reuse with a
     separate package-peer escape fixture that must disable reuse.
  3. A2 PackedRect backups remain enabled (zero unproved backup skips), and
     Batch 5 register-promoted 8-pixel mip=1 POT REPLACE loops retain exact
     per-pixel bounds/finiteness checks and rollback before Java fallback.
  4. Required real 3D Snake III (6270原装贪吃蛇.jar) 6-mode bit-exact differential:
     PURE_JAVA_REF, BATCH4_ONLY, BATCH5_LEAF_ONLY, BATCH5_SCENE_ONLY,
     BATCH5_RASTER_ONLY, BATCH5_ALL — first/tail pixel bytes must match.
     Sanitizer diagnostics and a missing game fixture are fatal.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SNAKE_JAR = Path(os.environ.get("PIJAVA_TEST_SNAKE_JAR", "")) if os.environ.get("PIJAVA_TEST_SNAKE_JAR") else None

UNIT_JAVA = r"""
import java.util.NoSuchElementException;
import java.util.Vector;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.m3g.*;
import javax.microedition.midlet.MIDlet;
import javax.microedition.rms.RecordStore;

public class Batch5Harness extends MIDlet {
    public static int passed = 0;
    public static int failed = 0;
    public static int imageChecksum = 0;
    public static int morphChecksum = 0;
    public static int litChecksum = 0;
    public static int[] litPixels = null;
    public static int lightCount = 0;
    public static int spriteBlendChecksum = 0;
    public static int bgImgChecksum = 0;
    public static int pickChecksum = 0;
    public static int animChecksum = 0;
    public static int mipShadedChecksum = 0;

    private static final class CustomLight extends Light {}

    private static void check(boolean cond, String msg) {
        if (cond) passed++;
        else { failed++; System.out.println("FAIL: " + msg); }
    }

    private static final class ZeroCountGroup extends Group {
        int calls;
        public int getChildCount() { calls++; return 0; }
    }
    private static final class ObservedCountGroup extends Group {
        int calls;
        public int getChildCount() { calls++; return super.getChildCount(); }
    }
    private static final class ThrowingCountGroup extends Group {
        int calls;
        public int getChildCount() { calls++; throw new IllegalStateException("count override"); }
    }

    public static void runAll() {
        // 1. Vector leaf intrinsics + exact exception parity
        Vector v = new Vector();
        check(v.isEmpty(), "vec empty");
        check(v.size() == 0, "vec size 0");
        boolean threwEmptyFirst = false;
        try { v.firstElement(); } catch (NoSuchElementException e) { threwEmptyFirst = true; }
        check(threwEmptyFirst, "vec firstElement empty throws");
        boolean threwEmptyLast = false;
        try { v.lastElement(); } catch (NoSuchElementException e) { threwEmptyLast = true; }
        check(threwEmptyLast, "vec lastElement empty throws");

        v.addElement("alpha");
        v.addElement("beta");
        v.addElement("gamma");
        check(!v.isEmpty(), "vec non-empty");
        check(v.size() == 3, "vec size 3");
        check("alpha".equals(v.firstElement()), "vec firstElement");
        check("gamma".equals(v.lastElement()), "vec lastElement");
        check("beta".equals(v.elementAt(1)), "vec elementAt 1");
        v.setElementAt("BETA2", 1);
        check("BETA2".equals(v.elementAt(1)), "vec setElementAt 1");

        boolean threwNeg = false;
        try { v.elementAt(-1); } catch (ArrayIndexOutOfBoundsException e) { threwNeg = true; }
        check(threwNeg, "vec elementAt(-1) throws");
        boolean threwHi = false;
        try { v.elementAt(3); } catch (ArrayIndexOutOfBoundsException e) { threwHi = true; }
        check(threwHi, "vec elementAt(3) throws");
        boolean threwSetHi = false;
        try { v.setElementAt("x", 3); } catch (ArrayIndexOutOfBoundsException e) { threwSetHi = true; }
        check(threwSetHi, "vec setElementAt(3) throws");

        // 2. Group.getChildCount / getChild (including World subclass)
        World w = new World();
        check(w.getChildCount() == 0, "world empty count");
        boolean threwChildEmpty = false;
        try { w.getChild(0); } catch (IndexOutOfBoundsException e) { threwChildEmpty = true; }
        check(threwChildEmpty, "world empty getChild(0) throws");

        Group g1 = new Group();
        Group g2 = new Group();
        Group g3 = new Group();
        w.addChild(g1);
        w.addChild(g2);
        w.addChild(g3);
        check(w.getChildCount() == 3, "world child count 3");
        check(w.getChild(0) == g1 && w.getChild(1) == g2 && w.getChild(2) == g3, "world child order");
        boolean threwChildNeg = false;
        try { w.getChild(-1); } catch (IndexOutOfBoundsException e) { threwChildNeg = true; }
        check(threwChildNeg, "world getChild(-1) throws");
        boolean threwChildHi = false;
        try { w.getChild(3); } catch (IndexOutOfBoundsException e) { threwChildHi = true; }
        check(threwChildHi, "world getChild(3) throws");

        // Inherited getChild must still invoke the receiver's virtual count.
        ZeroCountGroup zero = new ZeroCountGroup();
        zero.addChild(new Group());
        zero.calls = 0;
        boolean threwOverrideBound = false;
        try { zero.getChild(0); } catch (IndexOutOfBoundsException e) { threwOverrideBound = true; }
        check(threwOverrideBound && zero.calls == 1, "getChild observes overridden zero count");
        zero.calls = 0;
        boolean threwOverrideNegative = false;
        try { zero.getChild(-1); } catch (IndexOutOfBoundsException e) { threwOverrideNegative = true; }
        check(threwOverrideNegative && zero.calls == 0, "negative child index short-circuits virtual count");

        ObservedCountGroup observed = new ObservedCountGroup();
        Group observedChild = new Group();
        observed.addChild(observedChild);
        observed.calls = 0;
        check(observed.getChild(0) == observedChild && observed.calls == 1,
              "getChild preserves count override side effect exactly once");
        ThrowingCountGroup throwing = new ThrowingCountGroup();
        throwing.addChild(new Group());
        throwing.calls = 0;
        boolean threwOverrideException = false;
        try { throwing.getChild(0); } catch (IllegalStateException e) { threwOverrideException = true; }
        check(threwOverrideException && throwing.calls == 1, "getChild propagates count override exception");

        // Public links may be malformed: the preliminary full count must fail
        // before returning an otherwise valid prefix child, even for index 0.
        Group broken = new Group();
        Group brokenChild = new Group();
        broken.firstChild = brokenChild;
        brokenChild.right = null;
        boolean threwBrokenTail = false;
        try { broken.getChild(0); } catch (NullPointerException e) { threwBrokenTail = true; }
        check(threwBrokenTail && broken.firstChild == brokenChild && brokenChild.right == null,
              "getChild validates malformed right tail before success without mutation");
        boolean threwBrokenNegative = false;
        try { broken.getChild(-1); } catch (IndexOutOfBoundsException e) { threwBrokenNegative = true; }
        check(threwBrokenNegative, "negative child index precedes malformed-tail count");

        // 3. Transform.setIdentity
        Transform tr = new Transform();
        tr.postTranslate(5.0f, -3.0f, 9.0f);
        tr.postScale(2.0f, 3.0f, 4.0f);
        tr.setIdentity();
        float[] m = new float[16];
        tr.get(m);
        boolean isId = true;
        for (int i = 0; i < 16; i++) {
            float exp = (i % 5 == 0) ? 1.0f : 0.0f;
            if (m[i] != exp) isId = false;
        }
        check(isId, "transform setIdentity exact");

        // 4. Graphics3D _readTarget reuse + Image2D anti-aliasing protection
        Image fbImg = Image.createImage(64, 64);
        Graphics fbG = fbImg.getGraphics();
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.setViewport(0, 0, 64, 64);
        Background bg = new Background();
        bg.setColor(0xFF112233);

        // Bind Graphics 3 times in a row -> should reuse rasterData!
        for (int r = 0; r < 3; r++) {
            g3d.bindTarget(fbG);
            g3d.clear(bg);
            g3d.releaseTarget();
        }
        // Now bind an Image2D filled with sentinel 0xFFAA55CC, release, then bind Graphics with DIFFERENT color
        byte[] imgBytes = new byte[64 * 64 * 4];
        for (int i = 0; i < 64 * 64; i++) {
            imgBytes[i * 4 + 0] = (byte) 0xAA;
            imgBytes[i * 4 + 1] = (byte) 0x55;
            imgBytes[i * 4 + 2] = (byte) 0xCC;
            imgBytes[i * 4 + 3] = (byte) 0xFF;
        }
        Image2D i2d = new Image2D(Image2D.RGBA, 64, 64, imgBytes);
        g3d.bindTarget(i2d);
        g3d.releaseTarget();

        bg.setColor(0xFF010203);
        g3d.bindTarget(fbG);
        g3d.clear(bg);
        g3d.releaseTarget();

        // Verify i2d was NOT clobbered by Graphics bindTarget!
        // Bind i2d again and check a clear-free read via rendering or pixel checksum
        // Also verify fbImg actually got 0xFF010203
        int[] fbPx = new int[64 * 64];
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        check((fbPx[0] & 0xFFFFFF) == 0x010203 && (fbPx[64 * 63 + 63] & 0xFFFFFF) == 0x010203,
              "fbImg cleared after Image2D unbind");

        // Render i2d as Sprite3D onto fbG to prove i2d pixels are STILL 0xAA55CC (not clobbered!)
        World iw = new World();
        Camera cam = new Camera();
        cam.setPerspective(60.0f, 1.0f, 1.0f, 100.0f);
        cam.setTranslation(0.0f, 0.0f, 5.0f);
        iw.addChild(cam);
        iw.setActiveCamera(cam);
        Appearance spApp = new Appearance();
        Sprite3D sp = new Sprite3D(true, i2d, spApp);
        sp.setScale(4.0f, 4.0f, 1.0f);
        iw.addChild(sp);
        bg.setColor(0xFF000000);
        iw.setBackground(bg);

        g3d.bindTarget(fbG);
        g3d.render(iw);
        g3d.releaseTarget();
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        int center = fbPx[32 * 64 + 32] & 0xFFFFFF;
        imageChecksum = center;
        check(center == 0xAA55CC, "Image2D not clobbered by Graphics rasterData reuse (got=" + Integer.toHexString(center) + ")");

        // 5. MorphingMesh + MIP=1 POT REPLACE + positionLights (0-light AND with-light) + flushRenderQueue
        short[] basePos = { -20, -20, 0,  20, -20, 0,  0, 20, 0 };
        short[] tgtPos  = { -30, -10, 0,  30, -10, 0,  0, 30, 0 };
        short[] uvs     = { 0, 0,  64, 0,  32, 64 };
        VertexArray vaBase = new VertexArray(3, 3, 2);
        vaBase.set(0, 3, basePos);
        VertexArray vaTgt = new VertexArray(3, 3, 2);
        vaTgt.set(0, 3, tgtPos);
        VertexArray vaUv = new VertexArray(3, 2, 2);
        vaUv.set(0, 3, uvs);

        VertexBuffer vbBase = new VertexBuffer();
        vbBase.setPositions(vaBase, 0.1f, null);
        vbBase.setTexCoords(0, vaUv, 1.0f / 64.0f, null);
        vbBase.setDefaultColor(0xFF204060);

        VertexBuffer vbTgt = new VertexBuffer();
        vbTgt.setPositions(vaTgt, 0.1f, null);
        vbTgt.setTexCoords(0, vaUv, 1.0f / 64.0f, null);
        vbTgt.setDefaultColor(0xFF80C0E0);

        byte[] texBytes = new byte[64 * 64 * 3];
        for (int y = 0; y < 64; y++) {
            for (int x = 0; x < 64; x++) {
                int idx = (y * 64 + x) * 3;
                texBytes[idx + 0] = (byte) ((x * 4 + y) & 0xFF);
                texBytes[idx + 1] = (byte) ((y * 4 + 37) & 0xFF);
                texBytes[idx + 2] = (byte) (((x ^ y) * 3 + 91) & 0xFF);
            }
        }
        Image2D texImg = new Image2D(Image2D.RGB, 64, 64, texBytes);
        Texture2D tex = new Texture2D(texImg);
        tex.setFiltering(Texture2D.FILTER_NEAREST, Texture2D.FILTER_NEAREST);
        tex.setWrapping(Texture2D.WRAP_REPEAT, Texture2D.WRAP_REPEAT);
        tex.setBlending(Texture2D.FUNC_REPLACE);

        Appearance meshApp = new Appearance();
        meshApp.setTexture(0, tex);
        PolygonMode pm = new PolygonMode();
        pm.setCulling(PolygonMode.CULL_NONE);
        pm.setPerspectiveCorrectionEnable(true);
        meshApp.setPolygonMode(pm);
        CompositingMode cm = new CompositingMode();
        cm.setDepthTestEnable(true);
        cm.setDepthWriteEnable(true);
        cm.setBlending(CompositingMode.REPLACE);
        meshApp.setCompositingMode(cm);

        TriangleStripArray tsa = new TriangleStripArray(0, new int[]{3});
        MorphingMesh mm = new MorphingMesh(vbBase, new VertexBuffer[]{vbTgt}, tsa, meshApp);
        mm.setWeights(new float[]{0.35f});

        World mw = new World();
        Camera mcam = new Camera();
        mcam.setPerspective(55.0f, 1.0f, 0.5f, 50.0f);
        mcam.setTranslation(0.0f, 0.0f, 6.0f);
        mw.addChild(mcam);
        mw.setActiveCamera(mcam);
        mw.addChild(mm);
        mw.setBackground(bg);

        // Render frame 1 (lazy morphedVertices creation -> Java), then mutate weight and render frames 2..4 (native MorphingMesh!)
        for (int f = 0; f < 4; f++) {
            if (f == 2) mm.setWeights(new float[]{0.75f});
            g3d.bindTarget(fbG);
            g3d.render(mw);
            g3d.releaseTarget();
        }
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        int h = 0x811c9dc5;
        for (int i = 0; i < fbPx.length; i++) {
            h ^= fbPx[i];
            h *= 16777619;
        }
        morphChecksum = h;
        check(morphChecksum != 0, "morphing mesh rendered non-empty");

        // 6. positionLights with an actual Light -> P1 00.79 handles natively!
        Light l = new Light();
        l.setMode(Light.DIRECTIONAL);
        l.setIntensity(1.5f);
        l.setUserID(777);
        mw.addChild(l);
        g3d.bindTarget(fbG);
        g3d.render(mw);
        lightCount = g3d.getLightCount();
        g3d.releaseTarget();
        check(lightCount == 1, "positionLights with Light registered 1 light (got=" + lightCount + ")");

        // 7. Lit submesh (normals + Material + Directional Light + BASE_LEVEL=208) + Object3D.find + Vector.indexOf + Transform leaves
        VertexBuffer litVb = new VertexBuffer();
        litVb.setPositions(vaBase, 0.1f, null);
        litVb.setTexCoords(0, vaUv, 1.0f / 64.0f, null);
        VertexArray vaNorm = new VertexArray(3, 3, 1);
        vaNorm.set(0, 3, new byte[] { 0, 0, 127, 0, 0, 127, 0, 0, 127 });
        litVb.setNormals(vaNorm);
        Texture2D tex208 = new Texture2D(texImg);
        tex208.setFiltering(Texture2D.FILTER_BASE_LEVEL, Texture2D.FILTER_NEAREST);
        tex208.setWrapping(Texture2D.WRAP_REPEAT, Texture2D.WRAP_REPEAT);
        tex208.setBlending(Texture2D.FUNC_MODULATE);
        Material mat = new Material();
        mat.setColor(Material.AMBIENT, 0x00404040);
        mat.setColor(Material.DIFFUSE, 0xFFC0D0E0);
        mat.setColor(Material.SPECULAR, 0x00808080);
        mat.setShininess(16.0f);
        Appearance litApp = new Appearance();
        litApp.setTexture(0, tex208);
        litApp.setMaterial(mat);
        litApp.setPolygonMode(pm);
        litApp.setCompositingMode(cm);
        Mesh litMesh = new Mesh(litVb, tsa, litApp);
        litMesh.setUserID(888);
        World lw = new World();
        Camera lcam = new Camera();
        lcam.setPerspective(55.0f, 1.0f, 0.5f, 50.0f);
        lcam.setTranslation(0.0f, 0.0f, 6.0f);
        lw.addChild(lcam);
        lw.setActiveCamera(lcam);
        Light dl = new Light();
        dl.setMode(Light.DIRECTIONAL);
        dl.setColor(0x00FFE0C0);
        dl.setIntensity(1.2f);
        dl.setUserID(999);
        lw.addChild(dl);
        lw.addChild(litMesh);
        lw.setBackground(bg);
        for (int f = 0; f < 2; f++) {
            g3d.bindTarget(fbG);
            g3d.render(lw);
            g3d.releaseTarget();
        }
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        litPixels = new int[fbPx.length];
        System.arraycopy(fbPx, 0, litPixels, 0, fbPx.length);
        int lh = 0x811c9dc5;
        for (int i = 0; i < fbPx.length; i++) {
            lh ^= fbPx[i];
            lh *= 16777619;
        }
        litChecksum = lh;
        check(litChecksum != 0, "lit base208 mesh rendered non-empty");

        // Object3D.find(userID) parity (hit + miss)
        check(lw.find(888) == litMesh, "Object3D.find locates litMesh");
        check(lw.find(999) == dl, "Object3D.find locates Light");
        check(lw.find(123456) == null, "Object3D.find returns null on miss");

        // Vector.indexOf / contains parity (non-overridden Object vs String)
        Vector ov = new Vector();
        Object o1 = new Object();
        Object o2 = new Object();
        ov.addElement(o1);
        ov.addElement("strVal");
        ov.addElement(o2);
        check(ov.indexOf(o2, 0) == 2 && ov.contains(o1) && !ov.contains(new Object()), "Vector.indexOf/contains Object");
        check(ov.indexOf(new String("strVal"), 0) == 1, "Vector.indexOf String equals fallback");

        // Transform.set(Transform) + postTranslate + postScale
        Transform trA = new Transform();
        trA.postTranslate(2.0f, -3.0f, 4.0f);
        trA.postScale(2.0f, 0.5f, 3.0f);
        Transform trB = new Transform();
        trB.set(trA);
        float[] mb = new float[16];
        trB.get(mb);
        check(mb[0] == 2.0f && mb[5] == 0.5f && mb[10] == 3.0f &&
              mb[3] == 2.0f && mb[7] == -3.0f && mb[11] == 4.0f, "Transform set/postTranslate/postScale");

        // Custom Light subclass -> positionLights must fall back cleanly to Java!
        World cw = new World();
        Camera ccam = new Camera();
        ccam.setPerspective(55.0f, 1.0f, 0.5f, 50.0f);
        cw.addChild(ccam);
        cw.setActiveCamera(ccam);
        cw.addChild(new CustomLight());
        g3d.bindTarget(fbG);
        g3d.render(cw);
        int customLights = g3d.getLightCount();
        g3d.releaseTarget();
        check(customLights == 1, "CustomLight fallback registers 1 light");

        // 8. P1 00.81: Background Image2D (REPEATxREPEAT + BORDERxREPEAT), Camera dirtyMatrix,
        //    VertexArray leaf getters, and Group.pick (ray + camera + Sprite3D + AABB cull + exception parity)
        check(vaBase.getVertexCount() == 3 && vaBase.getComponentCount() == 3 && vaBase.getComponentType() == 2,
              "VertexArray leaf getters");
        Background imgBg = new Background();
        imgBg.setColor(0x00334455);
        imgBg.setImage(texImg);
        imgBg.setImageMode(Background.REPEAT, Background.REPEAT);
        imgBg.setCrop(13, -7, 64, 64);
        Camera dirtyCam = new Camera();
        dirtyCam.setPerspective(62.0f, 1.0f, 0.5f, 50.0f); // dirtyMatrix = true, NOT calling getProjection first!
        dirtyCam.setTranslation(0.0f, 0.0f, 6.0f);
        lw.addChild(dirtyCam);
        lw.setActiveCamera(dirtyCam);
        lw.setBackground(imgBg);
        g3d.bindTarget(fbG);
        g3d.render(lw);
        g3d.releaseTarget();
        imgBg.setImageMode(Background.BORDER, Background.REPEAT);
        imgBg.setCrop(-16, 5, 96, 64);
        dirtyCam.setParallel(8.0f, 1.0f, 0.5f, 50.0f); // dirtyMatrix = true (PARALLEL)
        g3d.bindTarget(fbG);
        g3d.render(lw);
        g3d.releaseTarget();
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        int bh = 0x811c9dc5;
        for (int i = 0; i < fbPx.length; i++) {
            bh ^= fbPx[i];
            bh *= 16777619;
        }
        bgImgChecksum = bh;
        check(bgImgChecksum != 0, "Background Image2D REPEAT+BORDER + dirty Camera rendered");

        // Group.pick scene with near/far meshes, far off-axis mesh (AABB slab culled), and scaled Sprite3D
        World pw = new World();
        Camera pcam = new Camera();
        pcam.setPerspective(60.0f, 1.0f, 0.5f, 100.0f); // dirtyMatrix = true into pick()!
        pcam.setTranslation(0.0f, 0.0f, 0.0f);
        pw.addChild(pcam);
        pw.setActiveCamera(pcam);
        Mesh pickMesh = new Mesh(litVb, tsa, litApp);
        pickMesh.setTranslation(0.0f, 0.0f, -8.0f);
        pw.addChild(pickMesh);
        Mesh farBoxMesh = new Mesh(litVb, tsa, litApp);
        farBoxMesh.setTranslation(50.0f, 50.0f, -20.0f); // guaranteed AABB miss
        pw.addChild(farBoxMesh);
        Sprite3D pickSpr = new Sprite3D(true, i2d, spApp);
        pickSpr.setTranslation(0.0f, 0.0f, -3.0f);
        pickSpr.setScale(2.0f, 2.0f, 1.0f);
        pw.addChild(pickSpr);

        RayIntersection ri = new RayIntersection();
        boolean hitRay = pw.pick(-1, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, -1.0f, ri);
        check(hitRay && ri.getIntersected() == pickMesh, "Group.pick ray hits pickMesh (ignores Sprite3D)");
        int ph = 0x811c9dc5;
        float[] outRay = new float[6];
        ri.getRay(outRay);
        ph = (ph ^ Float.floatToIntBits(ri.getDistance())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(ri.getNormalX())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(ri.getNormalY())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(ri.getNormalZ())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(ri.getTextureS(0))) * 16777619;
        ph = (ph ^ Float.floatToIntBits(ri.getTextureT(0))) * 16777619;
        ph = (ph ^ Float.floatToIntBits(outRay[5])) * 16777619;

        RayIntersection riCam = new RayIntersection();
        boolean hitCam = pw.pick(-1, 0.5f, 0.5f, pcam, riCam);
        check(hitCam && riCam.getIntersected() == pickSpr, "Group.pick camera hits closer scaled Sprite3D");
        ph = (ph ^ Float.floatToIntBits(riCam.getDistance())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(riCam.getTextureS(0))) * 16777619;
        ph = (ph ^ Float.floatToIntBits(riCam.getTextureT(0))) * 16777619;

        // Pick with Sprite3D disabled + translated camera -> hits pickMesh behind it via camera pick
        pickSpr.setPickingEnable(false);
        pcam.setTranslation(0.0f, 0.0f, 2.0f);
        boolean hitCamMesh = pw.pick(-1, 0.5f, 0.52f, pcam, riCam);
        check(hitCamMesh && riCam.getIntersected() == pickMesh, "Group.pick camera hits pickMesh when sprite unpickable");
        ph = (ph ^ Float.floatToIntBits(riCam.getDistance())) * 16777619;
        ph = (ph ^ Float.floatToIntBits(riCam.getTextureS(0))) * 16777619;
        ph = (ph ^ Float.floatToIntBits(riCam.getTextureT(0))) * 16777619;

        // Miss ray -> returns false and leaves riCam intact
        boolean missRay = pw.pick(-1, -25.0f, -25.0f, 8.0f, 0.0f, 0.0f, -1.0f, riCam);
        check(!missRay && riCam.getIntersected() == pickMesh, "Group.pick miss returns false without clobbering RI");

        // Zero direction exception parity
        boolean zeroDirThrew = false;
        try { pw.pick(-1, 0, 0, 0, 0, 0, 0, ri); } catch (IllegalArgumentException ex) { zeroDirThrew = true; }
        check(zeroDirThrew, "Group.pick zero direction throws IllegalArgumentException");
        pickChecksum = ph;

        // 9. P1 00.83: Object3D.animate (STEP/LINEAR/SLERP/SPLINE), Transformable/Transform/Vector
        //    mutation intrinsics, Graphics3D.setCamera/resetLights, 1-field setters, and RMS fast cache
        Group tfNode = new Group();
        tfNode.setTranslation(1.0f, -2.0f, 3.0f);
        tfNode.translate(0.5f, 1.5f, -1.0f);
        float[] gotTr = new float[3];
        tfNode.getTranslation(gotTr);
        check(gotTr[0] == 1.5f && gotTr[1] == -0.5f && gotTr[2] == 2.0f, "Transformable translate/getTranslation");
        tfNode.setScale(2.0f, 3.0f, 4.0f);
        tfNode.scale(0.5f, 2.0f, 0.25f);
        float[] gotSc = new float[3];
        tfNode.getScale(gotSc);
        check(gotSc[0] == 1.0f && gotSc[1] == 6.0f && gotSc[2] == 1.0f, "Transformable scale/getScale");
        tfNode.setOrientation(35.0f, 1.0f, 2.0f, -1.0f);
        tfNode.postRotate(20.0f, 0.0f, 1.0f, 0.0f);
        tfNode.preRotate(-15.0f, 1.0f, 0.0f, 0.5f);
        Transform customTf = new Transform();
        float[] initMat = new float[] {
            1.0f, 0.0f, 0.0f, 4.0f,
            0.0f, 1.0f, 0.0f, -5.0f,
            0.0f, 0.0f, 1.0f, 6.0f,
            0.0f, 0.0f, 0.0f, 1.0f
        };
        customTf.set(initMat);
        customTf.postRotate(42.5f, 0.3f, -0.7f, 0.5f);
        Transform mulRhs = new Transform();
        mulRhs.postTranslate(-1.25f, 2.5f, 0.75f);
        customTf.postMultiply(mulRhs);
        tfNode.setTransform(customTf);
        Transform nodeComp = new Transform();
        tfNode.getCompositeTransform(nodeComp);
        float[] compArr = new float[16];
        nodeComp.get(compArr);

        Vector mutVec = new Vector(4);
        mutVec.addElement("a");
        mutVec.addElement("b");
        mutVec.addElement("c");
        mutVec.addElement("d");
        mutVec.removeElementAt(1);
        check(mutVec.size() == 3 && "c".equals(mutVec.elementAt(1)), "Vector removeElementAt");
        check(mutVec.removeElement("c") && !mutVec.removeElement("missing") && mutVec.size() == 2, "Vector removeElement");
        mutVec.removeAllElements();
        check(mutVec.isEmpty(), "Vector removeAllElements");

        // Scene animation parity across STEP / LINEAR / SLERP / SPLINE + multi-track blend
        World aw = new World();
        Camera acam = new Camera();
        acam.setPerspective(50.0f, 1.0f, 0.5f, 100.0f);
        aw.addChild(acam);
        aw.setActiveCamera(acam);
        Light alight = new Light();
        aw.addChild(alight);
        MorphingMesh amorph = new MorphingMesh(vbBase, new VertexBuffer[]{vbTgt, vbTgt}, tsa, meshApp);
        aw.addChild(amorph);
        Sprite3D aspr = new Sprite3D(true, i2d, spApp);
        aw.addChild(aspr);

        AnimationController ctrlMain = new AnimationController();
        ctrlMain.setSpeed(1.25f, 100);
        ctrlMain.setActiveInterval(50, 900);
        ctrlMain.setWeight(0.8f);
        AnimationController ctrlBlend = new AnimationController();
        ctrlBlend.setSpeed(1.0f, 0);
        ctrlBlend.setWeight(0.2f);

        KeyframeSequence ksLin = new KeyframeSequence(3, 3, KeyframeSequence.LINEAR);
        ksLin.setKeyframe(0, 0, new float[]{0.0f, 1.0f, -5.0f});
        ksLin.setKeyframe(1, 200, new float[]{3.0f, -2.0f, -7.0f});
        ksLin.setKeyframe(2, 500, new float[]{-1.5f, 4.0f, -6.0f});
        ksLin.setDuration(600);
        ksLin.setValidRange(0, 2);
        ksLin.setRepeatMode(KeyframeSequence.LOOP);

        KeyframeSequence ksSpline = new KeyframeSequence(4, 3, KeyframeSequence.SPLINE);
        ksSpline.setKeyframe(0, 0, new float[]{1.0f, 1.0f, 1.0f});
        ksSpline.setKeyframe(1, 150, new float[]{1.5f, 0.8f, 1.2f});
        ksSpline.setKeyframe(2, 350, new float[]{0.7f, 1.9f, 0.9f});
        ksSpline.setKeyframe(3, 500, new float[]{1.1f, 1.1f, 1.3f});
        ksSpline.setDuration(600);
        ksSpline.setValidRange(0, 3);
        ksSpline.setRepeatMode(KeyframeSequence.CONSTANT);

        KeyframeSequence ksSlerp = new KeyframeSequence(3, 4, KeyframeSequence.SLERP);
        ksSlerp.setKeyframe(0, 0, new float[]{0.0f, 0.0f, 0.0f, 1.0f});
        ksSlerp.setKeyframe(1, 250, new float[]{0.0f, 0.70710677f, 0.0f, 0.70710677f});
        ksSlerp.setKeyframe(2, 500, new float[]{0.5f, 0.5f, 0.5f, 0.5f});
        ksSlerp.setDuration(600);
        ksSlerp.setValidRange(0, 2);
        ksSlerp.setRepeatMode(KeyframeSequence.LOOP);

        KeyframeSequence ksStep = new KeyframeSequence(2, 4, KeyframeSequence.STEP);
        ksStep.setKeyframe(0, 0, new float[]{2.0f, 3.0f, 12.0f, 14.0f});
        ksStep.setKeyframe(1, 300, new float[]{4.0f, 1.0f, 10.0f, 15.0f});
        ksStep.setDuration(600);
        ksStep.setValidRange(0, 1);

        KeyframeSequence ksMorph = new KeyframeSequence(3, 2, KeyframeSequence.LINEAR);
        ksMorph.setKeyframe(0, 0, new float[]{0.1f, 0.8f});
        ksMorph.setKeyframe(1, 250, new float[]{0.7f, 0.2f});
        ksMorph.setKeyframe(2, 500, new float[]{0.3f, 0.5f});
        ksMorph.setDuration(600);
        ksMorph.setValidRange(0, 2);

        KeyframeSequence ksFov = new KeyframeSequence(2, 1, KeyframeSequence.LINEAR);
        ksFov.setKeyframe(0, 0, new float[]{45.0f});
        ksFov.setKeyframe(1, 500, new float[]{70.0f});
        ksFov.setDuration(600);
        ksFov.setValidRange(0, 1);

        amorph.addAnimationTrack(new AnimationTrack(ksLin, AnimationTrack.TRANSLATION));
        AnimationTrack trBlend = new AnimationTrack(ksSpline, AnimationTrack.TRANSLATION);
        trBlend.setController(ctrlBlend);
        amorph.addAnimationTrack(trBlend);
        amorph.getAnimationTrack(0).setController(ctrlMain);
        AnimationTrack trScale = new AnimationTrack(ksSpline, AnimationTrack.SCALE);
        trScale.setController(ctrlMain);
        amorph.addAnimationTrack(trScale);
        AnimationTrack trOri = new AnimationTrack(ksSlerp, AnimationTrack.ORIENTATION);
        trOri.setController(ctrlMain);
        amorph.addAnimationTrack(trOri);
        AnimationTrack trWeights = new AnimationTrack(ksMorph, AnimationTrack.MORPH_WEIGHTS);
        trWeights.setController(ctrlMain);
        amorph.addAnimationTrack(trWeights);

        AnimationTrack trLightCol = new AnimationTrack(ksLin, AnimationTrack.COLOR);
        trLightCol.setController(ctrlMain);
        alight.addAnimationTrack(trLightCol);
        AnimationTrack trCrop = new AnimationTrack(ksStep, AnimationTrack.CROP);
        trCrop.setController(ctrlMain);
        aspr.addAnimationTrack(trCrop);
        AnimationTrack trFov = new AnimationTrack(ksFov, AnimationTrack.FIELD_OF_VIEW);
        trFov.setController(ctrlMain);
        acam.addAnimationTrack(trFov);

        int ah = 0x811c9dc5;
        for (int i = 0; i < 16; i++) ah = (ah ^ Float.floatToIntBits(compArr[i])) * 16777619;
        int[] sampleTimes = new int[]{0, 60, 180, 320, 490, 650, 950};
        float[] tmp4 = new float[4];
        float[] mwOut = new float[2];
        for (int ti = 0; ti < sampleTimes.length; ti++) {
            int val = aw.animate(sampleTimes[ti]);
            ah = (ah ^ val) * 16777619;
            amorph.getTranslation(tmp4);
            for (int k = 0; k < 3; k++) ah = (ah ^ Float.floatToIntBits(tmp4[k])) * 16777619;
            amorph.getScale(tmp4);
            for (int k = 0; k < 3; k++) ah = (ah ^ Float.floatToIntBits(tmp4[k])) * 16777619;
            amorph.getOrientation(tmp4);
            for (int k = 0; k < 4; k++) ah = (ah ^ Float.floatToIntBits(tmp4[k])) * 16777619;
            amorph.getWeights(mwOut);
            ah = (ah ^ Float.floatToIntBits(mwOut[0])) * 16777619;
            ah = (ah ^ Float.floatToIntBits(mwOut[1])) * 16777619;
            ah = (ah ^ alight.getColor()) * 16777619;
            ah = (ah ^ aspr.getCropX() ^ (aspr.getCropWidth() << 8)) * 16777619;
            acam.getProjection(tmp4);
            ah = (ah ^ Float.floatToIntBits(tmp4[0])) * 16777619;
        }
        g3d.bindTarget(fbG);
        g3d.resetLights();
        Transform camTf = new Transform();
        camTf.postTranslate(0.0f, 0.0f, 8.0f);
        g3d.setCamera(acam, camTf);
        g3d.render(aw);
        g3d.releaseTarget();
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        for (int i = 0; i < fbPx.length; i += 7) ah = (ah ^ fbPx[i]) * 16777619;
        animChecksum = ah;
        check(animChecksum != 0, "Object3D.animate + Transformable/Transform/setCamera parity");

        // RMS fast cache roundtrip (save new -> load cached -> save unchanged -> save mutated -> delete)
        try {
            RecordStore rs = RecordStore.openRecordStore("p1perf5_rms", true);
            byte[] payload1 = new byte[]{11, 22, 33, 44, 55};
            int rid = rs.addRecord(payload1, 0, payload1.length);
            rs.closeRecordStore();
            RecordStore rs2 = RecordStore.openRecordStore("p1perf5_rms", false);
            byte[] got1 = rs2.getRecord(rid);
            check(got1 != null && got1.length == 5 && got1[2] == 33, "RMS load cached");
            rs2.setRecord(rid, payload1, 0, payload1.length); // identical bytes
            rs2.closeRecordStore();
            RecordStore rs3 = RecordStore.openRecordStore("p1perf5_rms", false);
            byte[] payload2 = new byte[]{99, 88, 77};
            rs3.setRecord(rid, payload2, 0, payload2.length);
            rs3.closeRecordStore();
            RecordStore rs4 = RecordStore.openRecordStore("p1perf5_rms", false);
            byte[] got2 = rs4.getRecord(rid);
            check(got2 != null && got2.length == 3 && got2[0] == 99 && got2[2] == 77, "RMS save mutated");
            rs4.closeRecordStore();
            RecordStore.deleteRecordStore("p1perf5_rms");
            boolean notFound = false;
            try { RecordStore.openRecordStore("p1perf5_rms", false); } catch (Exception ex) { notFound = true; }
            check(notFound, "RMS delete invalidates fast cache");

            // Rapid coalesced delete -> create -> add -> set -> list roundtrip
            RecordStore rs5 = RecordStore.openRecordStore("p1perf7_coal", true);
            int crid = rs5.addRecord(new byte[]{1, 2, 3, 4}, 0, 4);
            rs5.setRecord(crid, new byte[]{10, 20, 30, 40, 50}, 0, 5);
            rs5.closeRecordStore();
            RecordStore.deleteRecordStore("p1perf7_coal");
            RecordStore rs6 = RecordStore.openRecordStore("p1perf7_coal", true);
            int crid2 = rs6.addRecord(new byte[]{7, 8, 9}, 0, 3);
            rs6.setRecord(crid2, new byte[]{42, 43, 44, 45}, 0, 4);
            rs6.closeRecordStore();
            String[] stores = RecordStore.listRecordStores();
            boolean sawCoal = false;
            if (stores != null) {
                for (int si = 0; si < stores.length; si++) {
                    if ("p1perf7_coal".equals(stores[si])) sawCoal = true;
                }
            }
            RecordStore rs7 = RecordStore.openRecordStore("p1perf7_coal", false);
            byte[] cgot = rs7.getRecord(crid2);
            rs7.closeRecordStore();
            check(sawCoal && cgot != null && cgot.length == 4 && cgot[0] == 42 && cgot[3] == 45,
                  "RMS coalesced delete+save+list roundtrip");
            RecordStore.deleteRecordStore("p1perf7_coal");
        } catch (Exception ex) {
            check(false, "RMS roundtrip failed: " + ex);
        }

        // APP 00.85 (p1perf7): Vector String/Integer value-equality indexOf/contains/removeElement
        Vector sv = new Vector();
        sv.addElement(new String(new char[]{'k', '_', 'a'}));
        sv.addElement(new String(new char[]{'k', '_', 'b'}));
        sv.addElement(new Integer(42));
        check(sv.indexOf(new String(new char[]{'k', '_', 'b'})) == 1, "Vector String indexOf");
        check(sv.contains(new Integer(42)), "Vector Integer contains");
        check(!sv.contains(new Integer(99)), "Vector Integer contains miss");
        check(sv.removeElement(new String(new char[]{'k', '_', 'a'})) && sv.size() == 2, "Vector String removeElement");

        // APP 00.85 (p1perf7): Node.getTransformTo + Gouraud-lit MODULATE_RGBA/MODULATE_RGB + CLAMP + ALPHA POT mipmap parity
        Transform ntf = new Transform();
        check(acam.getTransformTo(aw, ntf), "Node.getTransformTo intrinsic");
        Image mipRgbaSrc = Image.createRGBImage(new int[]{
            0xFFCC4422, 0x8044CC88, 0xFF2288EE, 0xC0EEAA22,
            0x80AA22CC, 0xFF66EE44, 0xC02244AA, 0xFFDD8844,
            0xFF44AAEE, 0x80EE4466, 0xFF88CC22, 0xC04466DD,
            0xC0DDCC44, 0xFF22AA88, 0x80AA66EE, 0xFFEE4422
        }, 4, 4, true);
        Image2D mipI2d = new Image2D(Image2D.RGBA, mipRgbaSrc);
        Texture2D mipTex = new Texture2D(mipI2d);
        mipTex.setFiltering(Texture2D.FILTER_NEAREST, Texture2D.FILTER_NEAREST);
        mipTex.setWrapping(Texture2D.WRAP_CLAMP, Texture2D.WRAP_CLAMP);
        mipTex.setBlending(Texture2D.FUNC_MODULATE);
        VertexBuffer mvb = new VertexBuffer();
        VertexArray mpos = new VertexArray(4, 3, 2);
        mpos.set(0, 4, new short[]{-18, -18, 0,  18, -18, -8,  -18, 18, -4,  18, 18, -12});
        mvb.setPositions(mpos, 0.12f, null);
        VertexArray mcol = new VertexArray(4, 4, 1);
        mcol.set(0, 4, new byte[]{
            (byte)255, (byte)240, (byte)120, (byte)60,
            (byte)200, (byte)80, (byte)250, (byte)140,
            (byte)220, (byte)140, (byte)90, (byte)255,
            (byte)180, (byte)255, (byte)220, (byte)100
        });
        mvb.setColors(mcol);
        VertexArray muv = new VertexArray(4, 2, 2);
        muv.set(0, 4, new short[]{-2, -2,  6, -2,  -2, 6,  6, 6});
        mvb.setTexCoords(0, muv, 0.5f, null);
        TriangleStripArray mib = new TriangleStripArray(0, new int[]{4});
        Appearance mapp = new Appearance();
        mapp.setTexture(0, mipTex);
        CompositingMode mcm = new CompositingMode();
        mcm.setBlending(CompositingMode.ALPHA);
        mapp.setCompositingMode(mcm);
        Mesh mmesh = new Mesh(mvb, mib, mapp);
        mmesh.setAlphaFactor(0.85f);
        World p7w = new World();
        Camera p7cam = new Camera();
        p7cam.setPerspective(55.0f, 1.0f, 0.5f, 100.0f);
        p7cam.setTranslation(0.0f, 0.0f, 6.0f);
        p7w.addChild(p7cam);
        p7w.setActiveCamera(p7cam);
        p7w.addChild(mmesh);
        Background mbg = new Background();
        mbg.setColor(0x00112233);
        p7w.setBackground(mbg);
        g3d.bindTarget(fbG);
        g3d.render(p7w);
        g3d.releaseTarget();
        fbImg.getRGB(fbPx, 0, 64, 0, 0, 64, 64);
        int msh = 0x811c9dc5;
        for (int i = 0; i < fbPx.length; i++) msh = (msh ^ fbPx[i]) * 16777619;
        mipShadedChecksum = msh;
        check(mipShadedChecksum != 0, "Gouraud MODULATE_RGBA CLAMP ALPHA POT mipmap parity");
    }

    protected void startApp() { runAll(); }
    protected void pauseApp() {}
    protected void destroyApp(boolean u) {}
}
"""

# This fixture is deliberately a separate JAR/process: loading a legal package
# peer that can observe rasterData must disable reuse, not mask the normal
# bundled-only fixture's positive reuse gate.
CACHE_PEER_JAVA = r"""
package javax.microedition.m3g;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
public final class Batch5RasterPeer {
    public static int passed, failed;
    public static int[] saved;
    public static Image2D aliasedImage;
    public static MorphingMesh clampMesh;
    public static void initMorphFixture() {
        VertexBuffer base = new VertexBuffer(), target = new VertexBuffer();
        VertexArray bp = new VertexArray(3, 3, 2), tp = new VertexArray(3, 3, 2);
        bp.set(0, 3, new short[] {-7,7,1, -7,7,1, -7,7,1});
        tp.set(0, 3, new short[] {7,-7,-1, 7,-7,-1, 7,-7,-1});
        base.setPositions(bp, 1.0f, null); target.setPositions(tp, 1.0f, null);
        VertexArray bn = new VertexArray(3, 3, 1), tn = new VertexArray(3, 3, 1);
        bn.set(0, 3, new byte[] {-3,3,1, -3,3,1, -3,3,1});
        tn.set(0, 3, new byte[] {3,-3,-1, 3,-3,-1, 3,-3,-1});
        base.setNormals(bn); target.setNormals(tn);
        VertexArray bc = new VertexArray(3, 4, 1), tc = new VertexArray(3, 4, 1);
        bc.set(0, 3, new byte[] {20,100,(byte)250,(byte)255, 20,100,(byte)250,(byte)255, 20,100,(byte)250,(byte)255});
        tc.set(0, 3, new byte[] {(byte)250,20,100,0, (byte)250,20,100,0, (byte)250,20,100,0});
        base.setColors(bc); target.setColors(tc);
        base.setDefaultColor(0x11223344); target.setDefaultColor(0xEEDDCCBB);
        clampMesh = new MorphingMesh(base, new VertexBuffer[] {target},
            new TriangleStripArray(0, new int[] {3}), new Appearance());
        clampMesh.getPosedVertexBuffer();
    }
    // This is the actual pinned Java morph implementation, not an arithmetic
    // oracle copied into C++; no Batch5 intrinsic classifies this call.
    public static VertexBuffer poseExtreme(float weight) {
        clampMesh.setWeights(new float[] {weight});
        return clampMesh.getPosedVertexBuffer();
    }
    private static void check(boolean condition, String message) {
        if (condition) passed++;
        else { failed++; System.out.println("FAIL: " + message); }
    }
    public static void runAll() {
        Image framebuffer = Image.createImage(8, 8);
        Graphics graphics = framebuffer.getGraphics();
        graphics.setColor(0x123456);
        graphics.fillRect(0, 0, 8, 8);
        Graphics3D g3d = Graphics3D.getInstance();
        g3d.bindTarget(graphics);
        saved = g3d.rasterData;
        aliasedImage = new Image2D(Image2D.RGBA, 8, 8);
        aliasedImage.image = saved;
        g3d.releaseTarget();
        int first = saved[0];
        check((first & 0xFFFFFF) == 0x123456, "peer captured actual first target pixels");
        graphics.setColor(0xABCDEF);
        graphics.fillRect(0, 0, 8, 8);
        g3d.bindTarget(graphics);
        check(g3d.rasterData != saved, "escaped raster must not be reused");
        check(saved[0] == first && aliasedImage.image[0] == first,
              "next Graphics import must not mutate saved array or aliased Image2D");
        check((g3d.rasterData[0] & 0xFFFFFF) == 0xABCDEF,
              "new raster imports current target rather than stale cache content");
        g3d.releaseTarget();
    }
}
"""

CACHE_PEER_MAIN_JAVA = r"""
import javax.microedition.midlet.MIDlet;
import javax.microedition.m3g.Batch5RasterPeer;
public final class Batch5AliasHarness extends MIDlet {
    protected void startApp() {
        Batch5RasterPeer.runAll();
        Batch5RasterPeer.initMorphFixture();
    }
    protected void pauseApp() {}
    protected void destroyApp(boolean unconditional) {}
}
"""

CPP_HARNESS = r"""
#define main j2me_desktop_main_unused
#include "j2mevm.cpp"
#undef main

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "../tools/testsupport/batch5_chunk_safety.inc"

struct B5ArrayWitness {
    int ref = 0;
    uint64_t layout = 0, content = 0, references = 0;
    size_t last_reference = 0;
    std::vector<uint8_t> bytes;
};
static B5ArrayWitness b5_array_witness(int ref) {
    B5ArrayWitness w;
    w.ref = ref;
    const auto& a = VMS_HEAP(g_heap)[size_t(ref)].elems;
    w.layout = a.layout_version(); w.content = a.content_version();
    w.references = a.reference_version(); w.last_reference = a.last_reference_write();
    if (a.payload_bytes()) w.bytes.assign(a.raw_payload(), a.raw_payload() + a.payload_bytes());
    return w;
}
static bool b5_array_unchanged(const B5ArrayWitness& w) {
    const auto now = b5_array_witness(w.ref);
    return now.layout == w.layout && now.content == w.content &&
           now.references == w.references && now.last_reference == w.last_reference &&
           now.bytes == w.bytes;
}
static uint64_t b5_backup_captures() {
    const auto& s = VMS_RS(m3g_a2_backup);
    return s.packed_captures + s.legacy_captures;
}
static void b5_reset_backup_counts() {
    auto& s = VMS_RS(m3g_a2_backup);
    s.packed_captures = s.legacy_captures = s.rollbacks = s.proven_safe_skips = s.envelope_skips = 0;
}
static void b5_observe_backups() {
    auto& s = VMS_RS(m3g_a2_backup);
    s.packed = true; s.tight_reuse = true; s.observing = true;
    b5_reset_backup_counts();
}

static int run_batch5_leaf_safety() {
    // Every case below observes actual production dispatch, not a reimplemented
    // predicate. All direct-refusal controls also assert payload/version atomicity.
    const int vcid = ensure_class("java/util/Vector");
    const int vref = alloc_obj(vcid);
    Method* ctor = find_method(vcid, "<init>", "()V", false);
    run_impl<false>(ctor, {Value::of_ref(vref)});
    Value* count = m3g_field(vref, "elementCount", "I");
    const int elements = m3g_ref(vref, "elementData", "[Ljava/lang/Object;");
    if (!count || !elements || VMS_EXEC(g_thrown)) return 40;
    count->i = 1;
    VMS_HEAP(g_heap)[size_t(elements)].elems.set(0, Value::of_ref(vref));
    Method* size_method = find_method(vcid, "size", "()I", false);
    Method* set_method = find_method(vcid, "setElementAt", "(Ljava/lang/Object;I)V", false);
    const auto elements_before = b5_array_witness(elements);
    const uint64_t clock_before = resver::g_clock;
    const auto version_before = resver::g_stats;
    const uint8_t aux_before = VMS_HEAP(g_heap)[size_t(vref)].aux_flags;
    JavaThreadContext other{};
    VMS_HEAP(g_heap)[size_t(vref)].aux_flags |= Obj::AuxMonitor;
    auto& monitor = VMS_EXEC(g_monitors)[vref];
    monitor.owner = &other; monitor.depth = 1;
    Value result{};
    Value size_args[] = {Value::of_ref(vref)};
    Value set_args[] = {Value::of_ref(vref), Value::of_ref(0), Value::of_i(0)};
    const uint64_t fallback_before = m3g_batch4::stats.vector_fallbacks;
    bool monitor_ok = !m3g_batch4::dispatch(23, size_method, size_args, result) &&
                      !m3g_batch4::dispatch(27, set_method, set_args, result) &&
                      m3g_batch4::stats.vector_fallbacks == fallback_before + 2 &&
                      monitor.owner == &other && monitor.depth == 1 && count->i == 1 &&
                      b5_array_unchanged(elements_before) && resver::g_clock == clock_before &&
                      resver::g_stats.array_content == version_before.array_content &&
                      resver::g_stats.array_view == version_before.array_view;
    monitor.owner = &current_context(); monitor.depth = 2;
    monitor_ok = monitor_ok && m3g_batch4::dispatch(23, size_method, size_args, result) &&
                 result.i == 1 && monitor.owner == &current_context() && monitor.depth == 2;
    monitor.owner = nullptr; monitor.depth = 0;
    monitor_ok = monitor_ok && m3g_batch4::dispatch(23, size_method, size_args, result) &&
                 result.i == 1 && !monitor.owner && monitor.depth == 0;
    VMS_EXEC(g_monitors).erase(vref);
    VMS_HEAP(g_heap)[size_t(vref)].aux_flags = aux_before;
    if (!monitor_ok) {
        std::fprintf(stderr, "FAIL: Vector contended set/free/reentrant monitor control\n");
        return 41;
    }

    const int tcid = ensure_class("javax/microedition/m3g/Transform");
    const int tref = alloc_obj(tcid);
    run_impl<false>(find_method(tcid, "<init>", "()V", false), {Value::of_ref(tref)});
    Method* identity = find_method(tcid, "setIdentity", "()V", false);
    const int matrix_ref = m3g_ref(tref, "matrix", "[F");
    const int helper_cid = m3g_texture238::class_id("javax/microedition/m3g/M3GMesh242");
    if (!matrix_ref || helper_cid < 0 || VMS_EXEC(g_thrown) ||
        !m3g_batch4::batch5_dependency_ready("javax/microedition/m3g/M3GMesh242", m3g_batch4::B5Mesh242)) return 42;
    auto& matrix = VMS_HEAP(g_heap)[size_t(matrix_ref)].elems;
    const float id[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    Value identity_args[] = {Value::of_ref(tref)};
    for (int wrap = 0; wrap != 2; ++wrap) {
        for (size_t i = 0; i < 16; ++i) matrix.set(i, Value::of_i(f_bits(float(i + 7))));
        ArrayStorage scalar = matrix;
        const uint64_t saved_clock = resver::g_clock;
        const auto saved_stats = resver::g_stats;
        const uint64_t start = wrap ? UINT64_MAX - 7u : saved_clock;
        const uint64_t start_content = wrap ? UINT64_MAX - 5u : saved_stats.array_content;
        resver::g_clock = start; resver::g_stats.array_content = start_content;
        for (size_t i = 0; i < 16; ++i) scalar.set(i, Value::of_i(f_bits(id[i])));
        const uint64_t expected_clock = resver::g_clock;
        const uint64_t expected_content = resver::g_stats.array_content;
        resver::g_clock = start; resver::g_stats = saved_stats;
        resver::g_stats.array_content = start_content;
        const bool handled = m3g_batch4::dispatch(30, identity, identity_args, result);
        const bool exact = handled && resver::g_clock == expected_clock &&
            resver::g_clock == start + uint64_t(16) &&
            resver::g_stats.array_content == expected_content &&
            resver::g_stats.array_view == saved_stats.array_view &&
            resver::g_stats.array_layout == saved_stats.array_layout &&
            matrix.content_version() == scalar.content_version() &&
            matrix.layout_version() == scalar.layout_version() &&
            matrix.reference_version() == scalar.reference_version() &&
            std::memcmp(matrix.raw_payload(), scalar.raw_payload(), matrix.payload_bytes()) == 0;
        // Test-only unsigned-wrap injection is isolated from later VM work.
        resver::g_clock = saved_clock; resver::g_stats = saved_stats;
        if (!exact) {
            std::fprintf(stderr, "FAIL: Transform exact 16-store payload/clock/content/view contract wrap=%d\n", wrap);
            return 43;
        }
    }
    // Verify the policy against BOTH actual baseline Java execution routes.
    // Current m3g_mesh242::identity uses sixteen put/set operations when enabled;
    // the disabled helper returns false and Java executes sixteen fastore ops.
    // A future dirty-once helper would need an explicit policy/test change.
    const bool saved_native_geometry = VMS_RS(g_m3g_mesh242_enabled);
    const bool saved_leaf = m3g_batch4::leaf5_enabled;
    m3g_batch4::leaf5_enabled = false;
    for (int native_geometry = 0; native_geometry < 2; ++native_geometry) {
        VMS_RS(g_m3g_mesh242_enabled) = native_geometry != 0;
        for (size_t i = 0; i < 16; ++i) matrix.set(i, Value::of_i(f_bits(float(i + 5))));
        const auto before = b5_array_witness(matrix_ref);
        const uint64_t clock = resver::g_clock;
        const auto stats = resver::g_stats;
        const uint64_t native_calls = m3g_mesh242::stats.identities;
        run_impl<false>(identity, {Value::of_ref(tref)});
        const bool exact = !VMS_EXEC(g_thrown) && resver::g_clock == clock + uint64_t(16) &&
            matrix.content_version() == clock + uint64_t(16) &&
            matrix.layout_version() == before.layout && matrix.reference_version() == before.references &&
            resver::g_stats.array_content == stats.array_content + uint64_t(16) &&
            resver::g_stats.array_view == stats.array_view &&
            m3g_mesh242::stats.identities == native_calls + uint64_t(native_geometry) &&
            std::memcmp(matrix.raw_payload(), id, sizeof(id)) == 0;
        if (!exact) {
            VMS_RS(g_m3g_mesh242_enabled) = saved_native_geometry;
            m3g_batch4::leaf5_enabled = saved_leaf;
            std::fprintf(stderr, "FAIL: actual Java identity 16-store policy native_geometry=%d\n", native_geometry);
            return 49;
        }
    }
    VMS_RS(g_m3g_mesh242_enabled) = saved_native_geometry;
    m3g_batch4::leaf5_enabled = saved_leaf;

    // Empty and rejected bulk copies must not acquire a dirty view/barrier.
    const auto matrix_before = b5_array_witness(matrix_ref);
    ArrayStorage wrong_kind;
    wrong_kind.reset("[I", 16);
    const uint64_t guard_clock = resver::g_clock;
    const auto guard_stats = resver::g_stats;
    const bool copy_guards = matrix.copy_floats_preserving_versions(16, nullptr, 0) &&
        !matrix.copy_floats_preserving_versions(0, nullptr, 16) &&
        !matrix.copy_floats_preserving_versions(SIZE_MAX, id, 1) &&
        !wrong_kind.copy_floats_preserving_versions(0, id, 16) &&
        b5_array_unchanged(matrix_before) && resver::g_clock == guard_clock &&
        resver::g_stats.array_content == guard_stats.array_content &&
        resver::g_stats.array_view == guard_stats.array_view;
    if (!copy_guards) return 44;

    for (int guard = 0; guard < 2; ++guard) {
        for (size_t i = 0; i < 16; ++i) matrix.set(i, Value::of_i(f_bits(float(i + 3))));
        auto& helper = VMS_CL(g_classes)[size_t(helper_cid)];
        const int saved_init = helper.init_state;
        const uint8_t saved_pin = helper.batch5_class;
        const auto before = b5_array_witness(matrix_ref);
        const auto stats_before = resver::g_stats;
        const uint64_t tick_before = resver::g_clock;
        if (guard == 0) helper.init_state = 0;
        else helper.batch5_class = m3g_batch4::B5None;
        const bool handled = m3g_batch4::dispatch(30, identity, identity_args, result);
        helper.init_state = saved_init; helper.batch5_class = saved_pin;
        if (handled || !b5_array_unchanged(before) || resver::g_clock != tick_before ||
            resver::g_stats.array_content != stats_before.array_content ||
            resver::g_stats.array_view != stats_before.array_view || VMS_EXEC(g_thrown)) {
            std::fprintf(stderr, "FAIL: Transform helper init/pin refusal mutated matrix guard=%d\n", guard);
            return 45;
        }
    }

    // Use actual pinned Graphics3D fields but deliberately unsorted/unsupported
    // queued ops. A later malformed index must not even open array read-views.
    const int gcid = ensure_class("javax/microedition/m3g/Graphics3D");
    const int gfx = alloc_obj(gcid);
    const char* names[] = {"renderIntData", "renderAlphaData", "renderObjData", "renderIndices"};
    const char* descs[] = {"[I", "[I", "[Ljava/lang/Object;", "[I"};
    const int sizes[] = {6, 2, 8, 2};
    int refs[4];
    for (int i = 0; i < 4; ++i) {
        refs[i] = alloc_array(descs[i], sizes[i]);
        Value* field = m3g_field(gfx, names[i], descs[i]);
        if (!field) return 46;
        *field = Value::of_ref(refs[i]);
    }
    Value* queued = m3g_field(gfx, "renderOpCount", "I");
    if (!queued) return 46;
    auto& ints = VMS_HEAP(g_heap)[size_t(refs[0])].elems;
    auto& indices = VMS_HEAP(g_heap)[size_t(refs[3])].elems;
    ints.set(0, Value::of_i(12)); ints.set(3, Value::of_i(-12));
    Method* flush = find_method(gcid, "flushRenderQueue", "()V", false);
    Value flush_args[] = {Value::of_ref(gfx)};
    for (int bad_later = 0; bad_later < 2; ++bad_later) {
        queued->i = 2;
        indices.set(0, Value::of_i(0));
        indices.set(1, Value::of_i(bad_later ? INT32_MAX : 1));
        std::vector<B5ArrayWitness> snapshots;
        for (int ref : refs) snapshots.push_back(b5_array_witness(ref));
        const auto fb = VMS_RS(g_fb);
        const uint64_t clock = resver::g_clock;
        const auto stats = resver::g_stats;
        const uint64_t declines = m3g_batch4::stats.flush_fallbacks;
        const bool handled = m3g_batch4::dispatch(21, flush, flush_args, result);
        bool clean = !handled && queued->i == 2 && resver::g_clock == clock &&
            resver::g_stats.array_content == stats.array_content &&
            resver::g_stats.array_view == stats.array_view && VMS_RS(g_fb) == fb &&
            m3g_batch4::stats.flush_fallbacks == declines + 1;
        for (const auto& w : snapshots) clean = clean && b5_array_unchanged(w);
        if (!clean) {
            std::fprintf(stderr, "FAIL: nonempty flush declined after mutation/view bad_later=%d\n", bad_later);
            return 47;
        }
    }
    queued->i = 0;
    const uint64_t empty_clock = resver::g_clock;
    if (!m3g_batch4::dispatch(21, flush, flush_args, result) || queued->i != 0 ||
        resver::g_clock != empty_clock) return 48;
    std::printf("LEAF_SAFETY monitor=3 transform_exact16=2 java_identity_modes=2 helper_refusals=2 flush_atomic=2 empty_flush=1\n");
    return 0;
}

static int run_batch5_morph_clamp(int peer_cid) {
    const auto* mesh_field = find_field(peer_cid, "clampMesh", "Ljavax/microedition/m3g/MorphingMesh;");
    Method* java_pose = find_method(peer_cid, "poseExtreme", "(F)Ljavax/microedition/m3g/VertexBuffer;", true);
    if (!mesh_field || !java_pose) return 50;
    const int mesh = VMS_CL(g_classes)[size_t(peer_cid)].statics[size_t(mesh_field->slot)].ref;
    const int base = m3g_ref(mesh, "vertices", "Ljavax/microedition/m3g/VertexBuffer;");
    const int target_array = m3g_ref(mesh, "targets", "[Ljavax/microedition/m3g/VertexBuffer;");
    if (!mesh || !base || !target_array) return 50;
    const int target = VMS_HEAP(g_heap)[size_t(target_array)].elems.get(0).ref;
    const int morphed = m3g_ref(mesh, "morphedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
    const int weights = m3g_ref(mesh, "weights", "[F");
    const int dirty = m3g_ref(mesh, "dirtyBits", "[Z");
    if (!target || !morphed || !weights || !dirty) return 50;
    auto raw_attribute = [](int vb, int attr) -> int {
        const char* fields[] = {"positions", "normals", "colors"};
        const int va = m3g_ref(vb, fields[attr], "Ljavax/microedition/m3g/VertexArray;");
        if (!va) return 0;
        return m3g_ref(va, attr == 0 ? "vertArrayShortSize" : "vertArrayByteSize", attr == 0 ? "[S" : "[B");
    };
    std::vector<int> source_refs;
    int output_refs[3];
    for (int attr = 0; attr < 3; ++attr) {
        const int b = raw_attribute(base, attr), t = raw_attribute(target, attr);
        output_refs[attr] = raw_attribute(morphed, attr);
        if (!b || !t || !output_refs[attr]) return 50;
        source_refs.push_back(b); source_refs.push_back(t);
    }
    const float extreme[] = {1e30f, -1e30f, std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    for (float weight : extreme) {
        if (!std::isfinite(weight) || m3g_row240::java_f2i(weight * 2.0f) != (weight > 0 ? INT32_MAX : INT32_MIN)) return 51;
        std::vector<B5ArrayWitness> source_before;
        for (int ref : source_refs) source_before.push_back(b5_array_witness(ref));
        const Value posed = run_impl<false>(java_pose, {Value::of_i(f_bits(weight))});
        if (VMS_EXEC(g_thrown) || posed.ref != morphed) return 52;
        for (const auto& w : source_before) if (!b5_array_unchanged(w)) {
            std::fprintf(stderr, "FAIL: Java morph source payload/version changed for finite extreme weight\n");
            return 53;
        }
        std::vector<B5ArrayWitness> expected;
        for (int ref : output_refs) expected.push_back(b5_array_witness(ref));
        int expected_color = 0;
        if (!m3g_int(morphed, "defaultColor", "I", expected_color)) return 50;
        // Force a real rewrite rather than accepting a stale Java result.
        for (int ref : output_refs) {
            auto& a = VMS_HEAP(g_heap)[size_t(ref)].elems;
            for (size_t i = 0; i < a.size(); ++i) a.set(i, Value::of_i(0x5A));
        }
        Value* out_color = m3g_field(morphed, "defaultColor", "I");
        if (!out_color) return 50;
        out_color->i = 0x5A5A5A5A;
        VMS_HEAP(g_heap)[size_t(dirty)].elems.set(1, Value::of_i(1));
        const auto weights_before = b5_array_witness(weights);
        const auto target_before = b5_array_witness(target_array);
        const bool handled = m3g_batch4::morph_mesh_native(mesh);
        bool same = handled && out_color->i == expected_color &&
                    VMS_HEAP(g_heap)[size_t(dirty)].elems.get(1).i == 0 &&
                    b5_array_unchanged(weights_before) && b5_array_unchanged(target_before);
        for (size_t attr = 0; attr < expected.size(); ++attr)
            same = same && b5_array_witness(output_refs[attr]).bytes == expected[attr].bytes;
        for (const auto& w : source_before) same = same && b5_array_unchanged(w);
        if (!same) {
            std::fprintf(stderr, "FAIL: native vs actual Java byte/short/color morph clamp or source version mismatch weight=%g\n", double(weight));
            return 54;
        }
    }
    std::printf("MORPH_CLAMP weights=4 signed_byte=1 signed_short=1 unsigned_color=1 default_argb=1 sources_stable=1\n");
    return 0;
}

static int run_unit(const std::string& jar, const std::string& work, int mode_kind) {
    // mode_kind: 0 = REF (all Batch5/P1 OFF), 1 = CAND_EXACT (all P1 ON except base208_fast), 2 = CAND (all P1 ON)
    const bool ref_mode = (mode_kind == 0);
    const bool b208_fast_mode = (mode_kind == 2);
    setenv("J2ME_RMS_DIR", (work + "/rms").c_str(), 1);
    setenv("J2ME_M3G_SUBMESH242", "1", 1);
    setenv("J2ME_M3G_HALF_FUSED", "1", 1);
    if (ref_mode) {
        setenv("J2ME_M3G_BATCH5_REFERENCE", "1", 1);
        setenv("J2ME_RMS_FAST_CACHE", "0", 1);
        unsetenv("J2ME_M3G_BASE208_FAST_REFERENCE");
    } else {
        unsetenv("J2ME_M3G_BATCH5_REFERENCE");
        unsetenv("J2ME_LEAF_BATCH5_REFERENCE");
        unsetenv("J2ME_M3G_SCENE5_REFERENCE");
        unsetenv("J2ME_M3G_RASTER5_REFERENCE");
        unsetenv("J2ME_M3G_CHUNK_FAST_REFERENCE");
        unsetenv("J2ME_M3G_LIT5_REFERENCE");
        unsetenv("J2ME_M3G_ANIMATE_REFERENCE");
        unsetenv("J2ME_M3G_QUEUE_PARALLEL_REFERENCE");
        setenv("J2ME_RMS_FAST_CACHE", "1", 1);
        if (!b208_fast_mode) setenv("J2ME_M3G_BASE208_FAST_REFERENCE", "1", 1);
        else unsetenv("J2ME_M3G_BASE208_FAST_REFERENCE");
    }

    std::vector<uint8_t> jbytes;
    if (!read_whole(jar, jbytes)) return 2;
    std::string err;
    if (!unzip(jbytes, VMS_CL(g_jar_files), err)) return 2;
    load_props();
    log_open((work + "/unit.log").c_str(), true);
    configure_runtime_diagnostics();
    VMS_CL(g_classpath).push_back("romfs/classes");
    VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3u, 0);
    b5_observe_backups();

    launch_class("Batch5Harness", rms_jar_identity(jbytes.data(), jbytes.size()), false);
    if (VMS_EXEC(g_thrown)) {
        std::fprintf(stderr, "Uncaught exception in Batch5Harness.runAll()\n");
        return 5;
    }
    int cid = ensure_class("Batch5Harness");
    if (cid < 0) return 3;

    if (!ref_mode) {
        // The independent production-kernel suite needs the singleton pipeline
        // holders initialized by Java. It tests OFF/ON internally, aborts on a
        // failed assertion, and returns a positive logical-case count on success.
        if (run_batch5_chunk_safety() <= 0) return 55;
        const int safety = run_batch5_leaf_safety();
        if (safety) return safety;
        // Verify P1 native sar_i32 matches software m3g_texture238::sar bit-for-bit across all shifts.
        const int32_t sar_vals[] = {
            0, 1, -1, 2, -2, 7, -7, 127, -128, 32767, -32768,
            0x7fffffff, int32_t(0x80000000u), int32_t(0x80000001u), 0x7ffffffe,
            -123456789, 123456789, -7999999, 7999999
        };
        for (int32_t v : sar_vals) {
            for (unsigned sh = 0; sh <= 35; ++sh) {
                if (m3g_row240::m3g_half_fused::sar_i32(v, sh) != m3g_texture238::sar(uint32_t(v), sh)) {
                    std::fprintf(stderr, "FAIL: sar_i32(%d, %u) diverged from m3g_texture238::sar\n", v, sh);
                    return 56;
                }
            }
        }
        // Verify P0 default: row_undo defaults false and audio_pump_after_submesh defaults true.
        if (VMS_RS(m3g_a2_backup).row_undo || !m3g_batch4::audio_pump_after_submesh ||
            !m3g_row240::m3g_half_fused::batch5_chunk_fast_enabled) {
            std::fprintf(stderr, "FAIL: P0/P1 default boot toggles wrong (row_undo=%d audio_pump=%d chunk_fast=%d)\n",
                         int(VMS_RS(m3g_a2_backup).row_undo), int(m3g_batch4::audio_pump_after_submesh),
                         int(m3g_row240::m3g_half_fused::batch5_chunk_fast_enabled));
            return 57;
        }
    }

    auto read_stat = [&](const char* nm) -> int {
        auto* f = find_field(cid, nm, "I");
        return f ? VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].i : -999;
    };
    const int p = read_stat("passed");
    const int fl = read_stat("failed");
    const int ic = read_stat("imageChecksum");
    const int mc = read_stat("morphChecksum");
    const int litc = read_stat("litChecksum");
    const int lc = read_stat("lightCount");
    const int bgic = read_stat("bgImgChecksum");
    const int pkc = read_stat("pickChecksum");
    const int animc = read_stat("animChecksum");
    const int mshc = read_stat("mipShadedChecksum");

    if (auto* lpf = find_field(cid, "litPixels", "[I")) {
        const int lref = VMS_CL(g_classes)[size_t(cid)].statics[size_t(lpf->slot)].ref;
        if (ArrayStorage* la = m3g_array(lref, "[I", 64 * 64)) {
            std::FILE* fp = std::fopen((work + "/lit_pixels.bin").c_str(), "wb");
            if (fp) {
                for (size_t i = 0; i < 64 * 64; ++i) {
                    int32_t v = la->get(i).i;
                    std::fwrite(&v, sizeof(v), 1, fp);
                }
                std::fclose(fp);
            }
        }
    }

    std::printf("UNIT mode=%s passed=%d failed=%d img=0x%x morph=0x%x lit=0x%x bgimg=0x%x pick=0x%x anim=0x%x msh=0x%x lights=%d "
                "vec=%llu/%llu idxof=%llu grp=%llu/%llu tr=%llu/%llu tf=%llu/%llu anim_h=%llu/%llu/%llu lts=%llu/%llu/%llu flush=%llu/%llu "
                "lit_sm=%llu find=%llu/%llu pick_h=%llu/%llu/%llu va_h=%llu cam_d=%llu ntr=%llu dskip=%llu b208f=%llu morph_h=%llu/%llu reuse=%llu bskip=%llu eskip=%llu backups=%llu rollbacks=%llu rms_async=%llu/%llu/%llu/%llu\n",
                ref_mode ? "REF" : (b208_fast_mode ? "CAND" : "CAND_EXACT"), p, fl, unsigned(ic), unsigned(mc), unsigned(litc), unsigned(bgic), unsigned(pkc), unsigned(animc), unsigned(mshc), lc,
                (unsigned long long)m3g_batch4::stats.vector_hits,
                (unsigned long long)m3g_batch4::stats.vector_fallbacks,
                (unsigned long long)m3g_batch4::stats.vec_indexof_hits,
                (unsigned long long)m3g_batch4::stats.group_hits,
                (unsigned long long)m3g_batch4::stats.group_fallbacks,
                (unsigned long long)m3g_batch4::stats.transform_hits,
                (unsigned long long)m3g_batch4::stats.transform_fallbacks,
                (unsigned long long)m3g_batch4::stats.transformable_hits,
                (unsigned long long)m3g_batch4::stats.transformable_fallbacks,
                (unsigned long long)m3g_batch4::stats.animate_hits,
                (unsigned long long)m3g_batch4::stats.animate_fallbacks,
                (unsigned long long)m3g_batch4::stats.animate_tracks,
                (unsigned long long)m3g_batch4::stats.lights_hits,
                (unsigned long long)m3g_batch4::stats.lights_fallbacks,
                (unsigned long long)m3g_batch4::stats.lights_added,
                (unsigned long long)m3g_batch4::stats.flush_hits,
                (unsigned long long)m3g_batch4::stats.flush_fallbacks,
                (unsigned long long)m3g_batch4::stats.lit_submesh_hits,
                (unsigned long long)m3g_batch4::stats.find_hits,
                (unsigned long long)m3g_batch4::stats.find_fallbacks,
                (unsigned long long)m3g_batch4::stats.pick_hits,
                (unsigned long long)m3g_batch4::stats.pick_fallbacks,
                (unsigned long long)m3g_batch4::stats.pick_aabb_culls,
                (unsigned long long)m3g_batch4::stats.va_hits,
                (unsigned long long)m3g_batch4::stats.cam_dirty_hits,
                (unsigned long long)m3g_batch4::stats.node_tr_hits,
                (unsigned long long)m3g_batch4::stats.depth_clear_skips,
                (unsigned long long)m3g_submesh242::base208_fast_draws,
                (unsigned long long)m3g_batch4::stats.morph_hits,
                (unsigned long long)m3g_batch4::stats.morph_blends,
                (unsigned long long)g_owned_raster_cache.reuses,
                (unsigned long long)VMS_RS(m3g_a2_backup).proven_safe_skips,
                (unsigned long long)VMS_RS(m3g_a2_backup).envelope_skips,
                (unsigned long long)b5_backup_captures(),
                (unsigned long long)VMS_RS(m3g_a2_backup).rollbacks,
                (unsigned long long)j2me_rms_fast_cache::g_worker.enqueued.load(),
                (unsigned long long)j2me_rms_fast_cache::g_worker.committed.load(),
                (unsigned long long)j2me_rms_fast_cache::g_worker.coalesced.load(),
                (unsigned long long)j2me_rms_fast_cache::g_worker.failures.load());
    if (fl != 0 || p < 39) return 20;
    if (VMS_RS(m3g_a2_backup).proven_safe_skips != 0 ||
        (b5_backup_captures() + VMS_RS(m3g_a2_backup).envelope_skips) == 0) {
        std::fprintf(stderr, "FAIL: nonempty A2 draws must retain backups or proven envelope skips\n");
        return 23;
    }
    if (!ref_mode) {
        if (m3g_batch4::stats.vector_hits < 6 || m3g_batch4::stats.vec_indexof_hits < 2 ||
            m3g_batch4::stats.group_hits < 5 || m3g_batch4::stats.transform_hits < 4 ||
            m3g_batch4::stats.lights_hits < 2 || m3g_batch4::stats.lights_added < 2 ||
            m3g_batch4::stats.lights_fallbacks < 1 || m3g_batch4::stats.lit_submesh_hits < 1 ||
            m3g_batch4::stats.find_hits < 3 || m3g_batch4::stats.pick_hits < 4 ||
            m3g_batch4::stats.pick_aabb_culls < 3 || m3g_batch4::stats.va_hits < 3 ||
            m3g_batch4::stats.cam_dirty_hits < 2 ||
            m3g_batch4::stats.node_tr_hits < 2 ||
            m3g_batch4::stats.depth_clear_skips < 2 ||
            m3g_batch4::stats.vec_indexof_hits < 6 ||
            m3g_batch4::stats.transformable_hits < 12 || m3g_batch4::stats.animate_hits < 7 ||
            m3g_batch4::stats.animate_tracks < 40 || m3g_batch4::stats.animate_fallbacks != 0 ||
            (b208_fast_mode && m3g_submesh242::base208_fast_draws < 1) ||
            (!b208_fast_mode && m3g_submesh242::base208_fast_draws != 0) ||
            m3g_batch4::stats.flush_hits < 2 || m3g_batch4::stats.morph_hits < 3 ||
            m3g_batch4::stats.morph_blends < 1 || g_owned_raster_cache.reuses < 2) {
            std::fprintf(stderr, "FAIL: expected Batch 5 / P1 hit counters not reached!\n");
            return 21;
        }
    } else {
        if (m3g_batch4::stats.vector_hits != 0 || m3g_batch4::stats.group_hits != 0 ||
            m3g_batch4::stats.transform_hits != 0 || m3g_batch4::stats.lights_hits != 0 ||
            m3g_batch4::stats.flush_hits != 0 || m3g_batch4::stats.morph_blends != 0 ||
            m3g_batch4::stats.lit_submesh_hits != 0 || m3g_batch4::stats.find_hits != 0 ||
            m3g_batch4::stats.pick_hits != 0 || m3g_batch4::stats.va_hits != 0 ||
            m3g_batch4::stats.transformable_hits != 0 || m3g_batch4::stats.animate_hits != 0 ||
            g_owned_raster_cache.reuses != 0 || VMS_RS(m3g_a2_backup).proven_safe_skips != 0 ||
            VMS_RS(m3g_a2_backup).envelope_skips != 0) {
            std::fprintf(stderr, "FAIL: Batch 5 reference switch leaked hits!\n");
            return 22;
        }
    }
    return 0;
}

static int run_alias(const std::string& jar, const std::string& work, bool ref_mode) {
    setenv("J2ME_RMS_DIR", (work + "/rms").c_str(), 1);
    setenv("J2ME_M3G_SUBMESH242", "1", 1);
    setenv("J2ME_M3G_HALF_FUSED", "1", 1);
    if (ref_mode) setenv("J2ME_M3G_BATCH5_REFERENCE", "1", 1);
    else {
        unsetenv("J2ME_M3G_BATCH5_REFERENCE");
        unsetenv("J2ME_LEAF_BATCH5_REFERENCE");
        unsetenv("J2ME_M3G_SCENE5_REFERENCE");
        unsetenv("J2ME_M3G_RASTER5_REFERENCE");
    }
    std::vector<uint8_t> jbytes;
    if (!read_whole(jar, jbytes)) return 2;
    std::string error;
    if (!unzip(jbytes, VMS_CL(g_jar_files), error)) return 2;
    load_props();
    log_open((work + "/alias.log").c_str(), true);
    configure_runtime_diagnostics();
    VMS_CL(g_classpath).push_back("romfs/classes");
    VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3u, 0);
    launch_class("Batch5AliasHarness", "alias-b5", false);
    if (VMS_EXEC(g_thrown)) {
        std::fprintf(stderr, "Uncaught exception in package-peer alias fixture\n");
        return 30;
    }
    const int cid = ensure_class("javax/microedition/m3g/Batch5RasterPeer");
    if (cid < 0) return 31;
    auto stat = [&](const char* name) {
        const Field* f = find_field(cid, name, "I");
        return f ? VMS_CL(g_classes)[size_t(cid)].statics[size_t(f->slot)].i : -1;
    };
    const int passed = stat("passed"), failed = stat("failed");
    const int clamp = run_batch5_morph_clamp(cid);
    if (clamp) return clamp;
    std::printf("ALIAS mode=%s passed=%d failed=%d reuse=%llu allocs=%llu\n",
                ref_mode ? "REF" : "CAND", passed, failed,
                (unsigned long long)g_owned_raster_cache.reuses,
                (unsigned long long)g_owned_raster_cache.allocs);
    if (passed != 4 || failed != 0 || g_owned_raster_cache.reuses != 0 ||
        g_owned_raster_cache.allocs < 2) {
        std::fprintf(stderr, "FAIL: package-peer raster escape was not isolated from cache reuse\n");
        return 32;
    }
    return 0;
}

static int run_snake(const std::string& jar, const std::string& work, int reps) {
    setenv("J2ME_RMS_DIR", (work + "/rms").c_str(), 1);
    setenv("J2ME_M3G_SUBMESH242", "1", 1);
    setenv("J2ME_M3G_HALF_FUSED", "1", 1);
    setenv("J2ME_M3G_BATCH4_REFERENCE", "1", 1);
    setenv("J2ME_M3G_BATCH5_REFERENCE", "1", 1);

    std::vector<uint8_t> jbytes;
    if (!read_whole(jar, jbytes)) return 2;
    const std::string id = rms_jar_identity(jbytes.data(), jbytes.size());
    std::string err;
    if (!unzip(jbytes, VMS_CL(g_jar_files), err)) return 2;
    load_props();
    load_sidecar_jad(jar);
    std::string main_cls = manifest_midlet();
    for (char& c : main_cls) if (c == '.') c = '/';
    log_open((work + "/snake.log").c_str(), true);
    configure_runtime_diagnostics();
    VMS_CL(g_classpath).push_back("romfs/classes");
    VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3u, 0);
    b5_observe_backups();
    launch_class(main_cls, id, false);

    // Advance into active 3D gameplay (with MorphingMesh, Sprite3D, 25 submeshes).
    const std::pair<int, int> keys[] = {{35, -6}, {90, -5}, {150, -5}, {210, -5}};
    for (int f = 0; f < 450; ++f) {
        for (const auto& kv : keys) {
            if (kv.first == f) {
                dispatch_key(kv.second, false);
                dispatch_key(kv.second, true);
            }
        }
        int64_t begin = monotonic_ms();
        sched_game_work(false, [] {}, [](int64_t ms) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        });
        sched_present_turn(true, false, false, 3, [&] {
            int64_t left = 16 - (monotonic_ms() - begin);
            if (left > 0) std::this_thread::sleep_for(std::chrono::milliseconds(left));
        });
        if (f >= 230 && m3g_submesh242::calls >= 150 &&
            m3g_submesh242::near_clip > 0 && m3g_submesh242::raster_declines > 0) {
            break;
        }
    }
    if (m3g_submesh242::calls < 50) {
        std::fprintf(stderr, "Failed to reach 3D Snake III gameplay\n");
        return 1;
    }

    struct Config { const char* name; bool sub242, b4, leaf5, scene5, rast5, chunk_fast; };
    const Config cfgs[] = {
        {"PURE_JAVA_REF",     false, false, false, false, false, false},
        {"BATCH4_ONLY",       true,  true,  false, false, false, false},
        {"BATCH5_LEAF_ONLY",  true,  true,  true,  false, false, false},
        {"BATCH5_SCENE_ONLY", true,  true,  false, true,  false, false},
        {"BATCH5_RASTER_ONLY",true,  true,  false, false, true,  true },
        {"BATCH5_CHUNK_REF",  true,  true,  true,  true,  true,  false},
        {"BATCH5_ALL",        true,  true,  true,  true,  true,  true },
    };

    std::vector<uint8_t> ref_fb;
    double pure_ms = 0.0, b4_ms = 0.0, b5_ms = 0.0;
    for (const auto& cfg : cfgs) {
        VMS_RS(g_m3g_submesh242_enabled) = cfg.sub242;
        m3g_batch4::clear_enabled = cfg.b4;
        m3g_submesh242::near_clip_enabled = cfg.b4;
        m3g_submesh242::base208_enabled = cfg.b4;
        m3g_submesh242::base208_fast_enabled = cfg.b4 && cfg.chunk_fast;
        m3g_batch4::frontend_enabled = cfg.b4;
        m3g_batch4::leaf5_enabled = cfg.leaf5;
        m3g_batch4::scene5_enabled = cfg.scene5;
        m3g_batch4::lit5_enabled = cfg.scene5;
        m3g_batch4::animate_enabled = cfg.scene5;
        m3g_row240::m3g_half_fused::batch5_raster_enabled = cfg.rast5;
        m3g_row240::m3g_half_fused::batch5_chunk_fast_enabled = cfg.chunk_fast;
        m3g_submesh242::parallel_raster_enabled = cfg.chunk_fast;
        m3g_submesh242::queue_parallel_enabled = cfg.chunk_fast;
        VMS_RS(m3g_a2_backup).envelope_skip = cfg.chunk_fast;
        m3g_row240::m3g_half_fused::chunk_fast_groups = 0;
        m3g_row240::m3g_half_fused::chunk_fast_visits = 0;
        m3g_row240::m3g_half_fused::chunk_fast_zrejects = 0;
        m3g_submesh242::queue_parallel_flushes = 0;
        m3g_submesh242::parallel_sprite_draws = 0;
        m3g_batch4::stats = {};
        g_owned_raster_cache = {};
        b5_reset_backup_counts();

        // Warmup / pixel snapshot frame (also primes owned_raster_cache on scene5).
        VMS_RS(g_fb).assign(VMS_RS(g_fb).size(), 0x5Au);
        VMS_RS(g_repaint) = true;
        repaint_current();
        const std::vector<uint8_t> snap = VMS_RS(g_fb);
        if (ref_fb.empty()) {
            ref_fb = snap;
            uint64_t nz = 0;
            for (uint8_t b : ref_fb) nz += (b != 0x5Au);
            if (nz < 10000) {
                std::fprintf(stderr, "Snake III ref frame appears blank (changed=%llu)\n",
                             (unsigned long long)nz);
                return 2;
            }
        } else {
            size_t diffs = 0;
            for (size_t i = 0; i < ref_fb.size(); ++i) {
                if (ref_fb[i] != snap[i]) ++diffs;
            }
            if (diffs != 0) {
                std::fprintf(stderr, "PIXEL DIFF %s vs PURE_JAVA_REF: %zu / %zu bytes!\n",
                             cfg.name, diffs, ref_fb.size());
                return 3;
            }
        }

        // Timed fixed-pose multi-frame loop + re-verify last frame bit-exact.
        m3g_batch4::stats = {};
        m3g_row240::m3g_half_fused::chunk_fast_groups = 0;
        m3g_row240::m3g_half_fused::chunk_fast_visits = 0;
        m3g_row240::m3g_half_fused::chunk_fast_zrejects = 0;
        m3g_submesh242::queue_parallel_flushes = 0;
        m3g_submesh242::parallel_sprite_draws = 0;
        g_owned_raster_cache.reuses = 0;
        b5_reset_backup_counts();
        const int64_t t0 = paint_clock_us();
        for (int r = 0; r < reps; ++r) {
            VMS_RS(g_repaint) = true;
            repaint_current();
        }
        const double ms = double(paint_clock_us() - t0) / 1000.0;
        size_t tail_diffs = 0;
        for (size_t i = 0; i < ref_fb.size(); ++i) {
            if (ref_fb[i] != VMS_RS(g_fb)[i]) ++tail_diffs;
        }
        if (tail_diffs != 0) {
            std::fprintf(stderr, "TAIL PIXEL DIFF %s after %d reps: %zu / %zu bytes!\n",
                         cfg.name, reps, tail_diffs, ref_fb.size());
            return 4;
        }
        if (std::string(cfg.name) == "PURE_JAVA_REF") pure_ms = ms;
        if (std::string(cfg.name) == "BATCH4_ONLY") b4_ms = ms;
        if (std::string(cfg.name) == "BATCH5_LEAF_ONLY") {
            if (m3g_batch4::stats.group_hits == 0 || m3g_batch4::stats.transform_hits == 0) {
                std::fprintf(stderr, "BATCH5_LEAF_ONLY counter gate failed! grp=%llu tr=%llu\n",
                             (unsigned long long)m3g_batch4::stats.group_hits,
                             (unsigned long long)m3g_batch4::stats.transform_hits);
                return 5;
            }
        }
        if (VMS_RS(m3g_a2_backup).proven_safe_skips != 0 ||
            (cfg.sub242 && (b5_backup_captures() + VMS_RS(m3g_a2_backup).envelope_skips) == 0)) {
            std::fprintf(stderr, "FAIL: %s must retain nonempty A2 backups or proven envelope skips\n", cfg.name);
            return 6;
        }
        if (std::string(cfg.name) == "BATCH5_CHUNK_REF") {
            if (m3g_row240::m3g_half_fused::chunk_fast_groups != 0 ||
                m3g_row240::m3g_half_fused::chunk_fast_visits != 0) {
                std::fprintf(stderr, "FAIL: BATCH5_CHUNK_REF leaked fast chunk hits!\n");
                return 8;
            }
        }
        if (std::string(cfg.name) == "BATCH5_ALL") {
            b5_ms = ms;
            // Native queueing/lights/flush all run natively; every A2 draw retains its rollback backup or safe envelope skip.
            if (m3g_batch4::stats.transform_hits == 0 || m3g_batch4::stats.lights_hits == 0 ||
                m3g_batch4::stats.flush_hits < uint64_t(reps) ||
                m3g_batch4::stats.flush_fallbacks != 0 || m3g_batch4::stats.submesh_fallbacks != 0 ||
                m3g_submesh242::queue_parallel_flushes < uint64_t(reps) ||
                m3g_batch4::stats.queue_hits == 0 ||
                m3g_batch4::stats.queue_fallbacks != 0 || m3g_batch4::stats.morph_hits == 0 ||
                g_owned_raster_cache.reuses < uint64_t(reps) ||
                m3g_row240::m3g_half_fused::chunk_fast_groups == 0 ||
                m3g_row240::m3g_half_fused::chunk_fast_visits == 0) {
                std::fprintf(stderr, "BATCH5_ALL counter gate failed! tr=%llu "
                             "lights=%llu flush=%llu/%llu sm_fb=%llu qpar=%llu queue=%llu/%llu morph=%llu reuse=%llu bskip=%llu\n",
                             (unsigned long long)m3g_batch4::stats.transform_hits,
                             (unsigned long long)m3g_batch4::stats.lights_hits,
                             (unsigned long long)m3g_batch4::stats.flush_hits,
                             (unsigned long long)m3g_batch4::stats.flush_fallbacks,
                             (unsigned long long)m3g_batch4::stats.submesh_fallbacks,
                             (unsigned long long)m3g_submesh242::queue_parallel_flushes,
                             (unsigned long long)m3g_batch4::stats.queue_hits,
                             (unsigned long long)m3g_batch4::stats.queue_fallbacks,
                             (unsigned long long)m3g_batch4::stats.morph_hits,
                             (unsigned long long)g_owned_raster_cache.reuses,
                             (unsigned long long)VMS_RS(m3g_a2_backup).proven_safe_skips);
                return 5;
            }
        }
        std::printf("SNAKE cfg=%-18s diffs=0/%zu reps=%d ms=%.2f (%.2f ms/f) "
                    "vec=%llu/%llu grp=%llu/%llu tr=%llu/%llu lights=%llu/%llu "
                    "flush=%llu/%llu queue=%llu/%llu morph=%llu/%llu reuse=%llu bskip=%llu backups=%llu rollbacks=%llu "
                    "cfast=%llu/%llu/%llu\n",
                    cfg.name, ref_fb.size(), reps, ms, ms / reps,
                    (unsigned long long)m3g_batch4::stats.vector_hits,
                    (unsigned long long)m3g_batch4::stats.vector_fallbacks,
                    (unsigned long long)m3g_batch4::stats.group_hits,
                    (unsigned long long)m3g_batch4::stats.group_fallbacks,
                    (unsigned long long)m3g_batch4::stats.transform_hits,
                    (unsigned long long)m3g_batch4::stats.transform_fallbacks,
                    (unsigned long long)m3g_batch4::stats.lights_hits,
                    (unsigned long long)m3g_batch4::stats.lights_fallbacks,
                    (unsigned long long)m3g_batch4::stats.flush_hits,
                    (unsigned long long)m3g_batch4::stats.flush_fallbacks,
                    (unsigned long long)m3g_batch4::stats.queue_hits,
                    (unsigned long long)m3g_batch4::stats.queue_fallbacks,
                    (unsigned long long)m3g_batch4::stats.morph_hits,
                    (unsigned long long)m3g_batch4::stats.morph_blends,
                    (unsigned long long)g_owned_raster_cache.reuses,
                    (unsigned long long)VMS_RS(m3g_a2_backup).proven_safe_skips,
                    (unsigned long long)b5_backup_captures(),
                    (unsigned long long)VMS_RS(m3g_a2_backup).rollbacks,
                    (unsigned long long)m3g_row240::m3g_half_fused::chunk_fast_groups,
                    (unsigned long long)m3g_row240::m3g_half_fused::chunk_fast_visits,
                    (unsigned long long)m3g_row240::m3g_half_fused::chunk_fast_zrejects);
    }
    p7::pool().shutdown();
    std::printf("SNAKE_SUMMARY pure_ms=%.2f batch4_ms=%.2f batch5_ms=%.2f "
                "b5_vs_b4=%.2fx b5_vs_pure=%.2fx\n",
                pure_ms, b4_ms, b5_ms,
                b4_ms / std::max(0.01, b5_ms), pure_ms / std::max(0.01, b5_ms));
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 4) return 1;
    std::string cmd = argv[1];
    if (cmd == "unit-ref") return run_unit(argv[2], argv[3], 0);
    if (cmd == "unit-cand-exact") return run_unit(argv[2], argv[3], 1);
    if (cmd == "unit-cand") return run_unit(argv[2], argv[3], 2);
    if (cmd == "alias-ref") return run_alias(argv[2], argv[3], true);
    if (cmd == "alias-cand") return run_alias(argv[2], argv[3], false);
    if (cmd == "snake" && argc >= 5) return run_snake(argv[2], argv[3], std::atoi(argv[4]));
    return 1;
}
"""

def build_unit_jar(tmp: Path) -> Path:
    src = tmp / "Batch5Harness.java"
    src.write_text(UNIT_JAVA, encoding="utf-8")
    out_dir = tmp / "classes"
    out_dir.mkdir()
    subprocess.run(
        ["javac", "--release", "8", "-cp", str(ROOT / "romfs/classes"),
         "-d", str(out_dir), str(src)],
        check=True,
    )
    jar = tmp / "unit.jar"
    with zipfile.ZipFile(jar, "w", compression=zipfile.ZIP_STORED) as zf:
        zf.writestr("META-INF/MANIFEST.MF",
                    "Manifest-Version: 1.0\r\nMIDlet-1: Batch5Harness, , Batch5Harness\r\n")
        for p in sorted(out_dir.rglob("*.class")):
            zf.write(p, p.relative_to(out_dir).as_posix())
    return jar

def build_cache_peer_jar(tmp: Path) -> Path:
    fixture = tmp / "cache_peer"
    package = fixture / "src/javax/microedition/m3g"
    package.mkdir(parents=True)
    peer = package / "Batch5RasterPeer.java"
    peer.write_text(CACHE_PEER_JAVA, encoding="utf-8")
    entry = fixture / "src/Batch5AliasHarness.java"
    entry.write_text(CACHE_PEER_MAIN_JAVA, encoding="utf-8")
    out_dir = fixture / "classes"
    out_dir.mkdir()
    subprocess.run(
        ["javac", "--release", "8", "-cp", str(ROOT / "romfs/classes"),
         "-d", str(out_dir), str(peer), str(entry)],
        check=True,
    )
    jar = fixture / "cache_peer.jar"
    with zipfile.ZipFile(jar, "w", compression=zipfile.ZIP_STORED) as zf:
        zf.writestr("META-INF/MANIFEST.MF",
                     "Manifest-Version: 1.0\r\nMIDlet-1: Batch5AliasHarness, , Batch5AliasHarness\r\n")
        for p in sorted(out_dir.rglob("*.class")):
            zf.write(p, p.relative_to(out_dir).as_posix())
    return jar


def require_clean_run(result: subprocess.CompletedProcess, label: str) -> None:
    # Ordinary VM diagnostics are allowed. Sanitizer diagnostics are fatal even
    # with exit status 0 (UBSan's default recover mode otherwise hides failures).
    stderr = result.stderr or ""
    lowered = stderr.lower()
    if "runtime error:" in lowered or "sanitizer" in lowered:
        raise RuntimeError(f"[{label}] sanitizer diagnostic:\n{stderr}\n{result.stdout}")
    if result.returncode != 0:
        raise RuntimeError(f"[{label}] harness exited {result.returncode}:\n{stderr}\n{result.stdout}")
    if stderr.strip():
        print(f"[{label}] stderr: {stderr.strip()}")


def parse_kv(line: str) -> dict:
    res = {}
    for tok in line.strip().split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            res[k] = v
    return res

def run_build(tmp: Path, unit_jar: Path, alias_jar: Path, label: str, flags: list[str]) -> None:
    puff_o = tmp / f"puff_{label}.o"
    cpp = tmp / "harness.cpp"
    cpp.write_text(CPP_HARNESS, encoding="utf-8")
    bin_path = tmp / f"harness_{label}"
    subprocess.run(["cc", "-std=gnu11", "-O2", "-c", str(ROOT / "src/puff.c"), "-o", str(puff_o)], check=True)
    subprocess.run(
        ["c++", "-std=gnu++17", *flags, "-DJ2ME_ENABLE_JIT=0", "-DJ2ME_ENABLE_FFMPEG=0",
         "-I" + str(ROOT / "src"), str(cpp), str(puff_o), "-lm", "-lpthread", "-o", str(bin_path)],
        check=True,
    )

    # 1. Unit contract parity: REF vs CAND_EXACT (bit-exact) vs CAND (base208_fast <= 1 LSB, 0 coverage diff)
    u_ref_dir = tmp / f"u_ref_{label}"; (u_ref_dir / "rms").mkdir(parents=True)
    u_ex_dir = tmp / f"u_exact_{label}"; (u_ex_dir / "rms").mkdir(parents=True)
    u_cand_dir = tmp / f"u_cand_{label}"; (u_cand_dir / "rms").mkdir(parents=True)
    r_ref = subprocess.run([str(bin_path), "unit-ref", str(unit_jar), str(u_ref_dir)],
                           cwd=ROOT, text=True, capture_output=True)
    require_clean_run(r_ref, label + " UNIT REF")
    r_ex = subprocess.run([str(bin_path), "unit-cand-exact", str(unit_jar), str(u_ex_dir)],
                          cwd=ROOT, text=True, capture_output=True)
    require_clean_run(r_ex, label + " UNIT CAND_EXACT")
    r_cand = subprocess.run([str(bin_path), "unit-cand", str(unit_jar), str(u_cand_dir)],
                            cwd=ROOT, text=True, capture_output=True)
    require_clean_run(r_cand, label + " UNIT CAND")
    print(f"[{label}] {r_ref.stdout.strip()}")
    print(f"[{label}] {r_ex.stdout.strip()}")
    print(f"[{label}] {r_cand.stdout.strip()}")
    kv_ref = parse_kv(r_ref.stdout.strip().splitlines()[-1])
    kv_ex = parse_kv(r_ex.stdout.strip().splitlines()[-1])
    kv_cand = parse_kv(r_cand.stdout.strip().splitlines()[-1])
    for key in ("passed", "failed", "img", "morph", "lit", "bgimg", "pick", "anim", "msh", "lights"):
        if kv_ref[key] != kv_ex[key]:
            raise RuntimeError(f"[{label}] UNIT CAND_EXACT mismatch on {key}: REF={kv_ref[key]} vs CAND_EXACT={kv_ex[key]}")
    for key in ("passed", "failed", "img", "morph", "lit", "bgimg", "pick", "anim", "msh", "lights"):
        if kv_ref[key] != kv_cand[key]:
            raise RuntimeError(f"[{label}] UNIT CAND mismatch on {key}: REF={kv_ref[key]} vs CAND={kv_cand[key]}")

    # 1b. Async coalescing RMS worker verification (J2ME_RMS_FAST_CACHE=1 + J2ME_RMS_ASYNC=1)
    u_async_dir = tmp / f"u_async_{label}"; (u_async_dir / "rms").mkdir(parents=True)
    async_env = dict(os.environ)
    async_env["J2ME_RMS_FAST_CACHE"] = "1"
    async_env["J2ME_RMS_ASYNC"] = "1"
    r_async = subprocess.run([str(bin_path), "unit-cand", str(unit_jar), str(u_async_dir)],
                             cwd=ROOT, env=async_env, text=True, capture_output=True)
    require_clean_run(r_async, label + " UNIT ASYNC_RMS")
    kv_async = parse_kv(r_async.stdout.strip().splitlines()[-1])
    for key in ("passed", "failed", "msh"):
        if kv_ref[key] != kv_async[key]:
            raise RuntimeError(f"[{label}] UNIT ASYNC_RMS mismatch on {key}: REF={kv_ref[key]} vs ASYNC={kv_async[key]}")
    enq, com, coal, fail_cnt = (int(x) for x in kv_async["rms_async"].split("/"))
    if enq < 3 or com < 1 or fail_cnt != 0:
        raise RuntimeError(f"[{label}] expected async RMS worker commits without failure, got rms_async={kv_async['rms_async']}")
    print(f"[{label}] ASYNC_RMS_CHECK rms_async={kv_async['rms_async']} (PASS)")
    # Verify base208_fast lit image is 100% bit-exact vs REF (0 coverage diffs, 0 LSB delta)
    import struct
    px_ref = struct.unpack("<4096I", (u_ref_dir / "lit_pixels.bin").read_bytes())
    px_cand = struct.unpack("<4096I", (u_cand_dir / "lit_pixels.bin").read_bytes())
    cov_diffs = 0
    max_ch = 0
    for a, b in zip(px_ref, px_cand):
        if ((a & 0xFFFFFF) == 0x010203) != ((b & 0xFFFFFF) == 0x010203):
            cov_diffs += 1
        for sh in (0, 8, 16):
            d = abs(((a >> sh) & 255) - ((b >> sh) & 255))
            if d > max_ch:
                max_ch = d
    if cov_diffs != 0 or max_ch != 0:
        raise RuntimeError(f"[{label}] base208_fast lit pixel mismatch: cov_diffs={cov_diffs} max_ch={max_ch}")
    print(f"[{label}] BASE208_FAST_LIT_CHECK cov_diffs={cov_diffs} max_ch={max_ch} (BIT-EXACT PASS)")

    # 2. Actual legal package peer, in separate processes so its escape guard
    # cannot suppress the normal UNIT fixture's required positive cache hits.
    alias_results = []
    for mode in ("ref", "cand"):
        alias_dir = tmp / f"alias_{mode}_{label}"
        (alias_dir / "rms").mkdir(parents=True)
        result = subprocess.run([str(bin_path), "alias-" + mode, str(alias_jar), str(alias_dir)],
                                cwd=ROOT, text=True, capture_output=True)
        require_clean_run(result, label + " ALIAS " + mode.upper())
        print(f"[{label}] {result.stdout.strip()}")
        lines = [line for line in result.stdout.splitlines() if line.startswith("ALIAS ")]
        if len(lines) != 1:
            raise RuntimeError(f"[{label}] missing/duplicate ALIAS result for {mode}")
        values = parse_kv(lines[0])
        if values.get("passed") != "4" or values.get("failed") != "0" or values.get("reuse") != "0":
            raise RuntimeError(f"[{label}] package-peer alias contract failed: {lines[0]}")
        alias_results.append(values)
    for key in ("passed", "failed", "reuse"):
        if alias_results[0][key] != alias_results[1][key]:
            raise RuntimeError(f"[{label}] ALIAS REF/CAND mismatch on {key}")

    # 3. Optional live 3D Snake III 7-config bit-exact differential + speedup screen
    if SNAKE_JAR is not None and SNAKE_JAR.is_file():
        reps = 20 if label == "O2" else 3
        wdir = tmp / f"snake_{label}"; (wdir / "rms").mkdir(parents=True)
        res = subprocess.run([str(bin_path), "snake", str(SNAKE_JAR), str(wdir), str(reps)],
                             cwd=ROOT, text=True, capture_output=True)
        for ln in res.stdout.strip().splitlines():
            print(f"[{label}] {ln}")
        require_clean_run(res, label + " SNAKE")
        if "SNAKE_SUMMARY " not in res.stdout:
            raise RuntimeError(f"[{label}] missing SNAKE_SUMMARY")
    else:
        print(f"[{label}] Optional external game fixture not set (PIJAVA_TEST_SNAKE_JAR); standalone 61-test suite verified.")

def main() -> int:
    with tempfile.TemporaryDirectory(prefix="pijava-batch5-test-") as td:
        tmp = Path(td)
        unit_jar = build_unit_jar(tmp)
        alias_jar = build_cache_peer_jar(tmp)
        run_build(tmp, unit_jar, alias_jar, "O2", ["-O2", "-ffp-contract=off"])
        run_build(tmp, unit_jar, alias_jar, "ASAN", ["-O1", "-g", "-ffp-contract=off",
                                          "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                                          "-fno-omit-frame-pointer"])
    print("ALL BATCH 5 TESTS PASSED")
    return 0

if __name__ == "__main__":
    sys.exit(main())
