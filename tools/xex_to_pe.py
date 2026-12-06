#!/usr/bin/env python3
"""Decrypt/decompress an Xbox 360 XEX2 into a PE image (no external tools).

Supports the retail NORMAL encryption used by Alan Wake and BASIC compression.
This is a small, auditable reimplementation of the header parsing used by
XenonRecomp's XenonUtils/xex.cpp; it is not a game-data redistribution tool.

  python3 tools/xex_to_pe.py --xex dump/default.xex --out dump/default.pe
"""
import argparse
import hashlib
import struct

# From XenonRecomp/XenonUtils/xex.h (retail XEX key; public constant in the tool).
RETAIL_KEY = bytes([0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                    0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91])
BLANK_IV = bytes(16)

OPT_FILE_FORMAT = 0x000003FF
OPT_ENTRY = 0x00010100
OPT_BASE = 0x00010201
OPT_IMPORTS = 0x000103FF


def be32(d, o):
    return struct.unpack_from(">I", d, o)[0]


def parse_opts(d):
    header_size, sec_off, count = be32(d, 8), be32(d, 16), be32(d, 20)
    opts = {}
    for i in range(count):
        k, v = struct.unpack_from(">II", d, 0x18 + i * 8)
        opts[k] = v
    return header_size, sec_off, opts


def aes_cbc_decrypt(key, data):
    # pycryptodome is available on this host; use it for a block-exact CBC decrypt.
    from Crypto.Cipher import AES
    if len(data) % 16:
        data = data + bytes(16 - (len(data) % 16))
    return AES.new(key, AES.MODE_CBC, BLANK_IV).decrypt(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--xex", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    d = open(args.xex, "rb").read()
    if d[:4] != b"XEX2":
        raise SystemExit("not a XEX2 file")
    header_size, sec_off, opts = parse_opts(d)
    image_size = be32(d, sec_off + 4)
    load = be32(d, sec_off + 8 + 0x100 + 8)
    base = opts.get(OPT_BASE, load)
    entry = opts.get(OPT_ENTRY, 0)

    ff = opts[OPT_FILE_FORMAT]
    info_size = be32(d, ff)
    encryption, compression = struct.unpack_from(">HH", d, ff + 4)
    print(f"header=0x{header_size:X} security=0x{sec_off:X} image=0x{image_size:X} "
          f"base=0x{base:X} entry=0x{entry:X} encryption={encryption} compression={compression}")

    # The session key is encrypted with the retail key; the image is encrypted with it.
    key_off = sec_off + 8 + 0x100 + 12 + 0x14 + 4 + 0x14 + 0x10
    enc_key = d[key_off:key_off + 16]
    session_key = aes_cbc_decrypt(RETAIL_KEY, enc_key)
    src = d[header_size:]
    if encryption == 1:
        src = aes_cbc_decrypt(session_key, src)
    elif encryption != 0:
        raise SystemExit(f"unsupported encryption {encryption}")

    if compression == 0:
        image = src[:image_size]
    elif compression == 1:
        blocks = []
        n = info_size // 8 - 1
        for i in range(n):
            data_size, zero_size = struct.unpack_from(">II", d, ff + 8 + i * 8)
            blocks.append((data_size, zero_size))
        out = bytearray()
        pos = 0
        for data_size, zero_size in blocks:
            out += src[pos:pos + data_size]
            pos += data_size
            out += b"\x00" * zero_size
        image = bytes(out[:image_size])
        print(f"basic blocks={len(blocks)} decompressed={len(out)}")
    else:
        raise SystemExit(f"unsupported compression {compression}")

    if image[:2] != b"MZ":
        raise SystemExit("decrypted image is not a PE (MZ missing)")
    open(args.out, "wb").write(image)
    print(f"wrote {args.out} bytes={len(image)} sha256={hashlib.sha256(image).hexdigest()}")

    # PE header summary.
    e_lfanew = struct.unpack_from("<I", image, 0x3C)[0]
    assert image[e_lfanew:e_lfanew + 4] == b"PE\0\0"
    nsec = struct.unpack_from("<H", image, e_lfanew + 6)[0]
    opt_size = struct.unpack_from("<H", image, e_lfanew + 20)[0]
    pe_opt = e_lfanew + 24
    pe_entry = struct.unpack_from("<I", image, pe_opt + 16)[0]
    pe_base = struct.unpack_from("<I", image, pe_opt + 28)[0]
    print(f"PE entry=0x{pe_base + pe_entry:X} image_base=0x{pe_base:X} sections={nsec}")
    sh = pe_opt + opt_size
    for i in range(nsec):
        name = image[sh:sh + 8].rstrip(b"\0").decode("latin1")
        vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", image, sh + 8)
        print(f"  {name:8} va=0x{va:08X} vsize=0x{vsize:X} raw=0x{rawsize:X} @0x{rawptr:X}")
        sh += 40


if __name__ == "__main__":
    main()
