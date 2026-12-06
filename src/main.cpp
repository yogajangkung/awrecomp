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

REX_DEFINE_APP(awrecomp, AwrecompApp::Create)
