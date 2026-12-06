#!/usr/bin/env bash
# ReXGlue 0.10.0 wrapper. The SDK bin/rexglue is a portable script that
# selects the local glibc/libstdc++ sysroot; execute it directly.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REX="$ROOT/toolchain/rexglue010/linux-amd64/bin/rexglue"
exec "$REX" "$@"
