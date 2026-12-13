// awrecomp - ReXGlue Recompiled Project

#include "generated/default/awrecomp_init.h"

#include <chrono>
#include <cstdlib>
#include <thread>

#include "awrecomp_app.h"

namespace { struct AwStartupLog { AwStartupLog() { AWLOG("main.cpp loaded"); } } g_aw_startup_log; }

// The game's D3D waits for GPU progress poll sub_82606900 in a loop. On the
// Xbox each poll pauses (db16cyc with a lowered SMT priority); recompiled, the
// loop spins a host core flat out while the GPU, the bottleneck, catches up,
// and the heat throttles the GPU further. Keep the guest logic, hang detection
// included, and sleep after every poll that keeps waiting (as XDroid360's aw-6).
// Returns 1 to keep waiting, 0 when the device is lost or hung.
extern "C" REX_FUNC(sub_82606900) {
  __imp__sub_82606900(ctx, base);
  if (ctx.r3.u32) {
    std::this_thread::sleep_for(std::chrono::microseconds(100));
  }
}

// sub_82242F90 is the D3D query GetData. The caller at 0x822711A0 spins on it
// with no pause (while (GetData(..., D3DGETDATA_FLUSH) == S_FALSE)) until the
// command processor passes the query's fence, a host core at 100% for the whole
// wait. Pause between polls there, as sub_82606900 does; the other callers poll
// once and are left alone.
extern "C" REX_FUNC(sub_82242F90) {
  const bool spin_loop = ctx.lr == 0x822711B4;
  __imp__sub_82242F90(ctx, base);
  if (spin_loop && ctx.r3.u32) {
    std::this_thread::sleep_for(std::chrono::microseconds(50));
  }
}

// The renderer setup sub_8226A398 branches on the game's antialiasing byte
// (lbz 0x82D24FB7) to draw the scene with 4x MSAA. Emulated EDRAM MSAA is the
// costliest GPU work here, so clear it as XDroid360's aw-6 does by default;
// AWRECOMP_ANTIALIASING=1 keeps the game's MSAA.
extern "C" REX_FUNC(sub_8226A398) {
  static const bool antialiasing = [] {
    const char* value = std::getenv("AWRECOMP_ANTIALIASING");
    return value && value[0] == '1';
  }();
  if (!antialiasing) {
    REX_STORE_U8(0x82D24FB7, 0);
  }
  __imp__sub_8226A398(ctx, base);
}

#if AW_NR
#include <rex/cvar.h>
REXCVAR_DEFINE_INT32(awnr_render_scale, 100, "GPU",
                     "aw-nr: scene render size in percent of the game's 960x544 (50-100)");

// Renderer init sub_8253C740(renderer, desc): desc+4/+8 is the scene render size, set to 960x544
// by sub_8248C440 (desc+12/+16 is the output size, kept). Smaller scene targets cut GPU fill and
// bandwidth (the game is GPU-bound and throttles); the game's own upscale to the output stays.
// 100 = untouched. The native-pass addresses are learned at runtime, so no address table changes.
extern "C" REX_FUNC(sub_8253C740) {
  const int32_t scale = REXCVAR_GET(awnr_render_scale);
  const uint32_t desc = ctx.r4.u32;
  if (scale >= 50 && scale < 100 && REX_LOAD_U32(desc + 4) == 960 &&
      REX_LOAD_U32(desc + 8) == 544) {
    const uint32_t width = (960u * uint32_t(scale) / 100u) & ~7u;
    const uint32_t height = (544u * uint32_t(scale) / 100u) & ~7u;
    REX_STORE_U32(desc + 4, width);
    REX_STORE_U32(desc + 8, height);
    AWLOG("aw-nr: scene render size 960x544 -> %ux%u", width, height);
  }
  __imp__sub_8253C740(ctx, base);
}
#endif

REX_DEFINE_APP(awrecomp, AwrecompApp::Create)
