// aw-nr: the terrain tessellation thread ("RMD - Tessellation") in native C++.
//
// Each function here replaces the recompiled one of the same name (strong definition beats the
// generated weak one) and keeps its guest-visible effects: the guest memory it writes and r3.
// Float operations follow the recompiled code exactly: VMX multiply-adds are a multiply then an
// add, scalar fmadds is a double fma rounded to float, so results match bit for bit.
//
// debug.awnr.tess: unset = native, "0" = recompiled code, "diff" = run both on every call, keep
// the recompiled result and log any difference ([AWNR-TESS]).
#include "awrecomp_pch.h"
#include "awrecomp_funcs.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <unordered_map>
#include <vector>

#pragma clang fp contract(off)

namespace {

enum class Mode { kOff, kNative, kDiff };

Mode GetMode() {
  static const Mode mode = [] {
    char value[PROP_VALUE_MAX] = {};
    __system_property_get("debug.awnr.tess", value);
    if (value[0] == '0') return Mode::kOff;
    if (std::strcmp(value, "diff") == 0) return Mode::kDiff;
    return Mode::kNative;
  }();
  return mode;
}

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  __android_log_vprint(ANDROID_LOG_INFO, "AWNR-TESS", fmt, args);
  va_end(args);
}

// --- guest memory -----------------------------------------------------------------------------

