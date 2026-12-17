#!/usr/bin/env python3
"""Host regression tests for Upstream R53-fit12 Sync Batch 2:
1. 337 bundled classes inventory + Vita Canvas.hasPointerEvents native hooks preserved.
2. api_state_envelope J2S6 v2 LZ4 roundtrip, v1 fallback, tamper rejection, Vita 64 MiB limit, J2S5 legacy pass-through.
3. j2me_audio::Engine::restore() hardening (duplicate handle, INT_MAX, non-7bit MIDI, non-monotonic MIDI, >192kHz PCM).
4. Live VM test: MMAPI PlayerEvent FIFO delivery + new R53-fit12 JSR-75/82/120/256 classes + Micro3D clipped bind/readTarget.
"""
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

CPP_HARNESS = r"""
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "api_state_envelope.h"
#include "audio_engine.h"

static void test_envelope() {
    const std::string api(64, 'a');
    const std::string jar(64, 'b');
    const std::vector<std::string> known = {api};

    // Compressible J2S5 payload -> J2S6 v2 (LZ4)
    std::string raw = "J2S5";
    for (int i = 0; i < 4096; ++i) raw.append("PIXELDATA0123456");
    std::string encoded, err;
    assert(api_state_envelope::encode_v2(api, jar, raw.data(), raw.size(), encoded, err));
    assert(encoded.size() >= api_state_envelope::header_size);
    assert(std::memcmp(encoded.data(), "J2S6\2\0\0\0", 8) == 0);
    assert(encoded.size() < raw.size() / 4);

    api_state_envelope::RecordView view;
    std::unique_ptr<char[]> ws;
    assert(api_state_envelope::decode_view(encoded, known, view, err, &ws));
    assert(!view.legacy && view.version == 2);
    assert(view.api == api && view.jar == jar);
    assert(view.payload_size == raw.size());
    assert(std::memcmp(view.payload, raw.data(), raw.size()) == 0);

    // Tampered payload rejected by SHA-256 before decompression
    std::string bad = encoded;
    bad.back() ^= 0x55;
    assert(!api_state_envelope::decode_view(bad, known, view, err, &ws));
    assert(err == "payload_hash");

    // Unknown API rejected
    assert(!api_state_envelope::decode_view(encoded, {std::string(64, 'c')}, view, err, &ws));
    assert(err == "unknown_api");

    // Incompressible payload falls back to J2S6 v1 cleanly
    std::string tiny = "J2S5abcd";
    std::string v1;
    assert(api_state_envelope::encode_v2(api, jar, tiny.data(), tiny.size(), v1, err));
    assert(std::memcmp(v1.data(), "J2S6\1\0\0\0", 8) == 0);
    assert(api_state_envelope::decode_view(v1, known, view, err, &ws));
    assert(!view.legacy && view.version == 1);
    assert(view.payload_size == tiny.size());
    assert(std::memcmp(view.payload, tiny.data(), tiny.size()) == 0);

    // Legacy raw J2S5 passes through cleanly
    assert(api_state_envelope::decode_view(raw, known, view, err, &ws));
    assert(view.legacy && view.version == 0);
    assert(view.payload_size == raw.size());
    assert(std::memcmp(view.payload, raw.data(), raw.size()) == 0);

#if defined(J2ME_HOST_VITA)
    static_assert(api_state_envelope::limit == 64u * 1024u * 1024u, "Vita envelope cap must be 64 MiB");
#endif
}

static void test_audio_restore_hardening() {
    j2me_audio::Engine eng;
    std::vector<j2me_audio::Engine::SavedPlayer> saved;

    // 1. Valid PCM player
    {
        j2me_audio::Engine::SavedPlayer p;
        p.handle = 10;
        p.state = j2me_audio::Engine::Started;
        p.volume = 80;
        p.loops = 1;
        p.remaining = 1;
        p.midi = false;
        p.pcmRate = 22050;
        p.pcmChannels = 1;
        p.pcm.assign(2205, 1000);
        saved.push_back(p);
    }
    // 2. Duplicate handle 10 -> MUST be rejected
    saved.push_back(saved[0]);
    // 3. INT_MAX handle -> MUST be rejected
    {
        auto p = saved[0];
        p.handle = INT_MAX;
        saved.push_back(p);
    }
    // 4. Out-of-range PCM sample rate > 192000 -> MUST be rejected
    {
        auto p = saved[0];
        p.handle = 11;
        p.pcmRate = 384000;
        saved.push_back(p);
    }
    // 5. Invalid MIDI (7-bit overflow a=200) -> MUST be rejected
    {
        j2me_audio::Engine::SavedPlayer p;
        p.handle = 12;
        p.state = j2me_audio::Engine::Prefetched;
        p.midi = true;
        p.events.push_back({100, 0, 500000, 0x90, 200, 64});
        p.events.push_back({200, 1, 500000, 0x80, 60, 0});
        saved.push_back(p);
    }
    // 6. Non-monotonic MIDI timestamps -> MUST be rejected
    {
        j2me_audio::Engine::SavedPlayer p;
        p.handle = 13;
        p.state = j2me_audio::Engine::Prefetched;
        p.midi = true;
        p.events.push_back({500, 0, 500000, 0x90, 60, 64});
        p.events.push_back({100, 1, 500000, 0x80, 60, 0});
        saved.push_back(p);
    }
    // 7. Valid MIDI player -> MUST be accepted
    {
        j2me_audio::Engine::SavedPlayer p;
        p.handle = 14;
        p.state = j2me_audio::Engine::Prefetched;
        p.midi = true;
        p.events.push_back({100, 0, 500000, 0x90, 60, 100});
        p.events.push_back({1000, 1, 500000, 0x80, 60, 0});
        saved.push_back(p);
    }

    const int restored = eng.restore(saved);
    assert(restored == 2);
    assert(eng.loadedPlayers() == 2);
    assert(eng.state(10) == j2me_audio::Engine::Started);
    assert(eng.state(14) == j2me_audio::Engine::Prefetched);
    assert(eng.state(11) == j2me_audio::Engine::Closed);
    assert(eng.state(12) == j2me_audio::Engine::Closed);
    assert(eng.state(13) == j2me_audio::Engine::Closed);
}

int main() {
    test_envelope();
    test_audio_restore_hardening();
    std::printf("BATCH2_CPP_UNIT_PASS\n");
    return 0;
}
"""

