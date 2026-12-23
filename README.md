# Swamp Attack PS Vita

Unofficial PS Vita wrapper/port of **Swamp Attack** (v3.0.1, Android / Marmalade SDK).

> **Note:** No copyrighted game files are included in this repository. You must supply your own legitimately obtained Android APK (v3.0.1) of Swamp Attack.

## Features

- Runs **Swamp Attack v3.0.1** natively on PS Vita (`TITLE_ID: SWMP00001`) via Marmalade XE3U loader.
- OpenGL ES 2.0 rendering powered by **FluxGL** (`960×544`, `VGL_PROFILE_CACHED`).
- **Touchscreen-only** controls with hardware report-ID remapping for reliable multi-tap handling.
- Working **sound and music** via a built-in `openalext` mixer routed through `sceAudioOut` (44.1 kHz stereo), including working in-game volume controls.
- Custom LiveArea icon, background, and startup image.

## Requirements

- PS Vita / PS TV with CFW (HENkaku / h-encore).
- `kubridge.skprx` installed and loaded in `ur0:tai/config.txt`.
- Your own **Swamp Attack v3.0.1** Android APK (`com.outfit7.movingeye.swampattack`).

## Installation
0. Obtain the Android APK of Swamp Attack v3.0.1 (armeabi-v7a) and extract it.
1. Install `SwampAttack.vpk` on your PS Vita via VitaShell.
2. Create the data folder `ux0:data/swampattack/`.
3. Copy the game data from your APK's `assets/` folder into `ux0:data/swampattack/` (you can skip `mmadsdk/`).
4. Place the unpacked `SwampAttack.s3e` binary into `ux0:data/swampattack/`.
5. Launch **Swamp Attack** from LiveArea.

Debug logs are written to `ux0:data/swampattack/debug.log`.

## Controls

- **Touchscreen only** — tap and interact directly, just like on Android.

## Building from Source

Requires **VitaSDK** and CMake:

```bash
export VITASDK="${VITASDK:-/usr/local/vitasdk}"
cmake -B build -S .
cmake --build build -j"$(nproc)"
```

The resulting package will be generated at `build/SwampAttack.vpk`.

## Credits & Licenses
- Loader base: [shadowfight2-vita](https://github.com/franciscoclou/shadowfight2-vita) by Francisco Lourenço (**MIT License**)
- Graphics & shaders: [vitaGL](https://github.com/Rinnegatamante/vitaGL) and [vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK) by Rinnegatamante (**LGPL License**)
- Audio decoding: `stb_vorbis` (Public Domain / MIT)
- Wrapper fork base: **Supercow Vita port**
- Audio decoding: **stb_vorbis** (Public Domain / MIT) & **minimp3**
- **Swamp Attack** © Outfit7 / Moving Eye

Wrapper code is licensed under the **MIT License** (see `LICENSE`). All original copyright notices from `shadowfight2-vita` and derivative contributors are preserved.