inline float LF(uint8_t* base, uint32_t a) {
  const uint32_t v = REX_LOAD_U32(a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

inline void SF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  REX_STORE_U32(a, v);
}

inline int32_t LS16(uint8_t* base, uint32_t a) { return int16_t(REX_LOAD_U16(a)); }

// --- VMX / FPU semantics as the recompiled code has them ----------------------------------------

// Scalar fmadds: fma in double, rounded to float.
inline float FMAdds(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

// vupkd3d128 (16-bit) of a short, then vnmsubfp with c (-128.0039) and 3c: s / 32767.
inline float UnpackShortN(int32_t s, float c, float c3) {
  const uint32_t bits = 0x40400000u + uint32_t(s);
  float u;
  std::memcpy(&u, &bits, 4);
  const float m = u * c;
  return -(m - c3);
}

// vctuxs, then unsigned saturating packs down to a byte.
inline uint32_t SatU8(float x) {
  if (!(x >= 1.0f)) return 0;  // NaN, negative, below 1
  if (x >= 255.0f) return 255;
  return uint32_t(int32_t(x));
}

// vctsxs, then signed saturating pack to 16 bits.
inline uint32_t SatS16(float x) {
  if (x != x) return 0;
  if (x >= 32767.0f) return 0x7FFF;
  if (x <= -32768.0f) return 0x8000;
  return uint32_t(int32_t(x)) & 0xFFFF;
}

// --- diff -------------------------------------------------------------------------------------

struct Region {
  uint32_t addr;
  uint32_t size;
};

struct DiffStats {
  const char* name;
  std::atomic<uint64_t> calls{0};
  std::atomic<uint64_t> bad{0};
  std::atomic<uint32_t> logged{0};
};

// Runs the native version on a copy of the context, then the recompiled one on the real context
// from the same memory, and compares the regions the function may write plus r3. The game keeps
// the recompiled result.
template <typename Native>
void RunAndCompare(PPCContext& ctx, uint8_t* base, DiffStats& stats,
                   void (*imp)(PPCContext&, uint8_t*), const std::vector<Region>& regions,
                   Native&& native) {
  std::vector<uint8_t> before, after_native;
  for (const Region& r : regions) {
    const uint8_t* p = REX_RAW_ADDR(r.addr);
    before.insert(before.end(), p, p + r.size);
  }
  PPCContext native_ctx = ctx;
  native(native_ctx, base);
  const uint64_t native_r3 = native_ctx.r3.u64;
  size_t off = 0;
  for (const Region& r : regions) {
    uint8_t* p = REX_RAW_ADDR(r.addr);
    after_native.insert(after_native.end(), p, p + r.size);
    std::memcpy(p, before.data() + off, r.size);
    off += r.size;
  }
  imp(ctx, base);
  const uint64_t calls = stats.calls.fetch_add(1) + 1;
  bool same = uint32_t(native_r3) == ctx.r3.u32;
  off = 0;
  for (const Region& r : regions) {
    const uint8_t* p = REX_RAW_ADDR(r.addr);
    if (std::memcmp(p, after_native.data() + off, r.size) != 0) {
      same = false;
      if (stats.logged.load() < 24) {
        for (uint32_t i = 0; i + 4 <= r.size; i += 4) {
          uint32_t g, n;
          std::memcpy(&g, p + i, 4);
          std::memcpy(&n, after_native.data() + off + i, 4);
          if (g != n) {
            Log("[AWNR-TESS] %s: %08X+%u recomp %08X native %08X", stats.name, r.addr, i,
                __builtin_bswap32(g), __builtin_bswap32(n));
            break;
          }
        }
      }
    }
    off += r.size;
  }
  if (!same) {
    if (stats.logged.fetch_add(1) < 24 && uint32_t(native_r3) != ctx.r3.u32) {
      Log("[AWNR-TESS] %s: r3 recomp %08X native %08X", stats.name, ctx.r3.u32,
          uint32_t(native_r3));
    }
    stats.bad.fetch_add(1);
  }
  if ((calls & 0x3FFFF) == 0) {
    Log("[AWNR-TESS] %s: %llu calls, %llu differ", stats.name, (unsigned long long)calls,
        (unsigned long long)stats.bad.load());
  }
}

// --- sub_8254B088: vertices along one edge of a terrain patch ----------------------------------
//
// r3 = tessellation output (+8 vertex buffer, +16 vertex count, +36 camera position),
// r4 = patch (+24 neighbour patches, 224 bytes each, +36 points, 24 bytes each: xyz, normal as
//      4 shorts, at +18 the 4th short is the height), r5 = patch descriptor (+4*i point index of
//      corner i, +16 corner count, +17 three alpha bytes, +20 per corner 4 texcoord pairs,
//      +84 per corner three packed vectors of 3 shorts, +172 neighbour index per edge, +204
//      height table), r6 = vertices per edge, r7 = edge, r8/r9 = optional control points.
// Writes steps - 2 vertices of 44 bytes after the current count (reversed when the edge runs
// the other way) and returns how many.

constexpr uint32_t kUnpackScale = 0x82117AD0;  // -128.0039 x4
constexpr uint32_t kColorScale = 0x821237A0;   // 127.5, 127.5, 127.5, 0
constexpr uint32_t kHeightSteps = 0x820DA350;  // 15.0
constexpr uint32_t kHeightScale = 0x820F5C2C;  // 1/2048
constexpr uint32_t kEdgeWeights = 0x8302E5A8;  // 4 floats per (steps, vertex), filled at run time

bool PointLess(uint8_t* base, uint32_t a, uint32_t b) {
  for (uint32_t k = 0; k < 2; ++k) {
    const float x = LF(base, a + 4 * k), y = LF(base, b + 4 * k);
    if (!(x >= y)) return true;
    if (x > y) return false;
  }
  return LF(base, a + 8) < LF(base, b + 8);
}

// Height table entry for the edge, 16 samples along it; 0 past the edges the table has.
int32_t EdgeHeight(uint8_t* base, uint32_t table, uint32_t corners, uint32_t edge, int32_t i) {
  if (corners == 3) {
    switch (edge) {
      case 0: return LS16(base, table + uint32_t(i) * 32);
      case 1: return LS16(base, table + uint32_t(i + 240) * 2);
      case 2: return LS16(base, table + uint32_t(15 - i) * 34);
      default: return 0;
    }
  }
  switch (edge) {
    case 0: return LS16(base, table + uint32_t(i) * 2);
    case 1: return LS16(base, table + uint32_t(i) * 32 + 30);
    case 2: return LS16(base, table + uint32_t(255 - i) * 2);
    case 3: return LS16(base, table + uint32_t(15 - i) * 32);
    default: return 0;
  }
}

struct B088Args {
  uint32_t out, patch, desc, steps_table, edge, pa, pb, sp;
};

B088Args B088Read(const PPCContext& ctx) {
  return {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
          ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r1.u32};
}

int32_t B088Count(uint8_t* base, const B088Args& a) {
  return int32_t(int8_t(REX_LOAD_U8(a.steps_table + a.edge))) - 2;
}

void B088Native(PPCContext& ctx, uint8_t* base) {
  const B088Args a = B088Read(ctx);
  const uint32_t corners = REX_LOAD_U8(a.desc + 16);
  const uint32_t e = a.edge;
  const uint32_t e1 = uint32_t(int32_t(e + 1) % int32_t(corners));
  const uint32_t points = REX_LOAD_U32(a.patch + 36);
  const bool swap = PointLess(base, points + REX_LOAD_U32(a.desc + 4 * e) * 24,
                              points + REX_LOAD_U32(a.desc + 4 * e1) * 24);
  uint32_t i0 = e, i1 = e1, pa = a.pa, pb = a.pb;
  if (swap) {
    i0 = e1;
    i1 = e;
    pa = a.pb;
    pb = a.pa;
  }
  REX_STORE_U32(a.sp + 68, pb);
  const int32_t cnt = B088Count(base, a);
  if (cnt < 1) {
    ctx.r3.u64 = 0;
    return;
  }
  const uint32_t p0 = points + REX_LOAD_U32(a.desc + 4 * i0) * 24;
  const uint32_t p1 = points + REX_LOAD_U32(a.desc + 4 * i1) * 24;
  uint32_t table = REX_LOAD_U32(a.desc + 204);
  const uint32_t neighbour = REX_LOAD_U16(a.desc + 2 * (e + 86));
  if (neighbour != 0xFFFF &&
      REX_LOAD_U32(REX_LOAD_U32(a.patch + 24) + neighbour * 224 + 204) == 0) {
    table = 0;
  }

  const float c = LF(base, kUnpackScale);
  const float c3 = c * 3.0f;
  float k[4];
  for (int l = 0; l < 4; ++l) k[l] = LF(base, kColorScale + 4 * l);
  float n0[4], n1[4], pos0[3], pos1[3], cam[3], alpha[3];
  for (int l = 0; l < 4; ++l) {
    n0[l] = UnpackShortN(LS16(base, p0 + 12 + 2 * l), c, c3);
    n1[l] = UnpackShortN(LS16(base, p1 + 12 + 2 * l), c, c3);
  }
  for (int l = 0; l < 3; ++l) {
    pos0[l] = LF(base, p0 + 4 * l);
    pos1[l] = LF(base, p1 + 4 * l);
    cam[l] = -LF(base, a.out + 36 + 4 * l);
    alpha[l] = float(REX_LOAD_U8(a.desc + 17 + l));
  }
  float ctl0[3] = {}, ctl1[3] = {};
  if (pa) {
    for (int l = 0; l < 3; ++l) {
      ctl0[l] = LF(base, pa + 4 * l);
      ctl1[l] = LF(base, pb + 4 * l);
    }
  }
  const float h0v = float(LS16(base, p0 + 18)), h1v = float(LS16(base, p1 + 18));
  const float divisor = float(cnt + 1);
  const float steps = LF(base, kHeightSteps);
  const float hscale = LF(base, kHeightScale);
  const uint32_t first = REX_LOAD_U32(a.out + 16);
  const uint32_t buffer = REX_LOAD_U32(a.out + 8);
  const uint32_t tc0 = a.desc + 20 + 16 * i0, tc1 = a.desc + 20 + 16 * i1;
  const uint32_t pk0 = a.desc + 84 + 18 * i0, pk1 = a.desc + 84 + 18 * i1;

  for (int32_t j = 0; j < cnt; ++j) {
    const float t = float(double(float(j + 1)) / double(divisor));
    const float s = 1.0f - t;
    const uint32_t index = swap ? first - uint32_t(j) + uint32_t(cnt) - 1 : first + uint32_t(j);
    const uint32_t v = buffer + index * 44;

    float pos[3];
    if (!pa) {
      for (int l = 0; l < 3; ++l) {
        float x = pos0[l] * s + cam[l];
        pos[l] = pos1[l] * t + x;
      }
    } else {
      const uint32_t w = kEdgeWeights + ((uint32_t(cnt) << 5) + uint32_t(j)) * 16;
      const float w0 = LF(base, w), w1 = LF(base, w + 4), w2 = LF(base, w + 8),
                  w3 = LF(base, w + 12);
      for (int l = 0; l < 3; ++l) {
        float x = w0 * ctl0[l] + cam[l];
        x = w1 * pos0[l] + x;
        x = w2 * pos1[l] + x;
        pos[l] = w3 * ctl1[l] + x;
      }
    }
    float nrm[4];
    for (int l = 0; l < 4; ++l) {
      float x = n0[l] * s;
      nrm[l] = n1[l] * t + x;
    }
    float height;
    if (table) {
      const float f = t * steps;
      const int32_t ti = int32_t(f);
      const float frac = f - float(ti);
      const int32_t ia = swap ? 15 - ti : ti;
      const int32_t ib = swap ? 15 - (ti + 1) : ti + 1;
      const int32_t ha = EdgeHeight(base, table, corners, e, ia);
      const int32_t hb = EdgeHeight(base, table, corners, e, ib);
      height = FMAdds(float(hb - ha), frac, float(ha)) * hscale;
    } else {
      height = FMAdds(h1v, t, h0v * s) * hscale;
    }

    float col[4];
    for (int l = 0; l < 4; ++l) {
      float x = nrm[l] * k[l];
      col[l] = x + k[l];
    }
    for (int l = 0; l < 3; ++l) {
      float x = nrm[l] * height;
      SF(base, v + 4 * l, x + pos[l]);
    }
    REX_STORE_U32(v + 12, (SatU8(col[3]) << 24) | (SatU8(col[0]) << 16) |
                              (SatU8(col[1]) << 8) | SatU8(col[2]));
    for (uint32_t q = 0; q < 4; ++q) {
      uint32_t word = 0;
      for (uint32_t l = 0; l < 2; ++l) {
        float x = float(LS16(base, tc0 + 4 * q + 2 * l)) * s;
        x = float(LS16(base, tc1 + 4 * q + 2 * l)) * t + x;
        word |= SatS16(x) << (16 - 16 * l);
      }
      REX_STORE_U32(v + 16 + 4 * q, word);
    }
    for (uint32_t q = 0; q < 3; ++q) {
      float x3[3];
      for (uint32_t l = 0; l < 3; ++l) {
        const float a0 = UnpackShortN(LS16(base, pk0 + 6 * q + 2 * l), c, c3);
        const float a1 = UnpackShortN(LS16(base, pk1 + 6 * q + 2 * l), c, c3);
        float x = a0 * s;
        x = a1 * t + x;
        float y = x * k[l];
        x3[l] = y + k[l];
      }
      REX_STORE_U32(v + 32 + 4 * q, (SatU8(alpha[q]) << 24) | (SatU8(x3[0]) << 16) |
                                        (SatU8(x3[1]) << 8) | SatU8(x3[2]));
    }
  }
  REX_STORE_U32(a.out + 16, first + uint32_t(cnt));
  ctx.r3.u64 = uint64_t(uint32_t(cnt));
}

DiffStats g_b088{"sub_8254B088"};

// --- sub_8252CF58 / sub_8252D148: patch tree walk and per-patch cull --------------------------
//
// sub_8252CF58(r3 = view, r4 = world holder, r5 = cell tree, r6 = node, r7 = lists, r8 = output)
// walks a cell tree: inner nodes add two 28-byte entries to lists+0 (count lists+8; child index,
// patch range in lists+20 before/after, 16 bytes of the child's bounds), leaves look the cell's
// patch tree up and run sub_8252D148 on it. sub_8252D148(r3 = view, r4 = camera block, r5 = cell,
// r6 = patch tree, r7 = node, r8 = lists, r9 = output) walks the patch tree the same way; at a
// leaf, every patch whose bounding sphere is within the tessellation radius of the camera is
// tessellated (sub_825466A0), gets a 24-byte record in lists+12 (count lists+20), and patches
// within the near radius also get their detail geometry (sub_8252D4C0).
//
// The functions are written against a memory policy: Real touches guest memory and calls the
// game; Replay (diff mode) works on an overlay and checks its calls against a recorded run.

constexpr float kTessRadius = 150.0f;            // the game's 250: aw-nr draws less tessellation
constexpr uint32_t kRadiusToSteps = 0x820F5EF4;  // 64.0

struct CallRecord {
  int kind;  // 0 = sub_825466A0, 1 = sub_8252D4C0
  uint32_t r[12];
  float f1;
  uint32_t count_before, count_after;  // output+20 around sub_825466A0
};

thread_local std::vector<CallRecord>* g_record = nullptr;
thread_local int g_in_recomp = 0;

// PPCContext keeps r3 first, so the GPRs are not one array: name them.
PPCRegister& Gpr(PPCContext& c, int i) {
  switch (i) {
    case 3: return c.r3;
    case 4: return c.r4;
    case 5: return c.r5;
    case 6: return c.r6;
    case 7: return c.r7;
    case 8: return c.r8;
    case 9: return c.r9;
    case 10: return c.r10;
    default: return c.r11;
  }
}

struct RealMem {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t L32(uint32_t a) { return REX_LOAD_U32(a); }
  uint32_t L16(uint32_t a) { return REX_LOAD_U16(a); }
  uint32_t L8(uint32_t a) { return REX_LOAD_U8(a); }
  float LFl(uint32_t a) { return LF(base, a); }
  void SFl(uint32_t a, float f) { SF(base, a, f); }
  void S32(uint32_t a, uint32_t v) { REX_STORE_U32(a, v); }
  void S16(uint32_t a, uint32_t v) { REX_STORE_U16(a, uint16_t(v)); }
  void Tessellate(uint32_t out, uint32_t world, uint32_t patch_index) {
    ctx.r3.u64 = out;
    ctx.r4.u64 = world;
    ctx.r5.u64 = patch_index;
    sub_825466A0(ctx, base);
  }
  void Detail(const uint32_t (&r)[12], float f1) {
    for (int i = 3; i <= 11; ++i) {
      Gpr(ctx, i).u64 = r[i];
    }
    ctx.f1.f64 = double(f1);
    sub_8252D4C0(ctx, base);
  }
};

struct ReplayMem {
  uint8_t* base;
  const std::vector<CallRecord>& calls;
  size_t next = 0;
  std::unordered_map<uint32_t, uint8_t> overlay;
  int errors = 0;
  char first_error[160] = {};

  void Error(const char* what, uint32_t x, uint32_t y) {
    if (!errors++) snprintf(first_error, sizeof(first_error), "%s %08X/%08X", what, x, y);
  }
  uint8_t L8(uint32_t a) {
    auto it = overlay.find(a);
    return it != overlay.end() ? it->second : REX_LOAD_U8(a);
  }
  uint32_t L32(uint32_t a) {
    return (uint32_t(L8(a)) << 24) | (uint32_t(L8(a + 1)) << 16) | (uint32_t(L8(a + 2)) << 8) |
           L8(a + 3);
  }
  uint32_t L16(uint32_t a) { return (uint32_t(L8(a)) << 8) | L8(a + 1); }
  float LFl(uint32_t a) {
    const uint32_t v = L32(a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
  }
  void S32(uint32_t a, uint32_t v) {
    for (int i = 0; i < 4; ++i) overlay[a + i] = uint8_t(v >> (24 - 8 * i));
  }
  void SFl(uint32_t a, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    S32(a, v);
  }
  void S16(uint32_t a, uint32_t v) {
    overlay[a] = uint8_t(v >> 8);
    overlay[a + 1] = uint8_t(v);
  }
  const CallRecord* Next(int kind) {
    if (next >= calls.size() || calls[next].kind != kind) {
      Error("call missing/kind", uint32_t(next), uint32_t(kind));
      return nullptr;
    }
    return &calls[next++];
  }
  void Tessellate(uint32_t out, uint32_t world, uint32_t patch_index) {
    const CallRecord* c = Next(0);
    if (!c) return;
    if (c->r[3] != out || c->r[4] != world || c->r[5] != patch_index) {
      Error("tess args", c->r[5], patch_index);
    }
    if (L32(out + 20) != c->count_before) Error("tess count", c->count_before, L32(out + 20));
    S32(out + 20, c->count_after);
  }
  void Detail(const uint32_t (&r)[12], float f1) {
    const CallRecord* c = Next(1);
    if (!c) return;
    for (int i = 3; i <= 11; ++i) {
      if (c->r[i] != r[i]) Error("detail arg", c->r[i], r[i]);
    }
    if (c->f1 != f1) Error("detail f1", 0, 0);
  }
};

// sub_822873C8 (ceil), then fctidz: the low 16 bits of the integer.
uint32_t CeilLow16(float x) {
  const double v = double(x);
  const double t = double(int64_t(v));
  double c = (t - v >= 0.0) ? t : t + 1.0;
  double r = (1e18 - std::fabs(v) >= 0.0) ? c : v;
  r = (-std::fabs(v) >= 0.0) ? v : r;
  return uint32_t(uint64_t(int64_t(r))) & 0xFFFF;
}

// Two list entries for an inner node; returns the first's index. Walk(child) recurses.
template <typename M, typename Walk>
uint32_t InnerNode(M& m, uint32_t lists, uint32_t tree, uint32_t node, Walk&& walk) {
  const uint32_t first = m.L32(lists + 8);
  const uint32_t e0 = m.L32(lists + 0) + first * 28;
  m.S32(lists + 8, first + 1);
  m.S32(e0 + 0, 0xFFFFFFFF);
  m.S32(e0 + 4, 0);
  m.S32(e0 + 8, 0);
  const uint32_t second = m.L32(lists + 8);
  const uint32_t e1 = m.L32(lists + 0) + second * 28;
  m.S32(lists + 8, second + 1);
  m.S32(e1 + 0, 0xFFFFFFFF);
  m.S32(e1 + 4, 0);
  m.S32(e1 + 8, 0);
  for (uint32_t k = 0; k < 2; ++k) {
    const uint32_t e = k ? e1 : e0;
    const uint32_t child = m.L32(tree + 0) + (m.L32(node + 0) + k) * 24;
    for (uint32_t w = 0; w < 4; ++w) m.S32(e + 12 + 4 * w, m.L32(child + 8 + 4 * w));
    m.S32(e + 4, m.L32(lists + 20));
    m.S32(e + 0, walk(child));
    m.S32(e + 8, m.L32(lists + 20));
  }
  return first;
}

template <typename M>
uint32_t D148(M& m, uint32_t view, uint32_t cam, uint32_t cell, uint32_t tree, uint32_t node,
              uint32_t lists, uint32_t out) {
  const uint32_t world = m.L32(cam + 0);
  if (int32_t(m.L32(node + 0)) >= 0) {
    return InnerNode(m, lists, tree, node, [&](uint32_t child) {
      return D148(m, view, cam, cell, tree, child, lists, out);
    });
  }
  float radius = m.LFl(cam + 16);
  if (radius > kTessRadius) radius = kTessRadius;
  const float to_steps = m.LFl(kRadiusToSteps);
  for (uint32_t i = m.L16(node + 4); int32_t(i) < int32_t(m.L16(node + 6)); ++i) {
    const uint32_t index = m.L16(m.L32(tree + 12) + 2 * i);
    const uint32_t patch = m.L32(world + 24) + index * 224;
    const float dy = m.LFl(patch + 160) - m.LFl(cam + 8);
    const float dz = m.LFl(patch + 164) - m.LFl(cam + 12);
    const float dx = m.LFl(patch + 156) - m.LFl(cam + 4);
    const float reach = radius + m.LFl(patch + 168);
    const float d2 = FMAdds(dx, dx, FMAdds(dz, dz, dy * dy));
    if (d2 > reach * reach) continue;
    if (m.L16(patch + 194) & 4) continue;
    if (!m.L32(patch + 212)) continue;
    if (m.L16(patch + 192) == 0xFFFF) continue;
    const int32_t before = int32_t(m.L32(out + 20)) / 3 * 3;
    m.Tessellate(out, world, index);
    const int32_t after = int32_t(m.L32(out + 20)) / 3 * 3;
    if (after <= before) continue;
    const uint32_t slot = m.L32(lists + 20);
    const uint32_t rec = m.L32(lists + 12) + slot * 24;
    m.S32(lists + 20, slot + 1);
    for (uint32_t w = 0; w < 3; ++w) m.S32(rec + 4 * w, m.L32(patch + 156 + 4 * w));
    m.S16(rec + 18, CeilLow16(m.LFl(patch + 168) * to_steps));
    const uint32_t flags = m.L16(patch + 194);
    m.S32(rec + 12, uint32_t(before));
    m.S16(rec + 16, uint32_t(after - before));
    m.S16(rec + 22, cell);
    m.S16(rec + 20, ((flags << 12) & 0x3000) | m.L16(patch + 192));
    const float near = m.LFl(cam + 36);
    const float near_reach = near + m.LFl(patch + 168);
    if (d2 >= near_reach * near_reach) continue;
    uint32_t r[12] = {};
    r[3] = view;
    r[4] = world;
    r[5] = patch;
    r[6] = uint32_t(before / 3);
    r[7] = uint32_t(after / 3);
    r[8] = m.L32(cam + 32);
    r[9] = flags;
    r[10] = rec;
    r[11] = uint32_t(after - before);
    m.Detail(r, near);
  }
  return 0xFFFFFFFF;
}

template <typename M>
uint32_t CF58(M& m, uint32_t view, uint32_t holder, uint32_t cells, uint32_t node,
              uint32_t lists, uint32_t out) {
  if (int32_t(m.L32(node + 0)) >= 0) {
    return InnerNode(m, lists, cells, node, [&](uint32_t child) {
      return CF58(m, view, holder, cells, child, lists, out);
    });
  }
  const uint32_t cell = m.L16(m.L32(cells + 12) + 2 * m.L16(node + 4));
  const uint32_t tree = m.L32(m.L32(m.L32(holder + 0) + 0x18290) + cell * 4);
  const uint32_t root = int32_t(m.L32(tree + 8)) > 0 ? m.L32(tree + 0) : 0;
  return D148(m, view, holder, cell, tree, root, lists, out);
}

DiffStats g_walk{"sub_8252CF58"};

void WalkDiff(PPCContext& ctx, uint8_t* base) {
  const uint32_t view = ctx.r3.u32, holder = ctx.r4.u32, cells = ctx.r5.u32, node = ctx.r6.u32,
                 lists = ctx.r7.u32, out = ctx.r8.u32;
  const uint32_t init_nodes = REX_LOAD_U32(lists + 8), init_patches = REX_LOAD_U32(lists + 20),
                 init_count = REX_LOAD_U32(out + 20);
  std::vector<CallRecord> calls;
  g_record = &calls;
  ++g_in_recomp;
  __imp__sub_8252CF58(ctx, base);
  --g_in_recomp;
  g_record = nullptr;
  ReplayMem m{base, calls};
  m.S32(lists + 8, init_nodes);
  m.S32(lists + 20, init_patches);
  m.S32(out + 20, init_count);
  const uint32_t ret = CF58(m, view, holder, cells, node, lists, out);
  if (ret != ctx.r3.u32) m.Error("return", ctx.r3.u32, ret);
  if (m.next != calls.size()) m.Error("calls left", uint32_t(calls.size()), uint32_t(m.next));
  for (const auto& [a, v] : m.overlay) {
    if (REX_LOAD_U8(a) != v) {
      m.Error("memory", a, v);
      break;
    }
  }
  const uint64_t n = g_walk.calls.fetch_add(1) + 1;
  if (m.errors) {
    g_walk.bad.fetch_add(1);
    if (g_walk.logged.fetch_add(1) < 24) {
      Log("[AWNR-TESS] sub_8252CF58: %d errors, first: %s (%zu calls)", m.errors, m.first_error,
          calls.size());
    }
  }
  if (n == 1 || (n & 0x7F) == 0) {
    Log("[AWNR-TESS] sub_8252CF58: %llu walks, %llu differ (last: %zu calls, %zu bytes)",
        (unsigned long long)n, (unsigned long long)g_walk.bad.load(), calls.size(),
        m.overlay.size());
  }
}


// --- sub_8252D4C0: detail instances (grass, debris) on a patch near the camera -----------------
//
// Args: r3 = view, r4 = world, r5 = patch, r6/r7 = the patch's triangles [first, end) in the
// tessellated output, r8 = detail set {template vertices, template indices, kinds}, r10 = the
// patch's record, f1 = near radius. The patch's 16x16 density map picks per cell a kind and a
// count; instances are scattered with the game's Mersenne Twister seeded from the patch centre,
// placed on the triangle under them, oriented by a normal map, spun by a random angle, and their
// template vertices (20 bytes) and indices are appended to the view's detail buffers.

constexpr uint32_t kColorTable = 0x82D288F8;

struct Mt19937 {
  uint32_t s[624];
  int i;
  void Seed(uint32_t x) {
    s[0] = x;
    for (int k = 1; k < 624; ++k) s[k] = 1812433253u * (s[k - 1] ^ (s[k - 1] >> 30)) + uint32_t(k);
    i = 624;
  }
  static uint32_t Twist(uint32_t a, uint32_t b, uint32_t far) {
    const uint32_t y = (a & 0x80000000u) | (b & 0x7FFFFFFFu);
    return far ^ (y >> 1) ^ ((b & 1) ? 0x9908B0DFu : 0u);
  }
  uint32_t Next() {
    if (i == 624) {
      int k = 0;
      for (; k < 227; ++k) s[k] = Twist(s[k], s[k + 1], s[k + 397]);
      for (; k < 623; ++k) s[k] = Twist(s[k], s[k + 1], s[k - 227]);
      s[623] = Twist(s[623], s[0], s[396]);
      i = 0;
    }
    uint32_t y = s[i++];
    y ^= y >> 11;
    y ^= (y << 7) & 0x9D2C5680u;
    y ^= (y << 15) & 0xEFC60000u;
    y ^= y >> 18;
    return y;
  }
  float Float() { return float(double(Next()) * 2.3283064365386963e-10); }  // sub_82598340
  uint32_t Int(uint32_t n) { return Next() % (n + 1); }                       // sub_825983D8
};

// fctiwz / fctidz as the recompiled code has them.
inline int32_t Fctiwz(float f) {
  const double d = f;
  if (std::isnan(d)) return int32_t(0x80000000u);
  if (d >= 2147483647.0) return 0x7FFFFFFF;
  if (d <= -2147483648.0) return int32_t(0x80000000u);
  return int32_t(d);
}
inline uint32_t FctidzLow8(float f) {
  const double d = f;
  if (std::isnan(d)) return 0;
  if (d > 9.2233720368547758e18) return 0xFF;
  if (d <= -9.2233720368547758e18) return 0;
  return uint32_t(uint64_t(int64_t(d))) & 0xFF;
}
inline float Len(float len2) { return len2 == 0.0f ? 0.0f : len2 / std::sqrt(len2); }
inline float InvSqrtOr0(float len2) {
  const float l = std::sqrt(len2);
  return l == 0.0f ? 0.0f : 1.0f / l;
}
inline float SelMin(float x, float m) { return (x - m < 0.0f || std::isnan(x - m)) ? x : m; }
inline float SelMax(float x, float m) { return (m - x < 0.0f || std::isnan(m - x)) ? x : m; }
inline int32_t Clamp(int32_t v, int32_t hi) { return v < 0 ? 0 : (v > hi ? hi : v); }

float GuestTrig(PPCContext& ctx, uint8_t* base, bool cosine, float angle) {
  ctx.f1.f64 = double(angle);
  if (cosine) {
    sub_8223C7E8(ctx, base);
  } else {
    sub_82244F88(ctx, base);
  }
  return float(ctx.f1.f64);
}

struct TriUv {
  float x0, y0, x1, y1, x2, y2, inv0, inv1;
};

struct DetailArgs {
  uint32_t view, world, patch;
  int32_t first, end;
  uint32_t set, rec;
  float near;
};

template <typename M>
void D4C0(M& m, PPCContext& ctx, uint8_t* base, const DetailArgs& a) {
  const uint32_t patch = a.patch, view = a.view;
  if (!a.set || !m.L32(patch + 208)) return;
  const uint32_t holder = m.L32(view + 184);
  const uint32_t corners_n = m.L8(patch + 16);
  const uint32_t tris = m.L32(holder + 8);
  const uint32_t verts = m.L32(m.L32(holder + 0) + 16);
  uint32_t corner[4] = {0, 0, 0, 0};
  {
    const uint32_t points = m.L32(a.world + 36);
    for (uint32_t i = 0; i < corners_n; ++i) corner[i] = points + m.L32(patch + 4 * i) * 24;
  }
  uint32_t uv_origin = m.L32(patch + 216);
  int32_t uv_scale = 16;
  if (!uv_origin) {
    uv_origin = m.L32(patch + 212);
    uv_scale = 8;
  }
  if (!uv_origin) return;

  // The patch's triangles in its own [0,1] uv square.
  thread_local std::vector<TriUv> uv;
  uv.clear();
  if (a.first < a.end) {
    const float inv_span = 1.0f / float(uv_scale - 1);
    const float ou = float(int16_t(m.L16(uv_origin + 0)) * uv_scale);
    const float ov = float(int16_t(m.L16(uv_origin + 2)) * uv_scale);
    for (int32_t t = a.first; t < a.end; ++t) {
      float c[6];
      for (int k = 0; k < 3; ++k) {
        const uint32_t v = verts + m.L32(tris + uint32_t(t) * 12 + 4 * k) * 44;
        const float u = float(int16_t(m.L16(v + 28))) * 0.125f - 0.5f;
        const float w = float(int16_t(m.L16(v + 30))) * 0.125f - 0.5f;
        c[2 * k] = (u - ou) * inv_span;
        c[2 * k + 1] = (w - ov) * inv_span;
      }
      TriUv e{c[0], c[1], c[2], c[3], c[4], c[5], 0, 0};
      const float p = (e.y0 - e.y2) * (e.x1 - e.x2);
      const float q = (e.y1 - e.y2) * (e.x0 - e.x2);
      e.inv0 = 1.0f / (q - p);
      e.inv1 = 1.0f / (p - q);
      uv.push_back(e);
    }
  }

  // Bin them into a 16x16 grid, at most 8 per cell.
  uint8_t bin_count[256];
  uint16_t bin[256][8];
  std::memset(bin_count, 0, sizeof(bin_count));
  for (size_t t = 0; t < uv.size(); ++t) {
    const TriUv& e = uv[t];
    float minx = 3.4028234663852886e+38f, miny = minx, maxx = -minx, maxy = -minx;
    const float xs[3] = {e.x0, e.x1, e.x2}, ys[3] = {e.y0, e.y1, e.y2};
    for (int k = 0; k < 3; ++k) {
      const float nminx = SelMin(xs[k], minx), nminy = SelMin(ys[k], miny);
      const float nmaxx = SelMax(xs[k], maxx), nmaxy = SelMax(ys[k], maxy);
      minx = nminx, miny = nminy, maxx = nmaxx, maxy = nmaxy;
    }
    const int32_t x0 = Clamp(Fctiwz(minx * 16.0f), 15), y0 = Clamp(Fctiwz(miny * 16.0f), 15);
    const int32_t x1 = Clamp(Fctiwz(maxx * 16.0f), 15), y1 = Clamp(Fctiwz(maxy * 16.0f), 15);
    for (int32_t y = y0; y <= y1; ++y) {
      for (int32_t x = x0; x <= x1; ++x) {
        const int cell = y * 16 + x;
        const int n = int8_t(bin_count[cell]);
        if (n < 8) {
          bin[cell][n] = uint16_t(t);
          bin_count[cell] = uint8_t(n + 1);
        }
      }
    }
  }

  // Output slots.
  const uint32_t vcount0 = m.L32(view + 208);
  const uint32_t icount0 = m.L32(view + 212);
  const uint32_t stride = m.L32(view + 204);
  const uint32_t slot = m.L32(holder + 0x21044);
  const uint32_t vdesc = m.L32(holder + 0x1803C);
  const uint32_t idesc = m.L32(holder + 0x18040);
  const uint32_t entry = holder + 0x18044 + slot * 36;
  const int32_t vcap = stride ? int32_t(m.L32(vdesc + 8)) / int32_t(stride) : 0;
  const int32_t icap = int32_t(m.L32(idesc + 4));
  uint32_t vout = m.L32(vdesc + 16) + vcount0 * 20;
  uint32_t iout = m.L32(idesc + 20) + icount0 * 2;
  m.S32(entry + 0, vcount0);
  m.S32(entry + 8, m.L32(view + 212));
  for (uint32_t w = 0; w < 4; ++w) m.S32(entry + 16 + 4 * w, m.L32(patch + 156 + 4 * w));
  m.S32(entry + 32, a.rec);

  Mt19937 rng;
  {
    const float cx = m.LFl(patch + 156), cy = m.LFl(patch + 160), cz = m.LFl(patch + 164);
    const float sum = (cz + cy) + cx;
    const double d = sum;
    int64_t seed;
    if (std::isnan(d)) {
      seed = int64_t(0x8000000000000000ull);
    } else if (d > 9.2233720368547758e18) {
      seed = INT64_MAX;
    } else if (d <= -9.2233720368547758e18) {
      seed = INT64_MIN;
    } else {
      seed = int64_t(d);
    }
    rng.Seed(uint32_t(uint64_t(seed)));
  }

  const uint32_t map = m.L32(patch + 208);
  const uint32_t tmpl_verts = m.L32(a.set + 0), tmpl_idx = m.L32(a.set + 4);
  const uint32_t kinds = m.L32(a.set + 8);
  const uint32_t tri_list = tris;
  const float two_pi = 6.2831854820251465f;
  const float k_n = 0.06451612710952759f;  // 2/31

  for (int32_t gy = 0; gy < 16; ++gy) {
    const float fy = float(gy) * 0.0625f;
    for (int32_t gx = 0; gx < 16; ++gx) {
      const float fx = float(gx) * 0.0625f;
      const int cell = gy * 16 + gx;
      float len_a, len_b;
      if (corners_n == 3) {
        const uint32_t c0 = corner[0], c1 = corner[1], c2 = corner[2];
        const float ax = (m.LFl(c2 + 0) - m.LFl(c1 + 0)) * 0.0625f;
        const float ay = (m.LFl(c2 + 4) - m.LFl(c1 + 4)) * 0.0625f;
        const float az = (m.LFl(c2 + 8) - m.LFl(c1 + 8)) * 0.0625f;
        len_a = Len(FMAdds(ax, ax, FMAdds(az, az, ay * ay)));
        const float bx = (m.LFl(c1 + 0) - m.LFl(c0 + 0)) * 0.0625f;
        const float by = (m.LFl(c1 + 4) - m.LFl(c0 + 4)) * 0.0625f;
        const float bz = (m.LFl(c1 + 8) - m.LFl(c0 + 8)) * 0.0625f;
        len_b = Len(FMAdds(by, by, FMAdds(bx, bx, bz * bz)));
      } else {
        // Derivatives of the bilinear patch at (gx, gy) / 16.
        const float ka0 = (fy - 1.0f) * 0.0625f;
        const float ka2 = fy * 0.0625f;
        const float ka1 = 0.0625f - ka2;
        const float ka3 = -ka2;
        const float kb0 = (fx - 1.0f) * 0.0625f;
        const float kb2 = fx * 0.0625f;
        const float kb1 = -kb2;
        const float kb3 = 0.0625f - kb2;
        float A[3], B[3];
        for (int k = 0; k < 3; ++k) {
          const float p0 = m.LFl(corner[0] + 4 * k), p1 = m.LFl(corner[1] + 4 * k);
          const float p2 = m.LFl(corner[2] + 4 * k), p3 = m.LFl(corner[3] + 4 * k);
          A[k] = ((p0 * ka0 + p1 * ka1) + p2 * ka2) + p3 * ka3;
          B[k] = ((p0 * kb0 + p1 * kb1) + p2 * kb2) + p3 * kb3;
        }
        len_a = Len(FMAdds(A[1], A[1], FMAdds(A[0], A[0], A[2] * A[2])));
        len_b = Len(FMAdds(B[1], B[1], FMAdds(B[0], B[0], B[2] * B[2])));
      }
      const float area = len_b * len_a;
      const uint32_t type = (m.L8(map + uint32_t(cell / 4)) >> (2 * (gx % 4))) & 3;
      for (uint32_t layer = 0; layer < 2; ++layer) {
        const uint32_t density = m.L8(map + 2 * (type + 35) + layer);
        const uint32_t kind = kinds + m.L8(map + 2 * (type + 32) + layer) * 40;
        const uint32_t kv_first = m.L32(kind + 0), kv_count = m.L32(kind + 4);
        const uint32_t ki_first = m.L32(kind + 8), ki_count = m.L32(kind + 12);
        const float want = float(density) * 0.0625f * area;
        int32_t count = Fctiwz(want);
        const float roll = rng.Float();
        if (!(roll >= want - float(count))) ++count;
        uint32_t color = rng.Int(1023);
        if (count <= 0) continue;
        const float inv_a = 1.0f / len_a, inv_b = 1.0f / len_b;
        const int n_tris = int8_t(bin_count[cell]);
        for (int32_t n = 0; n < count; ++n) {
          const float da = (rng.Float() * inv_a) * len_a;
          const float db = (rng.Float() * inv_b) * len_b;
          const float angle = rng.Float() * two_pi;
          const float u = FMAdds(da, 0.0625f, fx);
          const float v = FMAdds(db, 0.0625f, fy);
          int hit = -1;
          float b0 = 0, b1 = 0, b2 = 0;
          for (int j = 0; j < n_tris; ++j) {
            const TriUv& e = uv[bin[cell][j]];
            const float dx = e.x2 - u, dy = e.y2 - v;
            const float s0 = FMAdds(dy, e.x1 - e.x2, -((e.y1 - e.y2) * dx));
            const float s1 = FMAdds(dy, e.x0 - e.x2, -((e.y0 - e.y2) * dx));
            b0 = s0 * e.inv0;
            b1 = s1 * e.inv1;
            b2 = (1.0f - b0) - b1;
            if (b0 < 0.0f || b1 < 0.0f || !(b2 >= 0.0f)) continue;
            hit = j;
            break;
          }
          if (hit < 0) continue;
          const int32_t g = int32_t(bin[cell][hit]) + a.first;
          if (g < 0) continue;
          const uint32_t tri = tri_list + uint32_t(g) * 12;
          const uint32_t v0 = verts + m.L32(tri + 0) * 44;
          const uint32_t v1 = verts + m.L32(tri + 4) * 44;
          const uint32_t v2 = verts + m.L32(tri + 8) * 44;
          const float X = (m.LFl(v0 + 0) * b0 + m.LFl(v1 + 0) * b1) + m.LFl(v2 + 0) * b2;
          const float Y = (m.LFl(v0 + 4) * b0 + m.LFl(v1 + 4) * b1) + m.LFl(v2 + 4) * b2;
          const float Z = (m.LFl(v0 + 8) * b0 + m.LFl(v1 + 8) * b1) + m.LFl(v2 + 8) * b2;
          const float dist = Len(FMAdds(X, X, FMAdds(Z, Z, Y * Y)));
          if (dist >= a.near) continue;
          if (int32_t(kv_count + m.L32(view + 208)) >= vcap) continue;
          if (int32_t(ki_count + m.L32(view + 212)) >= icap) continue;

          // Normal map (5:5:5, signed) and a second map for the colour's top bits.
          const float tu = FMAdds(float(int16_t(m.L16(v2 + 28))), b2,
                                  FMAdds(float(int16_t(m.L16(v1 + 28))), b1,
                                         float(int16_t(m.L16(v0 + 28))) * b0));
          const float tv = FMAdds(float(int16_t(m.L16(v0 + 30))), b0,
                                  FMAdds(float(int16_t(m.L16(v2 + 30))), b2,
                                         float(int16_t(m.L16(v1 + 30))) * b1));
          const int32_t tx = Fctiwz(tu * 0.125f), ty = Fctiwz(tv * 0.125f);
          const uint32_t nmap = m.L32(holder + 12), nd = m.L32(nmap);
          const int32_t nx = Clamp(tx, int32_t(m.L32(nd + 12)) - 1);
          const int32_t ny = Clamp(ty, int32_t(m.L32(nd + 16)) - 1);
          const uint32_t texel =
              m.L16(m.L32(nmap + 4) + 2 * uint32_t(int32_t(m.L32(nd + 12)) * ny + nx));
          const float tg = (float(int32_t((texel >> 5) & 31)) - 16.0f) * k_n;
          const float tb = (float(int32_t(texel & 31)) - 16.0f) * k_n;
          const float tr = (float(int32_t((texel >> 10) & 31)) - 16.0f) * k_n;
          const float inv_n = InvSqrtOr0(FMAdds(tr, tr, FMAdds(tb, tb, tg * tg)));
          const float Nx = inv_n * tr, Ny = inv_n * tg, Nz = inv_n * tb;
          const uint32_t cmap = m.L32(holder + 16), cd = m.L32(cmap);
          const int32_t cx = Clamp(tx, int32_t(m.L32(cd + 12)) - 1);
          const int32_t cy = Clamp(ty, int32_t(m.L32(cd + 16)) - 1);
          const uint32_t texel2 =
              m.L16(m.L32(cmap + 4) + 2 * uint32_t(int32_t(m.L32(cd + 12)) * cy + cx));
          const uint32_t bz = FctidzLow8((Nz + 1.0f) * 127.5f);
          const uint32_t bx = FctidzLow8((Nx + 1.0f) * 127.5f);
          const uint32_t by = FctidzLow8((Ny + 1.0f) * 127.5f);
          const uint32_t packed = ((((texel2 << 11) & 0xF800) | bx) << 16) | (by << 8) | bz;

          // sub_8223C760: spin about y.
          const float cs = GuestTrig(ctx, base, true, angle);
          const float sn = GuestTrig(ctx, base, false, angle);
          const float rot[9] = {cs, 0.0f, -sn, 0.0f, 1.0f, 0.0f, sn, 0.0f, cs};

          // sub_823C8998: a vector across the normal.
          float qx = Nx, qy = Ny, qz = Nz;
          // fcmpu + ble: an unordered compare counts as "greater".
          const float ax_ = std::fabs(qx), ay_ = std::fabs(qy), az_ = std::fabs(qz);
          if (!(ax_ <= ay_) && !(ax_ <= az_)) {
            const float t = qx;
            qx = -qy;
            qy = t;
          } else if (!(ay_ <= ax_) && !(ay_ <= az_)) {
            const float t = qy;
            qy = -qz;
            qz = t;
          } else {
            const float t = qx;
            qx = qz;
            qz = -t;
          }
          float px = FMAdds(qy, Nz, -(qz * Ny));
          float py = FMAdds(Nx, qz, -(qx * Nz));
          float pz = FMAdds(qx, Ny, -(Nx * qy));
          {
            const float l = std::sqrt(FMAdds(px, px, FMAdds(pz, pz, py * py)));
            if (l != 0.0f) {
              const float inv = 1.0f / l;
              px = px * inv, py = py * inv, pz = pz * inv;
            }
          }
          // Back in sub_8252D4C0: normalise it, third axis = its cross with the normal.
          const float cxz = FMAdds(Nz, px, -(pz * Nx));
          const float cxx = FMAdds(pz, Ny, -(py * Nz));
          const float cxy = FMAdds(py, Nx, -(Ny * px));
          const float inv0 = InvSqrtOr0(FMAdds(px, px, FMAdds(py, py, pz * pz)));
          const float inv2 = InvSqrtOr0(FMAdds(cxx, cxx, FMAdds(cxy, cxy, cxz * cxz)));
          const float basis[9] = {inv0 * px, py * inv0, pz * inv0, Nx, Ny, Nz,
                                  inv2 * cxx, cxz * inv2, cxy * inv2};
          // sub_82250DC0: R = rot * basis.
          float R[9];
          for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
              R[3 * i + j] = FMAdds(rot[3 * i + 2], basis[6 + j],
                                    FMAdds(rot[3 * i + 0], basis[j], rot[3 * i + 1] * basis[3 + j]));
            }
          }

          const uint32_t vbase = m.L32(view + 208);
          for (uint32_t k = 0; k < ki_count; ++k) {
            m.S16(iout, m.L16(tmpl_idx + (ki_first + k) * 2) + vbase);
            iout += 2;
          }
          const uint32_t rnd = m.L32(kColorTable + (color & 1023) * 4) & 0xFF;
          ++color;
          m.S32(view + 212, ki_count + m.L32(view + 212));
          for (uint32_t k = 0; k < kv_count; ++k) {
            const uint32_t t = tmpl_verts + (kv_first + k) * 16;
            const float x = m.LFl(t + 0), y = m.LFl(t + 4), z = m.LFl(t + 8);
            const float ox = FMAdds(x, R[0], FMAdds(z, R[6], y * R[3])) + X;
            const float oy = FMAdds(R[1], x, FMAdds(z, R[7], y * R[4])) + Y;
            const float oz = FMAdds(R[2], x, FMAdds(z, R[8], y * R[5])) + Z;
            m.SFl(vout + 8, oz);
            m.SFl(vout + 0, ox);
            m.SFl(vout + 4, oy);
            m.S32(vout + 16, packed);
            m.S32(vout + 12, (m.L8(t + 14) << 24) | (m.L8(t + 12) << 16) | (m.L8(t + 13) << 8) | rnd);
            vout += 20;
          }
          m.S32(view + 208, m.L32(view + 208) + kv_count);
        }
      }
    }
  }
  m.S32(entry + 4, m.L32(view + 208) - m.L32(entry + 0));
  m.S32(entry + 12, m.L32(view + 212) - m.L32(entry + 8));
  m.S32(holder + 0x21044, m.L32(holder + 0x21044) + 1);
}

DiffStats g_d4c0{"sub_8252D4C0"};

DetailArgs DetailArgsOf(PPCContext& ctx) {
  return DetailArgs{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.s32, ctx.r7.s32,
                    ctx.r8.u32, ctx.r10.u32, float(ctx.f1.f64)};
}

void DetailDiff(PPCContext& ctx, uint8_t* base) {
  const DetailArgs args = DetailArgsOf(ctx);
  static const std::vector<CallRecord> kNoCalls;
  ReplayMem m{base, kNoCalls};
  PPCContext scratch = ctx;
  D4C0(m, scratch, base, args);
  __imp__sub_8252D4C0(ctx, base);
  size_t bad = 0;
  uint32_t first_bad = 0;
  const uint32_t holder0 = REX_LOAD_U32(args.view + 184);
  const uint32_t vstart = REX_LOAD_U32(REX_LOAD_U32(holder0 + 0x1803C) + 16);
  const uint32_t istart = REX_LOAD_U32(REX_LOAD_U32(holder0 + 0x18040) + 20);
  uint32_t by_field[21] = {};  // 0..19: byte of a vertex, 20: elsewhere
  uint32_t first_vert = 0xFFFFFFFF;
  for (const auto& [addr, value] : m.overlay) {
    if (REX_LOAD_U8(addr) != value) {
      if (!bad++ || addr < first_bad) first_bad = addr;
      if (addr >= vstart && addr - vstart < 0x1000000) {
        ++by_field[(addr - vstart) % 20];
        if ((addr - vstart) / 20 < first_vert) first_vert = (addr - vstart) / 20;
      } else {
        ++by_field[20];
      }
    }
  }
  if (bad && g_d4c0.logged.load() < 6) {
    char line[256];
    int o = 0;
    for (int i = 0; i < 21; ++i) o += snprintf(line + o, sizeof(line) - o, "%u ", by_field[i]);
    Log("[AWNR-TESS] D4C0 fields: %s (vstart %08X istart %08X first %08X)", line, vstart, istart,
        first_bad);
    if (first_vert != 0xFFFFFFFF) {
      const uint32_t va = vstart + first_vert * 20;
      uint32_t g[5], n[5];
      for (int i = 0; i < 5; ++i) {
        g[i] = REX_LOAD_U32(va + 4 * i);
        n[i] = m.L32(va + 4 * i);
      }
      Log("[AWNR-TESS] D4C0 vert %u: imp %08X %08X %08X %08X %08X native %08X %08X %08X %08X %08X",
          first_vert, g[0], g[1], g[2], g[3], g[4], n[0], n[1], n[2], n[3], n[4]);
    }
  }
  const uint64_t n = g_d4c0.calls.fetch_add(1) + 1;
  if (bad) {
    g_d4c0.bad.fetch_add(1);
    if (g_d4c0.logged.fetch_add(1) < 24) {
      const uint32_t holder = REX_LOAD_U32(args.view + 184);
      Log("[AWNR-TESS] sub_8252D4C0: %zu of %zu bytes differ, first %08X (view %08X, entry %08X, "
          "verts %u, idx %u)",
          bad, m.overlay.size(), first_bad, args.view,
          holder + 0x18044 + (REX_LOAD_U32(holder + 0x21044) - 1) * 36,
          REX_LOAD_U32(args.view + 208), REX_LOAD_U32(args.view + 212));
    }
  }
  if (n == 1 || (n & 0x3FF) == 0) {
    Log("[AWNR-TESS] sub_8252D4C0: %llu calls, %llu differ (last %zu bytes)",
        (unsigned long long)n, (unsigned long long)g_d4c0.bad.load(), m.overlay.size());
  }
}

}  // namespace

