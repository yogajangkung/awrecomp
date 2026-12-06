# 01 — XEX / PE Alan Wake (langkah 1)

## Sumber

- ISO: `/home/agoy/xbox360/iso/Alan_Wake.iso`
- Ukuran ISO: 7.838.695.424 byte
- Filesystem: Xbox 360 XGD (UDF video partition + XDVDFS game partition)
- XDVDFS volume magic `MICROSOFT*XBOX*MEDIA` ditemukan di file offset `0xFDA0000`
- Partisi game: `0xFD90000` (volume descriptor di `partition + 0x10000`)
- Root directory XDVDFS: sector `157.490`, size `2048`
- File: `default.xex`, sector `1.776.762`, size `14.692.352`, offset `0xE8BCD000`

`7z` hanya melihat partisi video / `$SystemUpdate`; ekstraksi memakai pembacaan
XDVDFS langsung (`tools/extract_xdvdfs.py`).

## XEX identity

| Field | Nilai |
|---|---|
| Magic | `XEX2` |
| Module flags | `0x00000001` |
| Header size | `0x3000` |
| File size | `14.692.352` byte |
| SHA-256 | `436b9b3d86743a6dd369242d0ead46582425f0d3235c44e679a3751aa81e7f08` |
| Title ID | `4D530805` (Alan Wake) |
| Media ID | `54E34DF4` |
| Version / base version | `0x00000001` / `0x00000001` |
| Region | `all regions` |
| Load address | `0x82000000` |
| Entry point | `0x82737008` |
| Image size | `0x1120000` (17.956.864 byte) |
| Encryption | `NORMAL` (retail AES-128-CBC) |
| Compression | `BASIC` (block copy + zero-fill) |
| Import libraries | `xboxkrnl.exe` (312) + `xam.xex` (136) = 448 |
| Import table | size `0x774`, string table `0x18` |

## PE hasil decrypt/decompress

Tool: `tools/xex_to_pe.py` (retail key + AES-CBC + BASIC decompressor).

- Output: `dump/default.pe`
- Size: `17.956.864` byte (`0x1120000`)
- SHA-256: `328336bace0a06c9e3b586e8f38736bd45ec64abd189da0f85f02305599a3c6a`
- `file`: `PE32 executable (XBOX) PowerPC (big-endian)`
- 13 sections; yang penting:

| Section | VA | VSize | Raw |
|---|---|---:|---:|
| `.rdata` | `0x00000400` | `0x185584` | `0x185600` |
| `.pdata` | `0x00185A00` | `0x49218` | `0x49400` |
| `.text` | `0x001E0000` | `0xA027B4` | `0xA02800` |
| `.data` | `0x00C04600` | `0x45DA90` | `0x14D800` |
| `.tls` | `0x01066200` | `0x11` | `0x200` |
| `.idata` | `0x01070000` | `0x40E` | `0x600` |
| `.reloc` | `0x01080200` | `0x10D5F0` | `0x10D600` |

`.text` berada di VA `0x821E0000` .. `0x82BE27B4` (relatif ke base `0x82000000`),
jadi entry `0x82737008` valid di dalam `.text`.

## Fungsi dari `.pdata`

`.pdata` berisi 37.443 entri `IMAGE_CE_RUNTIME_FUNCTION` (8 byte, big-endian).
Setelah filter alamat di dalam `.text` dan `FunctionLength > 0`:

- **37.335 fungsi** unik dengan stack frame;
- ukuran fungsi: min `12` byte, median `120` byte, max `46.648` byte;
- ini baru fungsi yang punya `.pdata`; fungsi tanpa frame / target `BL` akan
  menambah jumlahnya saat codegen.

Rumus `FunctionLength` (mengikuti `XenonUtils/xbox.h`):
`FunctionLength = ((Data >> 8) & 0x3FFFFF) * 4`.

Entry `0x82737008` berada tepat di awal sebuah fungsi `.pdata`
(`0x82737008`, size `0x1B8`). Disassembly awal (Capstone PPC big-endian,
mapping flat image `offset = VA - 0x82000000`):

```
82737008: 7d8802a6  mflr    r12
8273700c: 4bfe547d  bl      0x8271c488
82737010: 3be1fe10  addi    r31, r1, -0x1f0
82737014: 9421fe10  stwu    r1, -0x1f0(r1)
82737018: 60000000  nop
8273701c: 7d084378  mr      r8, r8
82737020: 7d084378  mr      r8, r8
82737024: 3d208306  lis     r9, -0x7cfa
82737028: 3d008306  lis     r8, -0x7cfa
8273702c: 3960ffff  li      r11, -1
82737030: 3940ffff  li      r10, -1
82737034: 91692068  stw     r11, 0x2068(r9)
```

**Penting:** `default.pe` adalah **flat image**. Offset file = `VA - 0x82000000`.
`PointerToRawData` di section header **bukan** offset flat untuk `.text`
(`0x1D1800` vs flat `0x1E0000`, selisih `0xE800`). Untuk `.pdata` kebetulan
sama karena VA-nya `0x185A00`.

## Import

Dari XEX import table:

| Library | Jumlah |
|---|---:|
| `xboxkrnl.exe` | 312 |
| `xam.xex` | 136 |
| **Total** | **448** |

Import table size `0x774`, string table `0x18`, 2 library.
Pemetaan ordinal→nama final akan dihasilkan toolchain (ReXGlue/XenonRecomp);
angka di atas berasal dari ukuran library (`(size - 0x28) / 4`).

## Verifikasi

```bash
# XEX
file dump/default.xex
xxd -l 4 dump/default.xex          # XEX2
sha256sum dump/default.xex

# PE
file dump/default.pe
sha256sum dump/default.pe
```

Hasil ekstraksi ulang lewat `tools/extract_xdvdfs.py` identik byte-for-byte
dengan `dump/default.xex` (SHA-256 sama).

## Catatan

- `dump/` berisi kode game dan **tidak boleh** masuk git.
- Import ordinal/nama detail akan dihasilkan oleh ReXGlue/XenonRecomp pada
  langkah codegen; hitungan 312/136 berasal dari ukuran import library XEX
  (`(size - 0x28) / 4`), bukan tebakan.
- Langkah berikutnya: konfigurasi codegen, CRT/switch tables, dan PC bring-up.
