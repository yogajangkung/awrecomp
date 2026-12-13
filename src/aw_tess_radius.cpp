// aw-nr: terrain tessellation radius 250 -> 150.
//
// sub_8252D148 (thread "RMD - Tessellation") culls each terrain patch: it is
// rebuilt only while |patch centre - camera| < patch radius + R, where R is the
// float at 16(r4) (250). Every surviving patch is re-packed into camera-relative
// vertices every frame (sub_8254AD00 and its siblings), the app's largest single
// CPU cost. Patches past 150 keep their coarse, untessellated geometry.
#include "awrecomp_pch.h"
#include "awrecomp_funcs.h"

#include <cstring>

namespace {
constexpr float kAwTessRadius = 150.0f;
}

extern "C" REX_FUNC(sub_8252D148) {
  const uint32_t radius_ea = ctx.r4.u32 + 16;
  const uint32_t saved = REX_LOAD_U32(radius_ea);
  float radius;
  std::memcpy(&radius, &saved, sizeof(radius));
  if (radius > kAwTessRadius) {
    uint32_t clamped;
    std::memcpy(&clamped, &kAwTessRadius, sizeof(clamped));
    REX_STORE_U32(radius_ea, clamped);
    __imp__sub_8252D148(ctx, base);
    REX_STORE_U32(radius_ea, saved);
    return;
  }
  __imp__sub_8252D148(ctx, base);
}