extern "C" REX_FUNC(sub_8254B088) {
  switch (GetMode()) {
    case Mode::kOff:
      __imp__sub_8254B088(ctx, base);
      return;
    case Mode::kNative:
      B088Native(ctx, base);
      return;
    case Mode::kDiff: {
      const B088Args a = B088Read(ctx);
      std::vector<Region> regions{{a.out + 16, 4}, {a.sp + 68, 4}};
      const int32_t cnt = B088Count(base, a);
      if (cnt > 0) {
        regions.push_back({REX_LOAD_U32(a.out + 8) + REX_LOAD_U32(a.out + 16) * 44,
                           uint32_t(cnt) * 44});
      }
      RunAndCompare(ctx, base, g_b088, __imp__sub_8254B088, regions, B088Native);
      return;
    }
  }
}

extern "C" REX_FUNC(sub_8252CF58) {
  if (GetMode() == Mode::kOff || g_in_recomp) {
    __imp__sub_8252CF58(ctx, base);
    return;
  }
  if (GetMode() == Mode::kDiff) {
    WalkDiff(ctx, base);
    return;
  }
  RealMem m{ctx, base};
  const uint32_t view = ctx.r3.u32, holder = ctx.r4.u32, cells = ctx.r5.u32, node = ctx.r6.u32,
                 lists = ctx.r7.u32, out = ctx.r8.u32;
  ctx.r3.u64 = CF58(m, view, holder, cells, node, lists, out);
}

