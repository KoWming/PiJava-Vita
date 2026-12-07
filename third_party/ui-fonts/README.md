# Native UI fonts

These two unmodified TrueType fonts are bundled for the Vita native host UI.
They are separate from the existing Java bitmap fonts. No conversion, subsetting,
renaming, glyph editing, or font synthesis was performed.

## DejaVu Sans

- Runtime asset: `romfs/font/DejaVuSans.ttf`
- Copied unchanged from `/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf`
- Debian package: `fonts-dejavu-core` version `2.37-6`
- Upstream: https://dejavu-fonts.github.io/
- Size: **759720 bytes**
- SHA-256: `abdc775b21b1bc470d50c97e790d276f2054b7504e56e5bd3e64f48d68582322`
- Bitstream Vera license; DejaVu changes are in the public domain. The complete
  Debian copyright file, including the font's permission, copyright, trademark,
  naming, and disclaimer terms, is retained verbatim as `DejaVu-copyright.txt`.
  The Debian-packaging GPL-2+ stanza does not change the font's own license.

## Droid Sans Fallback Full

- Runtime asset: `romfs/font/DroidSansFallbackFull.ttf`
- Copied unchanged from `/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf`
- Debian package: `fonts-droid-fallback` version `1:6.0.1r16-1.1`
- Upstream: https://android.googlesource.com/platform/frameworks/base/
- Size: **4033420 bytes**
- SHA-256: `acb6440a713d880a13a21b468ba7cd43f5a2b2934972e51be791c880730777b8`
- Copyright © 2006, 2007, 2008, 2009, 2010 Google Corp. Droid is a trademark
  of Google Corp. Licensed under Apache License 2.0. The complete Debian
  copyright file is retained verbatim as `Droid-copyright.txt`; the complete
  license is retained verbatim as `Apache-2.0.txt`.

Both fonts remain under their respective licenses, not relicensed as PiJava
source. Their licenses permit redistribution alongside this GPL-3.0 project.
No trademark endorsement or extra trademark permission is claimed.

## Redistribution and provenance

Vita packaging includes both fonts at `app0:/font/` and this notice together with
all three license/copyright files at `app0:/licenses/`. Packaged names are
`UI-fonts.txt`, `DejaVu-copyright.txt`, `Droid-copyright.txt`, and `Apache-2.0.txt`.
The source operating-system files are inputs only; normal builds never depend
on fonts or licenses installed on the build host.

Verbatim notice SHA-256 values:

- `DejaVu-copyright.txt` (3859 bytes):
  `63d3ba759d12804c5b31a9d5940d855c1820d1f5999e6b0872eb1c7ff045fbc9`
- `Droid-copyright.txt` (1250 bytes):
  `f44dda1cd553ac22e7020b016dcce8a521b56de0995dc63c9eff746d9121f64f`
- `Apache-2.0.txt` (11358 bytes):
  `cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30`
