# Swamp Attack PS Vita

Unofficial PS Vita wrapper/port of **Swamp Attack** (v3.0.1, Android / Marmalade SDK).

> **Note:** No copyrighted game files are included in this repository. You must supply your own legitimately obtained Android APK (v3.0.1) of Swamp Attack.

## Features

- Runs **Swamp Attack v3.0.1** natively on PS Vita (`TITLE_ID: SWMP00001`) via Marmalade XE3U loader.
- OpenGL ES 2.0 rendering powered strictly by **FluxGL** (`960×544`, `VGL_PROFILE_CACHED`).
- **Touchscreen-only** controls with hardware report-ID remapping for reliable multi-tap handling.
- Working **sound and music** via a built-in `openalext` mixer routed through `sceAudioOut` (44.1 kHz stereo), including working in-game volume controls and proper queue advancement when muted.
- Custom LiveArea icon, background, and startup image.

## Requirements

- PS Vita / PS TV with CFW (HENkaku / h-encore).
- `kubridge.skprx` installed and loaded in `ur0:tai/config.txt`.
- `libshacccg.suprx` installed (shader compiler required by FluxGL / vitaGL).
- Your own **Swamp Attack v3.0.1** Android APK (`com.outfit7.movingeye.swampattack`, `armeabi-v7a`).

## Installation

1. Obtain and extract the Android APK of **Swamp Attack v3.0.1** (`armeabi-v7a`).
2. Install `SwampAttack.vpk` on your PS Vita via VitaShell.
3. Create the data folder `ux0:data/swampattack/`.
4. Copy the game data from your APK's `assets/` folder into `ux0:data/swampattack/` (you can skip `mmadsdk/`).
5. Place `SwampAttack.s3e` into `ux0:data/swampattack/` (it is unpacked automatically on first launch).
6. Launch **Swamp Attack** from LiveArea.

Debug builds write logs to `ux0:data/swampattack/debug.log`. Release builds (`-DSF_RELEASE=ON`) compile logging out completely and do not create a log file.

## Controls

- **Touchscreen only** — tap and interact directly, just like on Android.

## Building from Source

Requires **VitaSDK**, CMake, and a local build of **FluxGL** placed alongside this repository (`../FluxGL`):

```bash
export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"

# 1. Build FluxGL
git clone --depth 1 [https://github.com/rivalzigzack/FluxGL.git](https://github.com/rivalzigzack/FluxGL.git) ../FluxGL
make -C ../FluxGL -B -j"$(nproc)" LEGACY_SHARK=1

# 2. Build Swamp Attack (release, no logs)
cmake -B build-release -S . \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DSF_RELEASE=ON \
  -DSF_VERBOSE_LOG=OFF
cmake --build build-release -j"$(nproc)"
```

The resulting package will be generated at `build-release/SwampAttack.vpk`. You can pass `-DFLUXGL_DIR=/path/to/FluxGL` if FluxGL is located elsewhere.

## Credits & Licenses

- Loader base: [shadowfight2-vita](https://github.com/franciscoclou/shadowfight2-vita) by Francisco Lourenço (**MIT License**)
- Wrapper fork base: **Supercow Vita port**
- Renderer: [FluxGL](https://github.com/rivalzigzack/FluxGL) by rivalzigzack (**LGPL-3.0-or-later**), based on [vitaGL](https://github.com/Rinnegatamante/vitaGL) and [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) by Rinnegatamante (**LGPL License**)
- Audio decoding: **stb_vorbis** (Public Domain / MIT) & **minimp3**
- **Swamp Attack** © Outfit7 / Moving Eye
- **Supercow** © Nevosoft

Wrapper code is licensed under the **MIT License** (see `LICENSE`). All original copyright notices from `shadowfight2-vita` and derivative contributors are preserved.
