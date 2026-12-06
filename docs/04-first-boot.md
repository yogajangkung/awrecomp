# 04 — First PC boot / bring-up

## Hasil build

- `build/pc-clang/awrecomp` — 156 MB, ELF x86-64, debug info.
- Clang 19.1.7 + ReXGlue 0.10.0.
- Full build sukses (`173/173`), tanpa error link.

## Game data

`dump/` sekarang berisi seluruh partisi game XDVDFS:

- **228 file, 6.643.726.595 byte (6,64 GB)**
- `default.xex`, `data/`, `videos/`, `$SystemUpdate/`

Ekstraksi:

```bash
python3 tools/extract_xdvdfs.py \
  --iso /home/agoy/xbox360/ISO/Alan_Wake.iso \
  --out-dir dump
```

## Workaround plugin Xenos

Saat dijalankan lewat `ld-linux` (karena butuh glibc 2.41), `GetExecutableFolder()`
mengembalikan folder **loader** (`toolchain/sysroot/usr/lib/x86_64-linux-gnu`),
bukan folder binary. ReXGlue mencari `librexgpu-xenosd.so` di sana.

Solusi: symlink plugin ke folder loader:

```bash
ln -sf "$SDK/lib/librexgpu-xenosd.so" \
  "$SYSROOT/usr/lib/x86_64-linux-gnu/librexgpu-xenosd.so"
```

(Rilis: `librexgpu-xenos.so`; RelWithDebInfo: `librexgpu-xenosrd.so`.)

## Boot pertama

Log debug menunjukkan:

- SDL video driver: **x11**
- Vulkan: **Intel(R) Graphics (ADL GT2)**, driver Mesa
- Swapchain 1600×900 / 1920×1200
- **47.413 recompiled functions** terdaftar (0 duplicate, 0 rejected)
- XEX `game:\default.xex` termuat
- Import dipatch: `xboxkrnl` 162, `xam` 68
- Thread game/loader/streamer/XMA/GPU berjalan
- **267 frame GPU PRESENT** (1280×720) sebelum fatal
- XMA audio aktif (banyak `Write to unknown register (0601)`, belum fatal)

## Fatal pertama dan iterasi

| # | Alamat | Jenis | Status |
|---|---|---|---|
| 1 | `0x8294FE78` | awal fungsi tanpa `.pdata` | ditambahkan manual |
| 2 | `0x826C4188` | awal fungsi tanpa `.pdata` (setelah `bctr`) | ditambahkan manual |
| 3 | `0x826BF148` | thunk `addi r3,-4; b ...` | ditambahkan manual (loop) |
| 4 | `0x82751420` | awal fungsi menu, tanpa `.pdata` | ditambahkan manual |
| 5 | `0x82837080`..`0x828370E0` | 5 thunk tabel (step `0x18`) | ditambahkan batch |

Pesan runtime:

```
[FATAL] Call to invalid or unregistered function at guest address 0x...
```

Ini normal untuk bring-up: fungsi leaf/thunk yang hanya dipanggil lewat
pointer/vtable tidak ditemukan oleh analisis statis. Solusinya menambahkan
`"0xADDR" = { }` di `aw_analysis.toml`, codegen ulang, rebuild.

## Main menu tercapai

Setelah `0x82751420` ditambahkan, game boot ke **main menu** tanpa fatal:

- `Continue Game`, `New Game` (selected), `Episodes`, `Downloadable Content`,
  `Options`, `Extras`
- Lighthouse + light beam animasi, logo Alan Wake
- Screenshot: `reports/menu_pc.png` (gitignored)

## Input: keyboard tidak sampai, virtual pad berhasil

Keyboard MnK (`X,Return` = Start) tidak diterima game (fokus XWayland / event
tidak sampai). Solusi yang bekerja: **virtual Xbox 360 gamepad via uinput**.

```bash
uv run --with evdev python tools/vpad.py &
echo start > /tmp/opencode/pad.fifo   # tombol Start
```

`tools/vpad.py` membuat device:

```
Microsoft X-Box 360 pad
vendor 0x045e product 0x028e
```

dan menerima perintah `start`, `a`, `b`, `x`, `y` lewat FIFO
`/tmp/opencode/pad.fifo`. Setelah Start dikirim, game masuk ke main menu.

## New Game → intro tercapai

Urutan yang berhasil:

```
Title (Start) -> Main Menu (A) -> Difficulty Normal (A)
             -> Brightness (A) -> "A REMEDY GAME" -> intro cutscene
```

Screenshot intro: `reports/intro_pc.png` (gitignored).

Setelah intro, **GPU Intel hang**:

```
Vulkan Error: GPU hung on one of our command buffers
VK_ERROR_DEVICE_LOST
FATAL ERROR: Graphics device lost
```

Ini bukan `Unregistered function`; game logic sudah berjalan. Kemungkinan
driver Intel/Mesa + emulasi Xenos, bukan codegen. Target Android memakai
Adreno/Turnip, jadi perlu diuji terpisah.

## Percobaan workaround GPU: lavapipe

Mencoba **lavapipe/llvmpipe** (`VK_ICD_FILENAMES=lvp_icd.x86_64.json`):

- Vulkan/pipeline/swapchain berhasil dibuat (204 pipeline).
- Setelah 2+ menit window tetap **hitam**, proses ~306% CPU.
- Tidak ada frame yang terlihat; tidak praktis untuk bring-up.

Kesimpulan: lavapipe bukan workaround yang berguna. Renderer Intel
bekerja untuk menu + intro, tetapi hang `VK_ERROR_DEVICE_LOST` setelah intro.
Target Android (Adreno/Turnip) tetap jalur utama.

## File yang belum ditemukan

- `d:\data\shaders` (game mencari build/dev shader path; retail mungkin memakai
  jalur lain)
- `devkit:\AlanWake\...` dan `devkit:\AWDVDCache` (path devkit; bukan fatal)
- `d:\dlc_info.xml` (DLC; bukan fatal)

## Berikutnya

1. Lanjutkan loop bring-up sampai tidak ada fatal / mencapai menu.
2. Ambil screenshot untuk verifikasi visual.
3. Setelah PC stabil, pindah ke Android ARM64.
