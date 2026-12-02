# saturn-patcher

Cross-platform applier for [Sega Saturn Patcher](https://segaxtreme.net/resources/sega-saturn-patcher.73/) `.ssp` patch files. Works natively on Linux and Windows, no Wine required.

C++17 port of [`ralfguth/saturn-patcher-egui`](https://github.com/ralfguth/saturn-patcher-egui) v0.1.0.

The official Sega Saturn Patcher is a Windows-only WPF/.NET 5 app that does not run under Wine. This is a clean-room re-implementation of the `.ssp` apply path: ZIP extraction, ISO9660 walk over raw 2352-byte sectors, `bsdiff` patching, and Mode-1 EDC + ECC P/Q regeneration.

## Features

- Native Linux + Windows binaries (no .NET, no Wine)
- GUI (Dear ImGui + SDL2) with drag-and-drop and light / dark / system theme
- CLI for scripting
- Works on standard `.bin` / `.cue` rips (raw 2352-byte sector BIN)

## Limitations

- Only handles `.ssp` patches that keep every patched file the same size (in-place rewrite). Patches that grow files would need a full ISO rebuild, which is not implemented.
- Operates on Track 1 of a BIN/CUE rip only.

## Usage

### GUI

```
saturn-patcher-gui
```

Drag a `.ssp` and the Track 1 `.bin` onto the window (or use the buttons), then click **Apply Patch**.

### CLI

```
saturn-patcher <patch.ssp> <track1.bin>
```

Patches the BIN in place. Make a copy of your dump first — the tool does not back up.

## Building from source

Dependencies (Debian/Ubuntu):

```
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
    libzip-dev libssl-dev libbz2-dev libsdl2-dev libgtk-3-dev libgl-dev
```

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Produces `build/saturn-patcher` and `build/saturn-patcher-gui`.

Dear ImGui is fetched at configure time by CMake (v1.93.1), so the first
configure needs network access.

On macOS, install the dependencies with Homebrew:

```
brew install cmake ninja pkg-config libzip openssl sdl2
cmake -B build -DCMAKE_BUILD_TYPE=Release -G Ninja \
  -DCMAKE_PREFIX_PATH=$(brew --prefix) \
  -DOPENSSL_ROOT_DIR=$(brew --prefix openssl) \
  -DSDL2_DIR=$(brew --prefix sdl2)/lib/cmake/SDL2
cmake --build build
```

On Windows, install the dependencies with vcpkg (`vcpkg.json` lists `libzip`,
`openssl`, `sdl2` and `bzip2`):

```
cmake -B build -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

## Implementation notes

- `.ssp` payloads are BSDIFF40 patches (bsdiff 4.x). Their control, delta and
  extra blocks are bzip2-compressed, so libbz2 is required to apply real
  patches.
- The bsdiff core is vendored from
  [`mendsley/bsdiff`](https://github.com/mendsley/bsdiff) (BSD-2-Clause, derived
  from Colin Percival's bsdiff 4.3) in `vendor/bsdiff`. The BSDIFF40 header and
  the three bzip2 blocks are handled in `src/bsdiff40.cpp`.
- MD5 comes from OpenSSL EVP, ZIP from libzip, and the EDC/ECC primitives are
  ported from [`ecmlib`](https://github.com/Danixu/rust-error-code-modeler)
  (MIT), originally from Neill Corlett's ECM.

## License

GPL-3.0-or-later. The EDC/ECC primitives are ported from [`ecmlib`](https://github.com/Danixu/rust-error-code-modeler) (MIT), originally from Neill Corlett's [ECM](https://web.archive.org/web/20200625132518/http://www.neillcorlett.com/cmps/).
