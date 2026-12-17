# Pi Java Vita — PlayStation Vita J2ME / MIDP Emulator

<img src="assets/icon.png" width="120" alt="Pi Java logo">

Native PlayStation Vita port of the **Pi Java** J2ME / MIDP emulator, written in C++17 with a bundled 337-class Java runtime library (including JSR-184 M3G and native C++/NEON/3-core SMP MascotCapsule Micro3D v3).

- **Upstream Repository**: [https://github.com/incuryou/PiJava](https://github.com/incuryou/PiJava) (by **乔治的蛋**)
- **AI-Assisted Port Notice**: The PlayStation Vita platform port, three-core Cortex-A9 SMP + ARMv7 NEON 3D software rasterizer optimizations, CI workflows, and porting/runtime documentation were developed with AI assistance.
- **No Bundled Game ROMs / JARs**: Neither this repository nor the automated GitHub Release `.vpk` packages contain any commercial or copyrighted J2ME game files (`.jar` / `.jad`). Copy your legally obtained games to `ux0:data/PiJava/games/`.

See [README.md](README.md) (Chinese) for real UI screenshots, controls, directory structure, and installation instructions, and [PORTLOG.md](PORTLOG.md) for the PS Vita porting changelog.

## Quick Build (PS Vita)

```sh
export VITASDK=/usr/local/vitasdk
python3 -B tools/build.py --vita --vita-preflight
python3 -B tools/build.py --vita --frozen-java
python3 -B tools/vita_verify.py build/PiJava-Vita-v0.87.vpk --title-id PJAV00001
```

## License

Project-owned code is licensed under [**GPL-3.0-or-later**](LICENSE). Third-party sources, fonts, and runtime libraries retain their original licenses; see [NOTICE.md](NOTICE.md) and [THIRD_PARTY.md](THIRD_PARTY.md).
