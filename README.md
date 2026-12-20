# Supercow for PS Vita

PS Vita port wrapper for **Supercow** (originally by Nevosoft), built on top of the Marmalade `XE3U` loader from [shadowfight2-vita](https://github.com/franciscoclou/shadowfight2-vita).

> **Note:** This repository contains **no copyrighted game assets or binaries**. You must supply your own legally obtained Android Paid game files.

## Features
- Single universal VPK with **automatic PS Vita system language detection** (Russian / English)
- **Live 30 / 60 FPS toggle** via `SELECT`
- **Analog stick & D-pad support**, plus **Circle (`O`)** and **D-pad Down** mapped to look-down
- **PSTV support** (automatically disables front touch input on TV)
- **On-screen movement button hiding** (`hide_arrows = 1`)
- **Texture filtering override** (`default` / `linear` / `nearest`)
- Native **SceImeDialog** keyboard input
- OGG music streaming via `stb_vorbis` + `sceAudioOut`
- Hardened input queue validation (`sc_queue_guard`) and allocator guards

## Requirements & Installation
1. Install `Supercow.vpk` from the [Releases](https://github.com/Lukemcpe/supercow-vita/releases) page.
2. Copy your own Android **Paid** game files into `ux0:data/supercow/`:
   - `SupercowAndroidPaid.s3e`
   - `uploads.dz`
   - `music/*.ogg` (optional background music)
3. Launch **Supercow** from the LiveArea.

## Controls
| Button | Action |
| --- | --- |
| D-pad Left / Right or Left Stick | Move |
| Cross (`X`) | Jump |
| D-pad Down or Circle (`O`) | Look down |
| Start | Pause / Menu |
| Select | Toggle 30 / 60 FPS |
| Touchscreen | Full touch support (disabled on PSTV) |

## Configuration (`ux0:data/supercow/config.txt`)
The config file is auto-generated on first launch. Edit it and restart the game to apply changes:

| Key | Values | Default | Description |
| --- | --- | --- | --- |
| `language` | `auto`, `en`, `ru` | `auto` | System language auto-detection or forced language |
| `target_fps` | `30`, `60` | `60` | Starting frame rate (can be toggled live with `SELECT`) |
| `filter` | `default`, `linear`, `nearest` | `default` | Texture filtering override (`default` keeps the game's own setting) |
| `hide_arrows` | `0`, `1` | `0` | Set to `1` to hide on-screen movement arrow buttons |

Example `config.txt`:
```ini
language = auto
target_fps = 60
filter = default
hide_arrows = 0
```

The analog stick deadzone (0–127, default `40`) can be tuned in `ux0:data/supercow/controls.txt` via the `joystick` line.

## Building from Source
Requires [VitaSDK](https://vitasdk.org/), `vitaGL`, and `vitaShaRK`.

To build both Release (`Supercow.vpk`, no logs) and Debug (`Supercow_debug.vpk`, with logging):
```bash
./scripts/build_both.sh
```

## Credits & Licenses

- Loader base: **shadowfight2-vita** by Francisco Lourenço (MIT License)
- Wrapper fork base: **Supercow Vita port**
- Graphics & shaders: **vitaGL** and **vitaShaRK** by Rinnegatamante (LGPL License)
- Audio decoding: **stb_vorbis** (Public Domain / MIT) & **minimp3**
- **Swamp Attack** © Outfit7 / Moving Eye
- **Supercow** © Nevosoft

Wrapper code is licensed under the **MIT License** (see `LICENSE`). All original copyright notices from `shadowfight2-vita` and derivative contributors are preserved.