// Reached only from the recompiled sub_8252CF58 (mode 0 and the diff's recorded run): the
// recompiled cull with the radius clamped, as aw_tess_radius.cpp did.
extern "C" REX_FUNC(sub_8252D148) {
  const uint32_t radius_ea = ctx.r4.u32 + 16;
  const uint32_t saved = REX_LOAD_U32(radius_ea);
  float radius;
  std::memcpy(&radius, &saved, 4);
  if (radius > kTessRadius) {
    uint32_t clamped;
    std::memcpy(&clamped, &kTessRadius, 4);
    REX_STORE_U32(radius_ea, clamped);
    __imp__sub_8252D148(ctx, base);
    REX_STORE_U32(radius_ea, saved);
    return;
  }
  __imp__sub_8252D148(ctx, base);
}

// Pass-throughs that record the calls of the recompiled walk for the diff.
extern "C" REX_FUNC(sub_825466A0) {
  if (!g_record) {
    __imp__sub_825466A0(ctx, base);
    return;
  }
  CallRecord c{};
  c.kind = 0;
  for (int i = 3; i <= 11; ++i) c.r[i] = Gpr(ctx, i).u32;
  c.count_before = REX_LOAD_U32(ctx.r3.u32 + 20);
  const uint32_t out = ctx.r3.u32;
  std::vector<CallRecord>* rec = g_record;
  g_record = nullptr;  // calls further down are not part of the walk
  __imp__sub_825466A0(ctx, base);
  g_record = rec;
  c.count_after = REX_LOAD_U32(out + 20);
  rec->push_back(c);
}

extern "C" REX_FUNC(sub_8252D4C0) {
  std::vector<CallRecord>* rec = g_record;
  if (rec) {
    CallRecord c{};
    c.kind = 1;
    for (int i = 3; i <= 11; ++i) c.r[i] = Gpr(ctx, i).u32;
    c.f1 = float(ctx.f1.f64);
    rec->push_back(c);
    g_record = nullptr;
  }
  switch (GetMode()) {
    case Mode::kOff:
      __imp__sub_8252D4C0(ctx, base);
      break;
    case Mode::kDiff:
      DetailDiff(ctx, base);
      break;
    case Mode::kNative: {
      RealMem m{ctx, base};
      const DetailArgs args = DetailArgsOf(ctx);
      D4C0(m, ctx, base, args);
      break;
    }
  }
  g_record = rec;
}