JAVA_MIDLET = r"""
import java.io.*;
import java.lang.ref.WeakReference;
import javax.microedition.midlet.*;
import javax.microedition.lcdui.*;
import javax.microedition.media.*;
import javax.microedition.io.file.*;
import javax.bluetooth.*;
import javax.microedition.pim.*;
import javax.microedition.sensor.*;

public class Batch2Probe extends MIDlet implements PlayerListener {
    private static class ProbeCanvas extends Canvas {
        boolean pointerOk = false;
        boolean micro3dOk = false;
        protected void paint(Graphics g) {
            pointerOk = hasPointerEvents() && hasPointerMotionEvents();
            Image img = Image.createImage(32, 32);
            Graphics ig = img.getGraphics();
            ig.setColor(0x00112233);
            ig.fillRect(0, 0, 32, 32);
            ig.setClip(4, 4, 16, 16);
            com.mascotcapsule.micro3d.v3.Graphics3D g3d = new com.mascotcapsule.micro3d.v3.Graphics3D();
            g3d.bind(ig);
            g3d.flush();
            g3d.release(ig);
            int[] px = new int[32 * 32];
            img.getRGB(px, 0, 32, 0, 0, 32, 32);
            micro3dOk = (px[0] & 0xFFFFFF) == 0x112233 && (px[5 * 32 + 5] & 0xFFFFFF) == 0x112233;
        }
    }

    private final StringBuffer events = new StringBuffer();
    private boolean done = false;

    public void playerUpdate(Player player, String event, Object data) {
        if (events.length() > 0) events.append(',');
        events.append(event);
        if ("closed".equals(event)) {
            done = true;
        }
    }

    private static byte[] makeWav() {
        int samples = 2000;
        int dataSize = samples * 2;
        ByteArrayOutputStream baos = new ByteArrayOutputStream();
        try {
            baos.write("RIFF".getBytes("ISO-8859-1"));
            writeLE32(baos, 36 + dataSize);
            baos.write("WAVEfmt ".getBytes("ISO-8859-1"));
            writeLE32(baos, 16);
            writeLE16(baos, 1);
            writeLE16(baos, 1);
            writeLE32(baos, 8000);
            writeLE32(baos, 16000);
            writeLE16(baos, 2);
            writeLE16(baos, 16);
            baos.write("data".getBytes("ISO-8859-1"));
            writeLE32(baos, dataSize);
            for (int i = 0; i < samples; i++) {
                writeLE16(baos, (i & 16) != 0 ? 4000 : -4000);
            }
        } catch (IOException e) {
            throw new RuntimeException(e.toString());
        }
        return baos.toByteArray();
    }

    private static void writeLE16(OutputStream o, int v) throws IOException {
        o.write(v & 0xFF);
        o.write((v >> 8) & 0xFF);
    }

    private static void writeLE32(OutputStream o, int v) throws IOException {
        o.write(v & 0xFF);
        o.write((v >> 8) & 0xFF);
        o.write((v >> 16) & 0xFF);
        o.write((v >> 24) & 0xFF);
    }

    protected void startApp() {
        try {
            // Check new R53-fit12 API stubs
            UUID u = new UUID(0x1101);
            boolean pimDenied = false;
            try { PIM.getInstance(); } catch (SecurityException se) { pimDenied = true; }
            boolean apiOk = u.toString().length() > 0
                && FileSystemRegistry.listRoots() != null
                && pimDenied
                && SensorManager.findSensors(null, null) != null
                && new WeakReference("ok").get() != null;

            final ProbeCanvas canvas = new ProbeCanvas();
            Display.getDisplay(this).setCurrent(canvas);
            canvas.repaint();
            canvas.serviceRepaints();

            Player p = Manager.createPlayer(new ByteArrayInputStream(makeWav()), "audio/x-wav");
            p.addPlayerListener(this);
            p.realize();
            p.start();
            p.stop();
            p.close();

            final boolean fApiOk = apiOk;
            Display.getDisplay(this).callSerially(new Runnable() {
                public void run() {
                    System.out.println("BATCH2_PROBE api=" + fApiOk
                        + " ptr=" + canvas.pointerOk
                        + " m3d=" + canvas.micro3dOk
                        + " done=" + done
                        + " events=" + events.toString());
                    notifyDestroyed();
                }
            });
        } catch (Throwable t) {
            System.out.println("BATCH2_PROBE_ERR " + t);
            notifyDestroyed();
        }
    }

    protected void pauseApp() {}
    protected void destroyApp(boolean u) {}
}
"""


