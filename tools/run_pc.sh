#!/usr/bin/env bash
# Run the PC build with the local glibc/libstdc++ sysroot.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SYSROOT="$ROOT/toolchain/sysroot"
SDK="$ROOT/toolchain/rexglue010/linux-amd64"
LD="$SYSROOT/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"
BIN="${AWRECOMP_BIN:-$ROOT/build/pc-clang/awrecomp}"
GAME="${1:-$ROOT/dump}"
shift || true
exec "$LD" --library-path "$SDK/lib:$SYSROOT/usr/lib/x86_64-linux-gnu" \
  "$BIN" --game_data_root="$GAME" --gpu_plugin=xenos "$@"
