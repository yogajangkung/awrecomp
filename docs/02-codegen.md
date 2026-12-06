# 02 — Codegen ReXGlue (langkah 2)

## Toolchain

- **ReXGlue 0.10.0** (Linux amd64 release, disediakan pengguna).
- Host Debian 12 punya glibc 2.36; ReXGlue butuh `GLIBCXX_3.4.32`.
  Solusi: **sysroot lokal** di `toolchain/sysroot` (glibc 2.41 + libstdc++ 14.2
  dari Debian trixie), dijalankan lewat loader baru. **glibc sistem tidak diubah.**
- Wrapper: `tools/rexglue.sh`.

```bash
tools/rexglue.sh --version   # 0.10.0
```

## Manifest

`awrecomp_manifest.toml`:

```toml
[project]
name = "awrecomp"
sdk_version = "0.10.0"
game_root = "dump"

[entrypoint]
file_path = "dump/default.xex"
out_directory_path = "generated/default"
includes = ["aw_analysis.toml"]
```

`aw_analysis.toml` menyimpan opsi bring-up (semua register tetap di context)
dan manual function entry.

## Hasil analisis

ReXGlue menjalankan fase:

```
Register -> Scan -> Discover -> GapFill -> Merge -> Validate -> Write
```

- **1 error awal:** branch `0x826BB944 -> 0x826BB938` target-nya tidak dimiliki
  fungsi mana pun.
- Solusi: tambah `"0x826BB938" = { }` di `aw_analysis.toml`.
- Run kedua: **sukses**, `done default.xex (36.0s)`.

## Output codegen

| Item | Nilai |
|---|---|
| Recomp TU | **167** `awrecomp_recomp.*.cpp` |
| Total file | **344** |
| Ukuran output | **177 MB** |
| Fungsi `sub_*` | **46.958** |
| Simbol CRT/thunk | **455** |
| Total mapping | **47.413** |
| Switch table | **384** |
| Code base | `0x821E0000` |
| Code size | `0xA129A8` |
| Image base | `0x82000000` |
| Image size | `0x1120000` |
| Entry | `0x82737008` (`xstart`, file `awrecomp_recomp.139.cpp`) |
| `REX_UNIMPLEMENTED` call site | **0** (hanya definisi macro) |

Output ada di `generated/default/` dan **gitignored** karena berisi kode turunan game.

## CRT save/restore tables

ReXGlue mendeteksi otomatis dan memverifikasi bentuk fall-through:

| Simbol | Alamat |
|---|---|
| `__savegprlr_14` | `0x8271C450` |
| `__restgprlr_14` | `0x8271C4A0` |
| `__savefpr_14` | `0x8271CAD0` |
| `__restfpr_14` | `0x8271CB1C` |
| `__savevmx_14` | `0x8271D9C0` |
| `__restvmx_14` | `0x8271DC58` |
| `__savevmx_64` | `0x8271DA54` |
| `__restvmx_64` | `0x8271DCEC` |

Verifikasi disassembly (Capstone PPC big-endian):

```
8271C450: f9c1ff68  std r14, -0x98(r1)
8271C4A0: e9c1ff68  ld  r14, -0x98(r1)
8271CAD0: d9ccff70  stfd f14, -0x90(r12)
8271CB1C: c9ccff70  lfd  f14, -0x90(r12)
```

## Entry `xstart`

`0x82737008` di `awrecomp_recomp.139.cpp`:

```
82737008: 7d8802a6  mflr r12
8273700c: 4bfe547d  bl   0x8271c488   ; __savegprlr_28
82737010: 3be1fe10  addi r31, r1, -0x1f0
82737014: 9421fe10  stwu r1, -0x1f0(r1)
```

## Catatan penting: flat image

`dump/default.pe` adalah **flat image**. Offset file = `VA - 0x82000000`.
`PointerToRawData` di section header **bukan** offset flat untuk `.text`
(selisih `0xE800`); `.pdata` kebetulan sama karena VA-nya `0x185A00`.
Kesalahan mapping ini sempat membuat CRT/entry terlihat bergeser; sudah
dikoreksi.

## Berikutnya

1. Build PC (Windows/Linux) dengan Clang 18+ dan ReXGlue SDK.
2. Boot ke logo/menu; catat crash pertama.
3. Setelah PC stabil, build Android ARM64.