def run_cmd(cmd, env=None):
    res = subprocess.run(cmd, cwd=ROOT, env=env, text=True, capture_output=True)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(map(str, cmd))}")
    return res.stdout


def check_class_inventory():
    classes = sorted((ROOT / "romfs" / "classes").rglob("*.class"))
    assert len(classes) == 337, f"expected 337 classes, got {len(classes)}"
    # Verify Vita Canvas native pointer hooks are preserved in bytecode AND native bridge!
    canvas_src = (ROOT / "java" / "javax" / "microedition" / "lcdui" / "Canvas.java").read_text(encoding="utf-8")
    assert "public native boolean hasPointerEvents();" in canvas_src
    assert "public native boolean hasPointerMotionEvents();" in canvas_src
    bridge_src = (ROOT / "src" / "runtime" / "midp_bridge.inc").read_text(encoding="utf-8")
    assert 'name=="hasPointerEvents" || name=="hasPointerMotionEvents"' in bridge_src
    assert "#if defined(J2ME_HOST_VITA)\n        ret_i(1);" in bridge_src
    # Verify Graphics3D pin in m3g_native_intrinsics.h matches compiled romfs class!
    g3d_sha = hashlib.sha256((ROOT / "romfs/classes/javax/microedition/m3g/Graphics3D.class").read_bytes()).hexdigest()
    intr_src = (ROOT / "src/m3g_native_intrinsics.h").read_text(encoding="utf-8")
    assert g3d_sha in intr_src, f"Graphics3D SHA-256 {g3d_sha} missing from m3g_native_intrinsics.h"
    print(f"[inventory] PASS (337 classes, Canvas touch hooks preserved, Graphics3D pin={g3d_sha[:12]}...)")


