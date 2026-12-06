# 03 — PC build (ReXGlue 0.10.0)

## Environment

Host Debian 12 tidak punya compiler yang cocok untuk header ReXGlue
(butuh libstdc++ 14 / C++23). Build PC dilakukan di container **Debian trixie**:

- **Clang 19.1.7** (GCC 14.2 dipakai untuk uji awal, tetapi gagal di link)
- CMake 3.31.6
- Ninja
- ReXGlue SDK 0.10.0 (`toolchain/rexglue010/linux-amd64`)

**Catatan:** GCC 14 bisa mengompilasi TU, tetapi macro `DEFINE_REX_FUNC`
memakai `__attribute__((alias))` yang tidak menghasilkan weak alias `sub_*`
di GCC; link berakhir dengan ribuan undefined `sub_*`. Clang menghasilkan
`W sub_*` dengan benar, jadi Clang yang dipakai.

Container persisten:

```bash
docker run -d --name awbuild \
  -v /home/agoy/xbox360/awrecomp:/work -w /work debian:trixie sleep infinity
```

## Configure

```bash
docker exec awbuild bash -lc '
  cd /work
  cmake -S . -B build/pc-clang -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_PREFIX_PATH=/work/toolchain/rexglue010/linux-amd64 \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
'
```

## Build

```bash
docker exec awbuild bash -lc '
  cd /work
  ninja -C build/pc-clang -j3 > logs/clang-build.log 2>&1
'
```

Satu TU sudah diverifikasi lebih dulu dengan Clang (weak alias `sub_*` ada):

```
awrecomp_recomp.0.cpp.o  -> 1.1 MB, EXIT=0
nm -> W sub_821E0000, T __imp__sub_821E0000
```

## Run (host)

Executable dibangun di container (glibc 2.41/libstdc++ 14), jadi jalankan
dengan loader sysroot lokal:

```bash
SYSROOT=/home/agoy/xbox360/awrecomp/toolchain/sysroot
SDK=/home/agoy/xbox360/awrecomp/toolchain/rexglue010/linux-amd64
$SYSROOT/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 \
  --library-path "$SYSROOT/usr/lib/x86_64-linux-gnu:$SDK/lib" \
  build/pc-clang/awrecomp \
  --game_data_root=/home/agoy/xbox360/awrecomp/dump \
  --gpu_plugin=xenos
```

Atau lewat `tools/run_pc.sh`.

Host punya Vulkan (Intel Alder Lake + lavapipe) dan Wayland; ReXGlue memakai
SDL3 window + plugin `xenos`.

**Plugin Xenos:** karena dijalankan lewat loader sysroot, `GetExecutableFolder()`
mengembalikan folder loader. Symlink `librexgpu-xenosd.so` ke
`sysroot/usr/lib/x86_64-linux-gnu/` (lihat `docs/04-first-boot.md`).

## Target

Boot ke logo/menu, catat crash pertama. Jangan kejar FPS dulu; ini PC
bring-up untuk memvalidasi codegen + runtime.
