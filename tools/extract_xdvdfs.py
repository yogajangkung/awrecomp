#!/usr/bin/env python3
"""Extract default.xex from an Xbox 360 XGD ISO by reading XDVDFS directly.

No external tools; works on the game partition even when 7z only sees the
video/system-update partition. Usage:

  python3 tools/extract_xdvdfs.py --iso Alan_Wake.iso --out dump/default.xex
  python3 tools/extract_xdvdfs.py --iso Alan_Wake.iso --list
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"


def find_partition(f, size):
    """Return the game-partition offset from the XDVDFS volume magic."""
    chunk = 16 * 1024 * 1024
    overlap = len(MAGIC) - 1
    pos = 0
    tail = b""
    while pos < size:
        f.seek(pos)
        data = f.read(chunk)
        if not data:
            break
        blob = tail + data
        hit = blob.find(MAGIC)
        if hit >= 0:
            magic_off = pos - len(tail) + hit
            return magic_off - 0x10000
        tail = blob[-overlap:]
        pos += len(data)
    raise SystemExit("XDVDFS volume magic not found")


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def read_dirent(f, table_off, rel):
    off = table_off + rel * 4
    f.seek(off)
    b = f.read(0xE)
    if len(b) < 0xE or b == b"\xff" * 0xE or b == b"\x00" * 0xE:
        return None
    nlen = b[13]
    f.seek(off + 0xE)
    name = f.read(nlen).decode("cp1252", "replace")
    return {
        "left": u16(b, 0),
        "right": u16(b, 2),
        "sector": u32(b, 4),
        "size": u32(b, 8),
        "attr": b[12],
        "name": name,
    }


def walk(f, table_off, rel, out, depth=0, seen=None):
    if seen is None:
        seen = set()
    if rel in seen or depth > 64:
        return
    seen.add(rel)
    d = read_dirent(f, table_off, rel)
    if not d:
        return
    out.append(d)
    if d["left"]:
        walk(f, table_off, d["left"], out, depth + 1, seen)
    if d["right"]:
        walk(f, table_off, d["right"], out, depth + 1, seen)


def extract_file(f, src, size, dst):
    """Copy one XDVDFS file in chunks, skipping an already-correct file."""
    if dst.exists() and dst.stat().st_size == size:
        return 0
    dst.parent.mkdir(parents=True, exist_ok=True)
    f.seek(src)
    left = size
    with open(dst, "wb") as o:
        while left:
            b = f.read(min(1 << 20, left))
            if not b:
                raise SystemExit(f"short read: {dst}")
            o.write(b)
            left -= len(b)
    return size


def unpack_tree(f, partition, table_off, out_dir, depth=0, stats=None):
    """Extract a directory table recursively; returns (files, bytes)."""
    if stats is None:
        stats = [0, 0]
    if depth > 16:
        return stats
    entries = []
    walk(f, table_off, 0, entries)
    for d in entries:
        name = d["name"]
        if name in (".", "..") or "\x00" in name:
            continue
        safe = name.replace("\\", "/").strip("/")
        if not safe or ".." in safe.split("/"):
            continue
        dst = Path(out_dir) / safe
        if d["attr"] & 0x10:
            dst.mkdir(parents=True, exist_ok=True)
            unpack_tree(f, partition, partition + d["sector"] * SECTOR, dst, depth + 1, stats)
        else:
            n = extract_file(f, partition + d["sector"] * SECTOR, d["size"], dst)
            if n:
                stats[0] += 1
                stats[1] += n
                if stats[0] % 50 == 0:
                    print(f"extracted {stats[0]} files, {stats[1]/1e9:.2f} GB")
    return stats


def list_tree(f, partition, table_off, prefix="", depth=0):
    """Print a directory table; directories recurse by their data region."""
    if depth > 12:
        return
    entries = []
    walk(f, table_off, 0, entries)
    for d in entries:
        is_dir = bool(d["attr"] & 0x10)
        print(f"{'DIR ' if is_dir else 'FILE'} {d['sector']:>10} {d['size']:>10} {prefix}{d['name']}")
        if is_dir:
            list_tree(f, partition, partition + d["sector"] * SECTOR,
                      prefix + d["name"] + "/", depth + 1)


def parse_xex_header(data):
    if data[:4] != b"XEX2":
        raise SystemExit("not a XEX2 file")
    _, _, header_size, _, security_off, count = struct.unpack_from(">6I", data, 0)
    opts = {}
    for i in range(count):
        k, v = struct.unpack_from(">II", data, 0x18 + i * 8)
        opts[k] = v
    base = opts.get(0x10201)
    entry = opts.get(0x10100)
    img_size = struct.unpack_from(">I", data, security_off + 4)[0] if security_off else 0
    return base, entry, img_size


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso", required=True)
    ap.add_argument("--out", default="default.xex")
    ap.add_argument("--name", default="default.xex")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--out-dir", help="extract the whole XDVDFS tree into this directory")
    args = ap.parse_args()

    with open(args.iso, "rb") as f:
        f.seek(0, 2)
        size = f.tell()
        partition = find_partition(f, size)
        print(f"partition=0x{partition:X}")
        f.seek(partition + 32 * SECTOR)
        vd = f.read(0x800)
        if vd[:0x14] != MAGIC:
            raise SystemExit("invalid XDVDFS volume descriptor")
        root_sector = u32(vd, 0x14)
        root_off = partition + root_sector * SECTOR

        if args.list:
            list_tree(f, partition, root_off)
            return

        if args.out_dir:
            print(f"unpacking tree to {args.out_dir}")
            stats = unpack_tree(f, partition, root_off, args.out_dir)
            print(f"done: {stats[0]} files, {stats[1]} bytes")
            return

        entries = []
        walk(f, root_off, 0, entries)
        target = next((d for d in entries if d["name"].lower() == args.name.lower()), None)
        if target is None:
            raise SystemExit(f"{args.name} not found")
        src = partition + target["sector"] * SECTOR
        print(f"file={target['name']} sector={target['sector']} size={target['size']} offset=0x{src:X}")
        f.seek(src)
        h = hashlib.sha256()
        with open(args.out, "wb") as o:
            left = target["size"]
            first = b""
            while left:
                b = f.read(min(1 << 20, left))
                if not b:
                    raise SystemExit("short read")
                if not first:
                    first = b[:0x3000]
                o.write(b)
                h.update(b)
                left -= len(b)
        base, entry, img_size = parse_xex_header(first)
        print(f"sha256={h.hexdigest()}")
        print(f"base=0x{base:X} entry=0x{entry:X} image=0x{img_size:X}")


if __name__ == "__main__":
    main()
