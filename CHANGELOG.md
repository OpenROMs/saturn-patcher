# Changelog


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
