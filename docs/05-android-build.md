# 05 — Android build (ReXGlue Android SDK)

## SDK Android

ReXGlue release desktop tidak menyertakan komponen Android. SDK Android diambil
dari `nfsmw-android` (commit `a7e6e4c3ca71064d0eea56d91fcc8aaf63418fc7`):

```
toolchain/nfsmw-android/sdk
toolchain/nfsmw-android/sdk/thirdparty
```

**Lisensi:** `nfsmw-android` adalah **GPL-3.0**. App yang menautkan SDK ini
harus mengikuti GPL-3.0 saat didistribusikan. Ini catatan penting jika nanti
APK dirilis publik.

## Thirdparty

`tools/fetch_thirdparty.py` resmi meng-clone semua submodule (termasuk `catch2`
yang hanya untuk test) dan lambat. Diganti fetch selektif.

Status akhir:

- `sdk/thirdparty` ~**204 MB**
- Wajib terisi: `cli11`, `libmspack`, `FFmpeg`, `tomlplusplus`, `simde`,
  `xxHash`, `spdlog`, `fmt`, `utfcpp`, `imgui`, `sdl3`, `vulkan-headers`,
  `vulkan-memory-allocator`, `spirv-headers`, `spirv-tools`, `glslang`
- Perbaikan yang dilakukan: re-fetch `vulkan-headers`, `tomlplusplus`,
  `xxHash`, `utfcpp`, `vulkan-memory-allocator`, `o1heap`, dan `FFmpeg`
  (FFmpeg lengkap 87 MB; sebelumnya hanya overlay config/template).

## App Android

Struktur:

```
android/
  settings.gradle, build.gradle, gradle.properties, local.properties
  app/build.gradle
  app/src/main/AndroidManifest.xml
  app/src/main/java/com/awrecomp/android/MainActivity.java
  app/src/main/cpp/CMakeLists.txt
```

- Package: `com.awrecomp.android`
- `MainActivity extends SDLActivity` (SDL3), library `SDL3` + `main`
- `REX_APP_FOLDER` di-set ke `getExternalFilesDir(null)`
- `awrecomp.toml` ditulis runtime:
  `game_data_root = <external files>/game`, `gpu_plugin = "xenos"`
- NDK: `27.3.13750724` (Clang 18.0.4), symlink di
  `/home/agoy/Android/Sdk/ndk/27.3.13750724`
- CMake: `/usr` (3.25.1) via `cmake.dir`
- compileSdk/targetSdk 34, minSdk 26, ARM64 only

## Catatan build

`rexruntime` me-link `imgui` secara **PRIVATE**, sehingga include `imgui.h`
tidak terbawa ke target app. Sama seperti `nfsmw-android`, target `awrecomp`
harus diberi include langsung:

```cmake
if(TARGET imgui)
    target_include_directories(awrecomp PRIVATE
        $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
```

### Entry point Android

`windowed_app_main_sdl.cpp` bawaan SDK meng-hardcode
`WindowedApp::GetCreator("nfsmw")`. Untuk project ini identifier dibuat
configurable lewat `REXGLUE_ANDROID_APP_ID`, lalu target app menetapkannya:

```cmake
target_compile_definitions(awrecomp PRIVATE REXGLUE_ANDROID_APP_ID="awrecomp")
```

Tanpa ini `SDL_main` langsung return dalam ~10 ms dan tidak ada hook
`OnConfigurePaths`/`OnPreSetup` yang dipanggil.

### 16 KB page size

Android 15+ menolak ELF dengan LOAD alignment 4 KB. Semua `.so`, termasuk
`libmain.so`, harus di-link dengan:

```cmake
target_link_options(awrecomp PRIVATE "-Wl,-z,max-page-size=16384")
```

dan `packaging { jniLibs { useLegacyPackaging false } }` supaya `.so`
tersimpan uncompressed + page-aligned di APK.

## Build

```bash
cd android
ANDROID_HOME=/home/agoy/Android/Sdk \
ANDROID_SDK_ROOT=/home/agoy/Android/Sdk \
CMAKE_BUILD_PARALLEL_LEVEL=4 \
./gradlew :app:assembleDebug --no-daemon --stacktrace
```

Output: `android/app/build/outputs/apk/debug/app-debug.apk`

## Data game di HP

APK tidak berisi game. Push dump ke folder app-specific:

```bash
# sekali jalan: install APK + push data + launch
tools/deploy_android.sh
```

atau manual:

```bash
adb push /home/agoy/xbox360/awrecomp/dump/. \
  /sdcard/Android/data/com.awrecomp.android/files/game/
```

Ukuran ~6,64 GB. Folder ini bisa diakses app tanpa izin storage global.

## Status

- Build APK sedang berjalan (SDK + 167 TU generated code, ARM64).
- Belum install/tes di HP.
- Setelah APK jadi: install via `adb install -r`, push data, buka app,
  cek Vulkan/menu.

## Status Android (terverifikasi di SM-S938B)

Berhasil boot sampai **title screen** dan masuk **intro cinematic** dengan
render penuh (±60 fps, audio aktif, Vulkan/Adreno).

### Izin data game

`adb push` membuat file milik user `shell` dengan direktori mode `2770`
(grup `ext_data_rw`). Proses app bukan anggota grup itu, sehingga
`std::filesystem::status()` gagal dengan `Permission denied` dan runtime
abort. `tools/deploy_android.sh` sekarang menjalankan:

```bash
adb shell chmod -R a+rX "$DEST"
```

setelah push. Data game hanya dibaca, jadi cukup world-readable.

### Orientasi

Manifest memakai `android:screenOrientation="landscape"`. Jika rotasi
perangkat sedang dikunci (One UI), sistem menampilkan app landscape secara
letterbox di layar portrait. Untuk full screen, aktifkan auto-rotate atau
set rotasi landscape sebelum menjalankan app:

```bash
adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 1
```

### Assertion SDL saat startup

SDL 3.5.0 (debug) memicu `SDL_UnlockRWLock: rc == 0` saat inisialisasi
audio/resize di Android. Game tetap berjalan, tetapi dialog assert
memblokir layar. `src/thread/pthread/SDL_sysrwlock.c` di SDK diubah agar
mencatat warning dan melanjutkan, bukan abort.

### Langkah berikutnya

- Kontrol sentuh / mapping gamepad virtual untuk gameplay.
- Build Release + strip untuk distribusi.
- Uji stabilitas lebih lama (thermal, memory, transisi level).

## Kontrol sentuh

Overlay gamepad ada di:

- `android/app/src/main/java/com/awrecomp/android/TouchControlsView.java`
- `android/app/src/main/cpp/android_touch.cpp` (JNI ke
  `rex_sdl_set_touch_gamepad_state`)

Layout: stick kiri (gerak), stick kanan (kamera), D-pad, A/B/X/Y, LB/RB,
LT/RT, Back/Start. Posisi memakai fraksi layar sehingga tetap proporsional.

### Keystroke dari sentuh

`XInputGetState` dan `XInputGetKeystroke` sama-sama membaca
`controller->state.gamepad`. State sentuh awalnya hanya di-refresh di
`GetDeviceState`, sehingga judul dan dialog pause (yang memakai keystroke)
tidak melihat tombol sentuh. `SDLInputDriver::GetDeviceKeystroke` sekarang
me-refresh state dari `LeerTouch()` sebelum menghitung keystroke.

Tanpa perbaikan ini menu utama bisa dibuka dengan keyevent, tetapi tombol
sentuh tidak bereaksi.