def main():
    check_class_inventory()
    with tempfile.TemporaryDirectory(prefix="pijava-sync-b2-") as td:
        tmp = Path(td)
        cpp = tmp / "test_b2.cpp"
        cpp.write_text(CPP_HARNESS, encoding="utf-8")
        for label, extra in (
            ("desktop-O2", ["-O2"]),
            ("asan-ubsan", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]),
        ):
            exe = tmp / f"b2_{label}"
            run_cmd([
                "c++", "-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
                f"-I{ROOT / 'src'}",
            ] + extra + [str(cpp), "-o", str(exe)])
            out = run_cmd([str(exe)])
            assert "BATCH2_CPP_UNIT_PASS" in out
            print(f"[{label}] {out.strip()}")

        vita_cap_cpp = tmp / "test_b2_vita_cap.cpp"
        vita_cap_cpp.write_text(
            '#include "api_state_envelope.h"\n'
            'static_assert(api_state_envelope::limit == 64u * 1024u * 1024u, "Vita cap");\n'
            'int main() { return 0; }\n',
            encoding="utf-8",
        )
        run_cmd([
            "c++", "-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-O2", "-DJ2ME_HOST_VITA=1",
            f"-I{ROOT / 'src'}", str(vita_cap_cpp), "-o", str(tmp / "b2_vita_cap"),
        ])
        run_cmd([str(tmp / "b2_vita_cap")])
        print("[vita-cap] PASS (64 MiB)")

        # Build desktop VM if not already fresh
        vm_bin = ROOT / "build" / "j2mevm"
        if not vm_bin.is_file():
            run_cmd(["python3", "-B", str(ROOT / "tools/build.py"), "--frozen-java"])
        assert vm_bin.is_file()

        # Compile and run Java probe MIDlet
        src_dir = tmp / "java_src"
        cls_dir = tmp / "java_cls"
        src_dir.mkdir()
        cls_dir.mkdir()
        (src_dir / "Batch2Probe.java").write_text(JAVA_MIDLET, encoding="utf-8")
        run_cmd([
            "javac", "-source", "8", "-target", "8", "-encoding", "UTF-8",
            "-bootclasspath", str(ROOT / "romfs/classes"),
            "-classpath", str(ROOT / "romfs/classes"),
            "-d", str(cls_dir),
            str(src_dir / "Batch2Probe.java"),
        ])
        jar_path = tmp / "batch2_probe.jar"
        with zipfile.ZipFile(jar_path, "w") as zf:
            zf.writestr("META-INF/MANIFEST.MF", "MIDlet-1: Batch2Probe, , Batch2Probe\r\n")
            for cf in sorted(cls_dir.rglob("*.class")):
                zf.write(cf, cf.relative_to(cls_dir).as_posix())

        log_path = tmp / "vm.log"
        png_path = tmp / "out.png"
        env = os.environ.copy()
        env["J2ME_ROOT"] = str(tmp / "vm_root")
        env["J2ME_FRAMES"] = "10"
        out = run_cmd([
            str(vm_bin),
            "--jar", str(jar_path),
            "--cp", str(ROOT / "romfs/classes"),
            "--log", str(log_path),
            "-o", str(png_path),
        ], env=env)
        combined = out + "\n" + (log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else "")
        probe_lines = [ln for ln in combined.splitlines() if "BATCH2_PROBE" in ln]
        print(f"[vm-probe] {probe_lines}")
        assert "BATCH2_PROBE api=true ptr=false m3d=true done=true events=durationUpdated,started,stopped,closed" in combined, combined

    print("ALL BATCH 2 UPSTREAM SYNC TESTS PASSED")


if __name__ == "__main__":
    main()
