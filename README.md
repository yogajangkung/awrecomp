# Alan Wake — Xbox 360 → Android (static recompilation)

Proyek baru, terpisah dari proyek lama. Tujuan: menjalankan **Alan Wake (Xbox 360)**
di Android ARM64 lewat static recompilation, dengan dump game milik pengguna sendiri.

Repo ini **tidak** berisi game, XEX, PE, ISO, generated C++, atau asset apa pun.
Semua data game di `dump/` bersifat lokal dan di-gitignore.

## Status

**Langkah 1 selesai:** ISO berhasil dibaca sebagai XDVDFS, `default.xex` diekstrak,
XEX retail didekripsi/didekompresi menjadi PE, dan identitas binary sudah diverifikasi.

**Langkah 2 selesai:** codegen ReXGlue 0.10.0 berhasil — 167 TU, 46.958 fungsi
`sub_*`, 384 switch table, CRT tables terdeteksi otomatis.

**Langkah 3 selesai (build):** `build/pc-clang/awrecomp` (156 MB) berhasil
dibangun dengan Clang 19.1.7 + ReXGlue 0.10.0. PC boot sudah mencapai **main menu** dan **New Game → intro cutscene**
(difficulty/brightness berfungsi), dengan Vulkan + audio. Setelah intro, GPU
Intel Mesa hang `VK_ERROR_DEVICE_LOST` (bukan fatal codegen); workaround
lavapipe hanya menghasilkan window hitam/terlalu lambat.

**Android:** SDK Android (`nfsmw-android`, GPL-3.0) + thirdparty 204 MB sudah
lengkap. App minimal (`SDLActivity` + CMake/Gradle, NDK r27d) sedang dibangun
menjadi APK ARM64 (`docs/05-android-build.md`). Input memakai
virtual Xbox 360 pad (`tools/vpad.py`). Bukti: `reports/menu_pc.png`,
`reports/intro_pc.png` (`docs/04-first-boot.md`).

Lihat `docs/01-xex.md`, `docs/02-codegen.md`, `docs/03-pc-build.md`.

## Struktur

```
awrecomp/
  dump/                 # default.xex + default.pe (gitignored)
  docs/                 # hasil analisis dan status (01–04)
  awrecomp_manifest.toml
  aw_analysis.toml
  tools/
    extract_xdvdfs.py   # ISO XGD -> default.xex (tanpa 7z)
    xex_to_pe.py        # XEX retail NORMAL/BASIC -> PE (AES + BASIC)
    rexglue.sh          # ReXGlue 0.10.0 via local glibc sysroot
  generated/            # output codegen (gitignored)
  toolchain/            # ReXGlue + sysroot (gitignored)
  build/                # output build PC (gitignored)
  tools/run_pc.sh       # jalankan build PC via sysroot lokal
```

## Reproduksi

```bash
python3 tools/extract_xdvdfs.py \
  --iso /home/agoy/xbox360/iso/Alan_Wake.iso \
  --out dump/default.xex

python3 tools/xex_to_pe.py \
  --xex dump/default.xex \
  --out dump/default.pe
```

## Identitas binary (terverifikasi)

| Field | Nilai |
|---|---|
| Title ID | `4D530805` (Alan Wake) |
| Media ID | `54E34DF4` |
| Version field | `0x00000001` / base `0x00000001` |
| Region | all regions |
| XEX SHA-256 | `436b9b3d86743a6dd369242d0ead46582425f0d3235c44e679a3751aa81e7f08` |
| PE SHA-256 | `328336bace0a06c9e3b586e8f38736bd45ec64abd189da0f85f02305599a3c6a` |
| Image base | `0x82000000` |
| Entry point | `0x82737008` |
| Image size | `0x1120000` (17.956.864 byte) |
| Encryption | NORMAL (retail AES) |
| Compression | BASIC |
| Import libs | `xboxkrnl.exe` 312 + `xam.xex` 136 = 448 |

## Berikutnya

1. Build PC dengan **Clang 18+** dan ReXGlue SDK.
2. Boot ke logo/menu; catat crash pertama.
3. Setelah PC stabil, build Android ARM64.

## Yang tidak ada di repo ini

- **SDK ReXGlue Android** (`toolchain/nfsmw-android/sdk`, GPL-3.0) beserta perubahan aw-nr
  (native renderer, launcher ISO, perbaikan Turnip). Kode itu hanya ada di mesin lokal.
- **Driver Turnip** (`libvulkan_turnip_gen8.so`, Mesa, MIT): taruh sendiri di
  `android/app/src/main/jniLibs/arm64-v8a/`.
- **Data game**: ISO, XEX, PE, hasil codegen, dan source shader Remedy. Pakai disc milik sendiri.
