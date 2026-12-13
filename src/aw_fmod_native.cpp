// aw-nr: the FMOD mixer thread's DSP in native C++.
//
// Each function here replaces the recompiled one of the same name (strong definition beats the
// generated weak one) and keeps its guest-visible effects. Float operations follow the
// recompiled code exactly: fmadds/fnmsubs are a double fma rounded to float, VMX multiply-adds
// are a multiply then an add, so results match bit for bit.
//
// debug.awnr.fmod: unset = native, "0" = recompiled code, "diff" = run both on every call, keep
// the recompiled result and log any difference ([AWNR-FMOD]).
#include "awrecomp_pch.h"
#include "awrecomp_funcs.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <vector>

#pragma clang fp contract(off)

namespace {

enum class Mode { kOff, kNative, kDiff };

Mode GetMode() {
  static const Mode mode = [] {
    char value[PROP_VALUE_MAX] = {};
    __system_property_get("debug.awnr.fmod", value);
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
  __android_log_vprint(ANDROID_LOG_INFO, "AWNR-FMOD", fmt, args);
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

// fmadds / fnmsubs: fma in double, rounded to float.
inline float FMAdds(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}
inline float FNMSubs(float a, float b, float c) {
  return float(-std::fma(double(a), double(b), -double(c)));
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
// from the same memory, and compares the regions the function may write. The game keeps the
// recompiled result.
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
  size_t off = 0;
  for (const Region& r : regions) {
    uint8_t* p = REX_RAW_ADDR(r.addr);
    after_native.insert(after_native.end(), p, p + r.size);
    std::memcpy(p, before.data() + off, r.size);
    off += r.size;
  }
  imp(ctx, base);
  const uint64_t calls = stats.calls.fetch_add(1) + 1;
  bool same = true;
  off = 0;
  for (size_t k = 0; k < regions.size(); ++k) {
    const Region& r = regions[k];
    const uint8_t* p = REX_RAW_ADDR(r.addr);
    if (std::memcmp(p, after_native.data() + off, r.size) != 0) {
      same = false;
      if (stats.logged.load() < 24) {
        int shown = 0;
        for (uint32_t i = 0; i + 4 <= r.size; i += 4) {
          uint32_t g, n;
          std::memcpy(&g, p + i, 4);
          std::memcpy(&n, after_native.data() + off + i, 4);
          if (g != n) {
            Log("[AWNR-FMOD] %s: region %zu %08X+%u recomp %08X native %08X", stats.name, k,
                r.addr, i, __builtin_bswap32(g), __builtin_bswap32(n));
            if (++shown == 4) break;
          }
        }
      }
    }
    off += r.size;
  }
  if (!same) {
    stats.logged.fetch_add(1);
    stats.bad.fetch_add(1);
  }
  if (calls == 1 || (calls & 0xFFF) == 0) {
    Log("[AWNR-FMOD] %s: %llu calls, %llu differ", stats.name, (unsigned long long)calls,
        (unsigned long long)stats.bad.load());
  }
}

// --- sub_827A2E68: SFX reverb -----------------------------------------------------------------
//
// r3 = reverb state S, r4 = input (frames x channels floats), r5 = output, r6 = channels,
// r7 = frames, r10 = channels the reverb is mixed into (others pass through), f2 = dry level.
// Per frame: a mono downmix (sub_827A1EA0, S+4) through a two-pole lowpass and an optional
// biquad into a predelay line; two allpasses and a 7-tap diffusion line; 8 combs, each fed by an
// early tap and its own feedback, lowpassed, then mixed through an 8x8 Hadamard-style matrix
// back into the combs; the output sums diffusion taps and comb taps per channel. Every parameter
// that changed since the last block is crossfaded over the block.

constexpr uint32_t kDenormal = 0x8205DB88;    // 1e-15
constexpr uint32_t kDenormal6a = 0x8205DBA0;  // added to the 1st and 4th vector of 6 channels
constexpr uint32_t kDenormal6b = 0x8205DBB0;  // 2nd and 5th
constexpr uint32_t kDenormal6c = 0x8205DB90;  // 3rd and 6th

inline uint32_t Dec(uint32_t i, uint32_t mask) { return (i - 1) & mask; }

void ReverbNative(PPCContext& ctx, uint8_t* base) {
  const uint32_t S = ctx.r3.u32, in = ctx.r4.u32, out = ctx.r5.u32;
  const int32_t ch = ctx.r6.s32;
  const uint32_t N = ctx.r7.u32;
  const uint32_t mix_mask = ctx.r10.u32 & 0xFFFF;
  const float dry = float(ctx.f2.f64);
  const float inv_n = 1.0f / float(N);
  auto L32 = [&](uint32_t off) { return REX_LOAD_U32(S + off); };
  auto S32 = [&](uint32_t off, uint32_t v) { REX_STORE_U32(S + off, v); };
  auto LFs = [&](uint32_t off) { return LF(base, S + off); };
  auto SFs = [&](uint32_t off, float f) { SF(base, S + off, f); };
  auto L8 = [&](uint32_t off) { return uint32_t(REX_LOAD_U8(S + off)); };
  auto S8 = [&](uint32_t off, uint32_t v) { REX_STORE_U8(S + off, uint8_t(v)); };

  // Alternating +-1e-15 on the input keeps the filters out of denormals.
  if (ch == 6) {
    float k[3][4];
    const uint32_t ka[3] = {kDenormal6a, kDenormal6b, kDenormal6c};
    for (int v = 0; v < 3; ++v) {
      for (int i = 0; i < 4; ++i) k[v][i] = LF(base, ka[v] + 4 * i);
    }
    for (uint32_t b = 0; b < (N >> 2); ++b) {
      for (uint32_t v = 0; v < 6; ++v) {
        const uint32_t a = (in + b * 96 + v * 16) & ~15u;
        for (int i = 0; i < 4; ++i) SF(base, a + 4 * i, LF(base, a + 4 * i) + k[v % 3][i]);
      }
    }
  } else if (ch > 0) {
    const float d = LF(base, kDenormal);
    for (int32_t c = 0; c < ch; ++c) {
      for (uint32_t t = 0; t < N; ++t) {
        const uint32_t a = in + (t * uint32_t(ch) + uint32_t(c)) * 4;
        SF(base, a, (t & 1) ? LF(base, a) - d : LF(base, a) + d);
      }
    }
  }

  ctx.r3.u64 = S;
  ctx.r4.u64 = N;
  ctx.r5.u64 = uint64_t(int64_t(ch));
  ctx.r6.u64 = in;
  sub_827A1EA0(ctx, base);

  // Delay taps that changed get crossfaded from the old position.
  for (uint32_t i = 0; i < 9; ++i) {
    const uint32_t a = L32(1128 + 4 * i), wp = L32(1220), mask = L32(1216);
    const uint32_t b = L32(1164 + 4 * i);
    S32(1224 + 4 * i, (a + wp - 1) & mask);
    if (a == b) {
      S8(1200 + i, 0);
    } else {
      S8(1200 + i, 1);
      S32(1164 + 4 * i, a);
      S32(1260 + 4 * i, (b + wp - 1) & mask);
    }
  }
  for (uint32_t i = 0; i < 8; ++i) {
    const uint32_t w = L32(956 + 4 * i), a = L32(788 + 4 * i), b = L32(852 + 4 * i);
    const uint32_t mask = L32(924 + 4 * i), c = L32(820 + 4 * i);
    S32(988 + 4 * i, (w + a - 1) & mask);
    S32(1052 + 4 * i, (w + b - 1) & mask);
    if (a == c) {
      S8(916 + i, 0);
    } else {
      S8(916 + i, 1);
      S32(820 + 4 * i, a);
      S32(1020 + 4 * i, (w + c - 1) & mask);
    }
    const float g = LFs(508 + 4 * i), g_prev = LFs(572 + 4 * i);
    SFs(540 + 4 * i, g);
    if (!(g == g_prev)) {
      if (!L8(916 + i)) {
        S8(916 + i, 1);
        S32(1020 + 4 * i, (L32(956 + 4 * i) + L32(820 + 4 * i) - 1) & L32(924 + 4 * i));
      }
      const float p = LFs(572 + 4 * i), q = LFs(540 + 4 * i);
      SFs(572 + 4 * i, q);
      SFs(604 + 4 * i, p);
    }
    const float lp = LFs(76 + 4 * i), lp_prev = LFs(212 + 4 * i);
    SFs(116 + 4 * i, lp);
    SFs(148 + 4 * i, 1.0f - lp);
    if (lp == lp_prev) {
      S8(108 + i, 0);
    } else {
      S8(108 + i, 1);
      SFs(180 + 4 * i, LFs(212 + 4 * i));
      SFs(212 + 4 * i, LFs(116 + 4 * i));
    }
  }
  const uint32_t params[5][5] = {{660, 676, 668, 664, 672},
                                 {656, 692, 684, 680, 688},
                                 {16, 32, 24, 20, 28},
                                 {636, 652, 644, 640, 648},
                                 {696, 712, 704, 700, 708}};
  for (const auto& p : params) {
    const float v = LFs(p[0]), prev = LFs(p[1]);
    SFs(p[2], v);
    if (v == prev) {
      S8(p[3], 0);
    } else {
      SFs(p[4], prev);
      S8(p[3], 1);
      SFs(p[1], v);
    }
  }
  if (N == 0) return;

  const uint32_t Lb = L32(500), Mb = L32(504);

  // State in locals for the block.
  struct Param {
    bool ramp;
    float now, old;
  };
  auto param = [&](uint32_t now, uint32_t flag) {
    return Param{L8(flag) != 0, LFs(now), LFs(now + 4)};
  };
  const Param p_lp = param(24, 20), p_mix = param(644, 640), p_comb_out = param(704, 700);
  const Param p_pre = param(684, 680), p_early = param(668, 664);
  auto value = [&](const Param& p, float ft, float fr) {
    return p.ramp ? FMAdds(p.old, fr, ft * p.now) * inv_n : p.now;
  };

  const uint32_t src = L32(4);
  float lp1 = LFs(36), lp2 = LFs(40);
  const bool biquad = !(LFs(64) == 0.0f);
  float bq1 = LFs(68), bq2 = LFs(72);
  const float b0 = LFs(44), b1 = LFs(48), b2 = LFs(52), a1 = LFs(56), a2 = LFs(60);

  const uint32_t pre_buf = L32(1084), pre_mask = L32(1216);
  uint32_t pre_w = L32(1220), pre_r = L32(1224), pre_r_old = L32(1260);
  const bool pre_ramp = L8(1200) != 0;

  const uint32_t ap1_buf = L32(1396), ap2_buf = L32(1400);
  const uint32_t ap1_mask = L32(1428), ap2_mask = L32(1432);
  uint32_t ap1_w = L32(1436), ap2_w = L32(1440), ap1_r = L32(1444), ap2_r = L32(1448);
  const float ap_g = LFs(716);

  const uint32_t df_buf = L32(1296), df_mask = L32(1360);
  uint32_t df_w = L32(1364), df_tap[7];
  for (int k = 0; k < 7; ++k) df_tap[k] = L32(1368 + 4 * k);

  const int32_t combs = int32_t(L32(720));
  uint32_t early[8], early_old[8], cb_buf[8], cb_mask[8], cb_w[8], cb_r[8], cb_r_old[8], cb_out[8];
  bool early_ramp[8], cb_ramp[8], lp_ramp[8];
  float cb_g[8], cb_g_old[8], lp_a[8], lp_1a[8], lp_a_old[8], lpv[8];
  for (int j = 0; j < 8; ++j) {
    early[j] = L32(1228 + 4 * j);
    early_old[j] = L32(1264 + 4 * j);
    early_ramp[j] = L8(1201 + j) != 0;
    cb_buf[j] = L32(724 + 4 * j);
    cb_mask[j] = L32(924 + 4 * j);
    cb_w[j] = L32(956 + 4 * j);
    cb_r[j] = L32(988 + 4 * j);
    cb_r_old[j] = L32(1020 + 4 * j);
    cb_out[j] = L32(1052 + 4 * j);
    cb_ramp[j] = L8(916 + j) != 0;
    cb_g[j] = LFs(540 + 4 * j);
    cb_g_old[j] = LFs(604 + 4 * j);
    lp_ramp[j] = L8(108 + j) != 0;
    lp_a[j] = LFs(116 + 4 * j);
    lp_1a[j] = LFs(148 + 4 * j);
    lp_a_old[j] = LFs(180 + 4 * j);
    lpv[j] = LF(base, Lb + 4 * j);
  }
  float M[24];
  auto buf_at = [&](uint32_t b, uint32_t i) { return LF(base, b + i * 4); };
  auto buf_set = [&](uint32_t b, uint32_t i, float f) { SF(base, b + i * 4, f); };

  for (uint32_t t = 0; t < N; ++t) {
    const float ft = float(t), fr = float(N - t);
    const float c = value(p_lp, ft, fr);
    const float mixg = value(p_mix, ft, fr);
    const float comb_out_g = value(p_comb_out, ft, fr);

    // Input filter.
    const float x = buf_at(src, t);
    const float ic = 1.0f - c;
    lp1 = FMAdds(lp1, ic, c * x);
    lp2 = FMAdds(lp1, c, ic * lp2);
    float y = lp2;
    if (biquad) {
      y = FMAdds(b0, lp2, bq1);
      const float n1 = FMAdds(b1, lp2, a1 * y);
      const float n2 = FMAdds(b2, lp2, a2 * y);
      bq1 = n1 + bq2;
      bq2 = n2;
    }

    // Predelay.
    pre_w = Dec(pre_w, pre_mask);
    buf_set(pre_buf, pre_w, y);
    pre_r = Dec(pre_r, pre_mask);
    const float pg = value(p_pre, ft, fr);
    float v = buf_at(pre_buf, pre_r) * pg;
    if (pre_ramp) {
      pre_r_old = Dec(pre_r_old, pre_mask);
      const float o = buf_at(pre_buf, pre_r_old) * pg;
      v = FMAdds(o, fr, ft * v) * inv_n;
    }

    // Two allpasses, then the diffusion line and its taps.
    ap1_w = Dec(ap1_w, ap1_mask);
    ap1_r = Dec(ap1_r, ap1_mask);
    const float w1 = FNMSubs(ap_g, v, buf_at(ap1_buf, ap1_r));
    buf_set(ap1_buf, ap1_w, FMAdds(ap_g, w1, v));
    ap2_r = Dec(ap2_r, ap2_mask);
    ap2_w = Dec(ap2_w, ap2_mask);
    const float w2 = FNMSubs(ap_g, w1, buf_at(ap2_buf, ap2_r));
    buf_set(ap2_buf, ap2_w, FMAdds(ap_g, w2, w1));
    float tap[8];
    tap[0] = w2;
    df_w = Dec(df_w, df_mask);
    buf_set(df_buf, df_w, w2);
    for (int k = 0; k < 7; ++k) {
      df_tap[k] = Dec(df_tap[k], df_mask);
      tap[k + 1] = buf_at(df_buf, df_tap[k]);
    }

    // Combs.
    for (int32_t j = 0; j < combs; ++j) {
      early[j] = Dec(early[j], pre_mask);
      float e = buf_at(pre_buf, early[j]);
      if (early_ramp[j]) {
        early_old[j] = Dec(early_old[j], pre_mask);
        e = FMAdds(buf_at(pre_buf, early_old[j]), fr, ft * e) * inv_n;
      }
      e = value(p_early, ft, fr) * e;
      cb_r[j] = Dec(cb_r[j], cb_mask[j]);
      if (cb_ramp[j]) {
        cb_r_old[j] = Dec(cb_r_old[j], cb_mask[j]);
        const float nw = buf_at(cb_buf[j], cb_r[j]) * cb_g[j];
        const float od = buf_at(cb_buf[j], cb_r_old[j]) * cb_g_old[j];
        e = FMAdds(FMAdds(od, fr, nw * ft), inv_n, e);
      } else {
        e = FMAdds(buf_at(cb_buf[j], cb_r[j]), cb_g[j], e);
      }
      e = comb_out_g * e;
      if (lp_ramp[j]) {
        const float a = FMAdds(lp_a_old[j], fr, lp_a[j] * ft) * inv_n;
        lpv[j] = FMAdds(1.0f - a, lpv[j], a * e);
      } else {
        lpv[j] = FMAdds(lp_a[j], e, lp_1a[j] * lpv[j]);
      }
      cb_w[j] = Dec(cb_w[j], cb_mask[j]);
    }

    // Feedback matrix (VMX: multiply, then add).
    {
      const float f = mixg, nf = -mixg;
      const float a[4] = {f, nf, f, nf}, b[4] = {f, f, nf, nf};
      float v0[4], u[4], s[4];
      for (int i = 0; i < 4; ++i) v0[i] = lpv[i], u[i] = lpv[4 + i];
      const int pairs[4] = {1, 0, 3, 2}, halves[4] = {2, 3, 0, 1};
      for (int i = 0; i < 4; ++i) s[i] = v0[pairs[i]];
      for (int i = 0; i < 4; ++i) v0[i] = a[i] * s[i] + v0[i];
      for (int i = 0; i < 4; ++i) M[i] = v0[i];
      for (int i = 0; i < 4; ++i) s[i] = v0[halves[i]];
      for (int i = 0; i < 4; ++i) v0[i] = b[i] * s[i] + v0[i];
      for (int i = 0; i < 4; ++i) M[8 + i] = v0[i];
      for (int i = 0; i < 4; ++i) s[i] = u[pairs[i]];
      for (int i = 0; i < 4; ++i) u[i] = a[i] * s[i] + u[i];
      for (int i = 0; i < 4; ++i) M[4 + i] = u[i];
      for (int i = 0; i < 4; ++i) s[i] = u[halves[i]];
      for (int i = 0; i < 4; ++i) u[i] = b[i] * s[i] + u[i];
      for (int i = 0; i < 4; ++i) M[12 + i] = u[i];
      for (int i = 0; i < 4; ++i) M[16 + i] = f * u[i] + v0[i];
      for (int i = 0; i < 4; ++i) M[20 + i] = nf * v0[i] + u[i];
      for (int j = 0; j < 7; ++j) buf_set(cb_buf[j], cb_w[j], M[17 + j]);
      buf_set(cb_buf[7], cb_w[7], M[16]);
    }

    // Output.
    for (int32_t c = 0; c < ch; ++c) {
      const uint32_t o = out + (t * uint32_t(ch) + uint32_t(c)) * 4;
      const uint32_t i_addr = in + (t * uint32_t(ch) + uint32_t(c)) * 4;
      if (c >= 32 || !((1u << c) & mix_mask)) {
        SF(base, o, LF(base, i_addr));
        continue;
      }
      const int32_t k = 8 / ch;
      float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f, r10 = 0.0f, r9 = 0.0f;
      int32_t m = c, done = 0;
      if (k >= 2) {
        const int32_t pairs = ((k - 2) >> 1) + 1;
        for (int32_t p = 0; p < pairs; ++p) {
          s0 = tap[m] + s0;
          s1 = tap[m + ch] + s1;
          cb_out[m] = Dec(cb_out[m], cb_mask[m]);
          s2 = buf_at(cb_buf[m], cb_out[m]) + s2;
          const int32_t m2 = m + ch;
          cb_out[m2] = Dec(cb_out[m2], cb_mask[m2]);
          s3 = buf_at(cb_buf[m2], cb_out[m2]) + s3;
          m += 2 * ch;
        }
        done = 2 * pairs;
      }
      if (done < k) {
        cb_out[m] = Dec(cb_out[m], cb_mask[m]);
        r10 = tap[m];
        r9 = buf_at(cb_buf[m], cb_out[m]);
      }
      s1 = r10 + s1;
      s3 = r9 + s3;
      s0 = s1 + s0;
      const float sc = s3 + s2;
      if (dry == 0.0f) {
        SF(base, o, s0 + sc);
      } else {
        SF(base, o, FMAdds(LF(base, i_addr), dry, s0) + sc);
      }
    }
  }

  // Write the block's state back.
  SFs(36, lp1);
  SFs(40, lp2);
  if (biquad) {
    SFs(68, bq1);
    SFs(72, bq2);
  }
  S32(1220, pre_w);
  S32(1224, pre_r);
  if (pre_ramp) S32(1260, pre_r_old);
  S32(1436, ap1_w);
  S32(1440, ap2_w);
  S32(1444, ap1_r);
  S32(1448, ap2_r);
  S32(1364, df_w);
  for (int k = 0; k < 7; ++k) S32(1368 + 4 * k, df_tap[k]);
  for (int j = 0; j < 8; ++j) {
    S32(1228 + 4 * j, early[j]);
    S32(1264 + 4 * j, early_old[j]);
    S32(956 + 4 * j, cb_w[j]);
    S32(988 + 4 * j, cb_r[j]);
    S32(1020 + 4 * j, cb_r_old[j]);
    S32(1052 + 4 * j, cb_out[j]);
    if (j < combs) SF(base, Lb + 4 * j, lpv[j]);
  }
  for (int i = 0; i < 24; ++i) SF(base, Mb + 4 * i, M[i]);
}

DiffStats g_reverb{"sub_827A2E68"};

void ReverbDiff(PPCContext& ctx, uint8_t* base) {
  const uint32_t S = ctx.r3.u32, in = ctx.r4.u32, out = ctx.r5.u32;
  const uint32_t ch = ctx.r6.u32, N = ctx.r7.u32;
  std::vector<Region> regions;
  bool ok = true;
  auto add = [&](uint32_t addr, uint64_t size) {
    if (!addr || size > (8u << 20)) {
      ok = false;
      return;
    }
    if (size) regions.push_back({addr, uint32_t(size)});
  };
  auto mask_buf = [&](uint32_t buf_off, uint32_t mask_off) {
    add(REX_LOAD_U32(S + buf_off), (uint64_t(REX_LOAD_U32(S + mask_off)) + 1) * 4);
  };
  add(S, 1456);
  mask_buf(1084, 1216);
  mask_buf(1396, 1428);
  mask_buf(1400, 1432);
  mask_buf(1296, 1360);
  for (uint32_t j = 0; j < 8; ++j) mask_buf(724 + 4 * j, 924 + 4 * j);
  add(REX_LOAD_U32(S + 500) & ~15u, 32);
  add(REX_LOAD_U32(S + 504) & ~15u, 96);
  add(REX_LOAD_U32(S + 4), uint64_t(N) * 4);
  add(in, uint64_t(N) * ch * 4 + 16);
  add(out, uint64_t(N) * ch * 4);
  if (!ok) {
    __imp__sub_827A2E68(ctx, base);
    return;
  }
  RunAndCompare(ctx, base, g_reverb, __imp__sub_827A2E68, regions, ReverbNative);
}

}  // namespace

extern "C" REX_FUNC(sub_827A2E68) {
  // The native version keeps L (S+500) and M (S+504) as aligned float vectors.
  const bool aligned = ((REX_LOAD_U32(ctx.r3.u32 + 500) | REX_LOAD_U32(ctx.r3.u32 + 504)) & 15) == 0;
  switch (aligned ? GetMode() : Mode::kOff) {
    case Mode::kOff:
      __imp__sub_827A2E68(ctx, base);
      break;
    case Mode::kDiff:
      ReverbDiff(ctx, base);
      break;
    case Mode::kNative:
      ReverbNative(ctx, base);
      break;
  }
}
