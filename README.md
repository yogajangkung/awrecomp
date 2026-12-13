# awrecomp: Alan Wake (Xbox 360) on Android by static recompilation

Runs **Alan Wake (Xbox 360)** on Android ARM64. ReXGlue recompiles the game's PowerPC code to C++,
and a Xenia-derived Vulkan backend renders it. You need your own copy of the game disc.

This repository contains no game files: no ISO, XEX, PE, generated C++, or game assets.

## Status

- **Disc to PE:** XDVDFS is read directly from the ISO, `default.xex` is extracted, and the retail
  XEX is decrypted and decompressed to a PE. The binary identity is verified (table below).
- **Codegen:** ReXGlue 0.10.0 produces 167 translation units, 46,958 `sub_*` functions, and
  384 switch tables. The CRT save/restore tables are detected automatically.
- **PC:** with Clang 19.1.7, the game boots to the main menu and the intro cutscene with Vulkan
  and audio. The laptop's Intel GPU then hits `VK_ERROR_DEVICE_LOST`, a driver issue, not codegen.
- **Android:** playable on a Samsung SM-S938B (Adreno 830). The app bundles the Mesa Turnip driver
  and has touch controls, gamepad support, and a 30 FPS cap to keep the phone cool.
- **aw-nr** (`nr` flavor, separate app id `com.awrecomp.android.nr`):
  - a portrait launcher that picks the ISO, checks the title ID, and reads the game straight
    from the disc image;
  - native renderer work that replaces the costliest emulated GPU work: native bloom, a native
    shadow atlas, native images for resolve outputs, skipped dead EDRAM transfers, and in-pass
    copies through `VK_KHR_dynamic_rendering_local_read`;
  - an on-device check loop (`tools/awnr_check.sh`) that compares native output with the
    emulated path.

Step-by-step notes are in `docs/01-xex.md` to `docs/05-android-build.md`.

## Layout

```
awrecomp/
  awrecomp_manifest.toml  # ReXGlue project
  aw_analysis.toml        # codegen options and manual function entries
  src/                    # app class, game hooks
  android/                # Android app: flavors main (stable) and nr (launcher + native renderer)
  nr/shaders/native/      # native renderer shaders (GLSL)
  tools/
    extract_xdvdfs.py     # ISO -> default.xex (or the whole tree), no 7z needed
    xex_to_pe.py          # retail XEX (AES, BASIC compression) -> PE
    rexglue.sh            # ReXGlue 0.10.0 through a local glibc sysroot
    run_pc.sh             # run the PC build through the sysroot
    deploy_android.sh     # install the APK, push extracted data, launch
    awnr_*.sh             # aw-nr boot, check, and screenshot loops over adb
  docs/                   # notes for each step
```

## Reproduce

```bash
python3 tools/extract_xdvdfs.py --iso /path/to/Alan_Wake.iso --out dump/default.xex
python3 tools/xex_to_pe.py --xex dump/default.xex --out dump/default.pe
tools/rexglue.sh  # codegen, see docs/02-codegen.md
cd android && ./gradlew :app:assembleNrRelease
```

## Binary identity (verified)

| Field | Value |
|---|---|
| Title ID | `4D530805` (Alan Wake) |
| Media ID | `54E34DF4` |
| Version | `0x00000001` / base `0x00000001` |
| Region | all regions |
| XEX SHA-256 | `436b9b3d86743a6dd369242d0ead46582425f0d3235c44e679a3751aa81e7f08` |
| PE SHA-256 | `328336bace0a06c9e3b586e8f38736bd45ec64abd189da0f85f02305599a3c6a` |
| Image base | `0x82000000` |
| Entry point | `0x82737008` |
| Image size | `0x1120000` (17,956,864 bytes) |
| Encryption | NORMAL (retail AES) |
| Compression | BASIC |
| Imports | `xboxkrnl.exe` 312 + `xam.xex` 136 = 448 |

## Not in this repository

- **The ReXGlue Android SDK** (`toolchain/nfsmw-android/sdk`, GPL-3.0) with the aw-nr changes
  (native renderer, ISO launcher support, Turnip fixes). These live only on the local machine.
- **The Turnip driver** (`libvulkan_turnip_gen8.so`, Mesa, MIT). Place it in
  `android/app/src/main/jniLibs/arm64-v8a/`.
- **Game data:** ISO, XEX, PE, generated code, and Remedy's shader sources. Use your own disc.
- **aw-nr sources generated from the recompiled code:** `src/aw_hot_locals.cpp`,
  `src/aw_pm4_draws.cpp` and `src/aw_fmod_mix.cpp`. After codegen, rebuild them with
  `tools/localize_hot.py`, `tools/pm4_native_gen.py` and `tools/fmod_neon_gen.py`.

## License

GPL-3.0 (see `LICENSE`). The on-screen gamepad is ported from XDroid360 (MIT, see
`android/app/src/main/assets/licenses/XDroid360-LICENSE`).
