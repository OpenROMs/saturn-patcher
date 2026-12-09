# Changelog

## [0.2.1] - 2026-12-09
- Linux archives now bundle `libzip.so.4` in `libs/` and set an
  `$ORIGIN/libs` rpath, so the binaries start on distributions that do not
  ship a libzip4 package (Ubuntu 22.04, Fedora, ...)
- CI verifies the packaged Linux archive by running `saturn-patcher --version`
  from the extracted tarball

## [0.2.0] - 2026-12-09
- Added `saturn-patcher build <original.bin> <modified.bin> <out.ssp>`, a native
  C++17 port of OpenROM's Dart `SspBuilder`: ISO9660 root-directory walk, per-file
  bsdiff, `changes.md5` with the MD5 of the original file, and `version.txt`
- Added `saturn-patcher apply` and kept the original two-argument CLI form
- New BSDIFF40 encoder (`src/bsdiff_encode.cpp`), a C++17 port of Colin
  Percival's bsdiff 4.3, replacing the unused ENDSLEY/BSDIFF43 encoder
- Extracted the ISO9660 reader into `src/iso9660.cpp`, shared by apply and build
- Added a CTest suite (`ssp_builder_test`) covering archive structure, build
  round-trip, reference-patch compatibility, size mismatch rejection and
  missing-file handling
- Release workflow now builds linux-arm64 as well, pins Linux to ubuntu-24.04
  and runs the test suite on every platform


## [0.1.1] - 2026-12-02
- Added macOS arm64 and x86_64 builds; release artifacts bundle their dylibs
- Native NSOpenPanel file picker and NSAppearance dark-mode detection on macOS


## [0.1.0] - port baseline
- C++17 port of ralfguth/saturn-patcher-egui v0.1.0
- Feature-complete with upstream
- Ported core, CLI, and GUI from Rust to C++17
- Replaced egui/eframe with Dear ImGui + SDL2
- Replaced cargo/qbsdiff with vendored bsdiff 4.3
- Replaced md-5 crate with OpenSSL EVP MD5
