# Supercow for PS Vita

PS Vita wrapper/port of **Supercow** (Android Paid release) built on top of the MIT-licensed Marmalade `XE3U` loader [`shadowfight2-vita`](https://github.com/franciscoclou/shadowfight2-vita) by Francisco Lourenço.

> **Note:** This repository contains **only** the loader source code and Vita metadata. No copyrighted game assets or binaries are included.

## Features
- Native **960×544** rendering via `vitaGL`
- **30 / 60 FPS** live toggle via **Select**
- Virtual touch buttons + hardware controls (**D-pad Left/Right** to move, **Cross (X)** to jump, **Start** to pause)
- `SceImeDialog` support for entering player save names
- Audio streaming via `stb_vorbis` with a thread-safe audio mutex
- Automatic `LZMA_ALONE` unpacking of `SupercowAndroidPaid.s3e` on first launch
- Language selection via `ux0:data/supercow/config.txt` (`language = en` or `language = ru`)

## Requirements
- PS Vita with `kubridge` installed (and `libshacccg.suprx` for shader compilation via `vitaShaRK`)
- Legal copy of the **Android Paid** version of Supercow (`SupercowAndroidPaid.s3e` and `uploads.dz` with accompanying asset folders)

## Installation
1. Install `Supercow.vpk` from the [Releases](../../releases) page.
2. Copy the game files from your Android Paid copy into `ux0:data/supercow/`:
   - `SupercowAndroidPaid.s3e`
   - `uploads.dz`
   - `archive/`
   - `music/`
   - `activityHandlers/`, `FBDialog.bundle/`, `files`, `s3eWebView`, `settings`, `splash`, `splash1`
3. Launch **Supercow** from LiveArea. On first launch, `SupercowAndroidPaid.s3e` is unpacked automatically.

## Controls
- **D-pad Left / Right** (or touch arrows): Move
- **Cross (X)** (or touch button): Jump
- **Start**: Pause / Menu
- **Select**: Toggle between 30 FPS and 60 FPS

## Building
Requires [VitaSDK](https://vitasdk.org/) with `vitaGL`, `vitaShaRK`, and `liblzma`:

```bash
export VITASDK=/usr/local/vitasdk
export PATH=$VITASDK/bin:$PATH
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake
cmake --build build -j4
```

## Credits & Licenses
- **Port wrapper / loader base:** [`shadowfight2-vita`](https://github.com/franciscoclou/shadowfight2-vita) — Copyright (c) 2026 Francisco Lourenço (**MIT License**)
- **Graphics:** [`vitaGL`](https://github.com/Rinnegatamante/vitaGL) — Rinnegatamante (**LGPL**)
- **Shader compiler:** [`vitaShaRK`](https://github.com/Rinnegatamante/vitaShaRK) — Rinnegatamante (**LGPL**)
- **OGG decoding:** [`stb_vorbis`](https://github.com/nothings/stb) — Sean Barrett (**Public Domain / MIT**)
- **Decompression:** `liblzma` / XZ Utils — Lasse Collin (**0BSD / Public Domain**)
- **Runtime dependency:** [`kubridge`](https://github.com/TheOfficialFloW/kubridge) — TheOfficialFloW
- **Toolchain:** VitaSDK team
