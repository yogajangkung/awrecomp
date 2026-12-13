// aw-nr only: the game's D3D state flush sends native commands instead of PM4.
//
// D3D keeps a copy of every GPU register in its device (r3 of the draw functions) and dirty
// bits that say which copies changed. At a draw it used to pack the changed ones into PM4 at
// the ring cursor (device+48), for the GPU thread to unpack again. These overrides read the
// same copies and push them to the command processor's queue (CommandProcessor::AwNrPush*).
// Functions not converted yet still write PM4: before every native command, what they wrote
// since the last one is sent first (FlushPending), so the GPU sees everything in game order.
//
// adb shell setprop debug.awnr.pm4 0     -> the game's own functions (PM4) everywhere
// adb shell setprop debug.awnr.pm4 diff  -> the game's own functions, and every converted
//                                           flush is checked against what they wrote
//                                           ([AWNR-PM4] lines in logcat)
#include "awrecomp_pch.h"
#include "awrecomp_funcs.h"
#include "aw_pm4_native.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <rex/graphics/command_processor.h>

using rex::graphics::CommandProcessor;

namespace {

// XDK D3D device fields.
constexpr uint32_t kRingCursor = 48;       // last PM4 word written
constexpr uint32_t kSegmentStart = 15136;  // first PM4 word not submitted yet
constexpr uint32_t kModeA = 10940;         // 0x80: recording for a later replay, 0x01: extents
constexpr uint32_t kModeB = 10941;         // 0x20: special submit path

enum class Mode { kOff, kNative, kDiff };

Mode GetMode() {
  static const Mode mode = [] {
    char value[PROP_VALUE_MAX] = {};
    __system_property_get("debug.awnr.pm4", value);
    if (value[0] == '0') return Mode::kOff;
    if (std::strcmp(value, "diff") == 0) return Mode::kDiff;
    if (value[0] == '1') return Mode::kNative;
    // The game's 4x MSAA does not fit EDRAM in one tile: D3D records the scene and replays it per
    // tile (predicated tiling), which the native queue does not handle yet (crash in the draw
    // extent estimator on garbage fetch constants). Keep the ring path then.
    const char* aa = std::getenv("AWRECOMP_ANTIALIASING");
    if (aa && aa[0] == '1') return Mode::kOff;
    return Mode::kNative;
  }();
  return mode;
}

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  __android_log_vprint(ANDROID_LOG_INFO, "AWNR-PM4", fmt, args);
  va_end(args);
}

bool Recording(uint8_t* base, uint32_t device) {
  return (REX_LOAD_U8(device + kModeA) & 0x80) || (REX_LOAD_U8(device + kModeB) & 0x20);
}

// One run of set mask bits (most significant bit first) at a time: bit i is the unit
// [first + i * unit, first + (i + 1) * unit) of registers, with values at copy + i * unit * 4.
template <typename F>
void ForEachRun(uint64_t mask, F&& f) {
  int i = 0;
  while (i < 64) {
    if (!((mask >> (63 - i)) & 1)) {
      ++i;
      continue;
    }
    int j = i;
    while (j < 64 && ((mask >> (63 - j)) & 1)) {
      ++j;
    }
    f(uint32_t(i), uint32_t(j - i));
    i = j;
  }
}

// Expected (register, value) writes of a masked flush, for the diff check.
void ExpectRuns(uint8_t* base, std::vector<uint32_t>& out, uint64_t mask, uint32_t first,
                uint32_t copy, uint32_t unit) {
  ForEachRun(mask, [&](uint32_t i, uint32_t n) {
    for (uint32_t k = 0; k < n * unit; ++k) {
      out.push_back(first + i * unit + k);
      out.push_back(REX_LOAD_U32(copy + (i * unit + k) * 4));
    }
  });
}

void PushRuns(CommandProcessor* cp, uint64_t mask, uint32_t first, uint32_t copy, uint32_t unit) {
  ForEachRun(mask, [&](uint32_t i, uint32_t n) {
    cp->AwNrPushRegsGuest(first + i * unit, copy + i * unit * 4, n * unit);
  });
}

// Register writes in PM4 the game wrote to [start, end): type 0 and type 2 only. False if
// anything else is there.
bool DecodeRegisterWrites(uint8_t* base, uint32_t start, uint32_t end,
                          std::vector<uint32_t>& out) {
  uint32_t p = start;
  while (p < end) {
    const uint32_t header = REX_LOAD_U32(p);
    p += 4;
    switch (header >> 30) {
      case 0: {
        const uint32_t count = ((header >> 16) & 0x3FFF) + 1;
        const uint32_t first = header & 0x7FFF;
        const bool one_register = (header >> 15) & 1;
        for (uint32_t k = 0; k < count; ++k, p += 4) {
          out.push_back(one_register ? first : first + k);
          out.push_back(REX_LOAD_U32(p));
        }
      } break;
      case 2:
        break;
      default:
        return false;
    }
  }
  return p == end;
}

struct DiffStats {
  const char* name;
  uint64_t calls = 0, checked = 0, skipped = 0, mismatches = 0;
};

// Runs the game's function, then compares what it wrote with what the native one would send.
template <typename Expect>
void RunAndCompare(PPCContext& ctx, uint8_t* base, DiffStats& stats, void (*original)(PPCContext&, uint8_t*),
                   Expect&& expect) {
  const uint32_t device = ctx.r3.u32;
  std::vector<uint32_t> expected;
  expect(expected);
  const uint32_t segment = REX_LOAD_U32(device + kSegmentStart);
  const uint32_t before = REX_LOAD_U32(device + kRingCursor);
  original(ctx, base);
  const uint32_t after = REX_LOAD_U32(device + kRingCursor);
  ++stats.calls;
  std::vector<uint32_t> written;
  if (REX_LOAD_U32(device + kSegmentStart) != segment || after < before ||
      !DecodeRegisterWrites(base, before + 4, after + 4, written)) {
    ++stats.skipped;
  } else {
    ++stats.checked;
    if (written != expected) {
      if (++stats.mismatches <= 8) {
        Log("%s MISMATCH: game wrote %zu registers, native %zu", stats.name, written.size() / 2,
            expected.size() / 2);
        for (size_t k = 0; k + 1 < std::max(written.size(), expected.size()) && k < 16; k += 2) {
          Log("  [%zu] game %04X=%08X native %04X=%08X", k / 2,
              k + 1 < written.size() ? written[k] : 0, k + 1 < written.size() ? written[k + 1] : 0,
              k + 1 < expected.size() ? expected[k] : 0,
              k + 1 < expected.size() ? expected[k + 1] : 0);
        }
      }
    }
  }
  if ((stats.calls & 0x3FFF) == 0) {
    Log("%s calls=%llu checked=%llu skipped=%llu mismatches=%llu", stats.name,
        (unsigned long long)stats.calls, (unsigned long long)stats.checked,
        (unsigned long long)stats.skipped, (unsigned long long)stats.mismatches);
  }
}

// The fetch constant flush ends with this write in its usual path (three registers at 0x5000).
constexpr uint32_t kFetchTail[] = {0x5000, 0, 0x5001, 0x00025000, 0x5002, 0};

DiffStats g_regs_stats{"sub_822624A0 registers"};
DiffStats g_alu_stats{"sub_822AD928 alu constants"};
DiffStats g_fetch_stats{"sub_822629B0 fetch constants"};
uint64_t g_draws = 0, g_draw_fallbacks = 0;

}  // namespace

CommandProcessor* AwPm4Native(uint8_t* base, uint32_t device) {
  if (GetMode() != Mode::kNative || Recording(base, device)) {
    return nullptr;
  }
  return CommandProcessor::AwNrInstance();
}

void AwPm4FlushPending(uint8_t* base, CommandProcessor* cp, uint32_t device) {
  cp->AwNrFlushGuestPm4(REX_LOAD_U32(device + kSegmentStart),
                        REX_LOAD_U32(device + kRingCursor) + 4);
}

bool AwPm4DrawNative(uint8_t* base, uint32_t device) {
  return AwPm4Native(base, device) && !(REX_LOAD_U8(device + kModeA) & 0x01);
}

// Words a converted draw function computed for VGT_INDX_OFFSET and DRAW_INDX, in the layout the
// game would have written them: [type 0, 0x2102][offset][DRAW_INDX header][viz][initiator]
// ([dma base][dma size]).
void AwPm4EmitDraw(uint8_t* base, uint32_t device, const uint32_t* w, uint32_t n) {
  CommandProcessor* cp = CommandProcessor::AwNrInstance();
  AwPm4FlushPending(base, cp, device);
  ++g_draws;
  const bool layout_ok = n >= 5 && w[0] == 0x00002102 && (w[2] & 0xC000FF00) == 0xC0002200 &&
                         n == 3 + ((w[2] >> 16) & 0x3FFF) + 1 &&
                         (n == 5 || n == 7);
  if (!layout_ok) {
    // Not the layout above: send the words as the game would have written them.
    ++g_draw_fallbacks;
    std::vector<uint32_t> be(w, w + n);
    for (uint32_t& word : be) word = __builtin_bswap32(word);
    cp->AwNrPush(CommandProcessor::kAwNrCmdPm4, be.data(), n);
    if (g_draw_fallbacks <= 8) {
      Log("draw with unexpected words (%u), sent as PM4", n);
    }
    return;
  }
  cp->AwNrPushReg(0x2102, w[1]);
  CommandProcessor::AwNrDraw draw{};
  draw.viz_query = w[3];
  draw.initiator = w[4];
  if (n == 7) {
    draw.dma_base = w[5];
    draw.dma_size = w[6];
  }
  draw.predicated = w[2] & 1;
  cp->AwNrPushDraw(draw);
}

// Registers: r4 = dirty mask, r5 = first register, r6 = copy in the device.
extern "C" REX_FUNC(sub_822624A0) {
  const uint32_t device = ctx.r3.u32;
  if (GetMode() == Mode::kDiff) {
    const uint64_t mask = ctx.r4.u64;
    const uint32_t first = ctx.r5.u32, copy = ctx.r6.u32;
    RunAndCompare(ctx, base, g_regs_stats, __imp__sub_822624A0,
                  [&](std::vector<uint32_t>& e) { ExpectRuns(base, e, mask, first, copy, 1); });
    return;
  }
  CommandProcessor* cp = AwPm4Native(base, device);
  if (!cp) {
    __imp__sub_822624A0(ctx, base);
    return;
  }
  AwPm4FlushPending(base, cp, device);
  PushRuns(cp, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, 1);
  ctx.r3.u64 = device;
}

// ALU constants: r4 = dirty mask (one bit per 4 constants), r5 = first register, r6 = copy.
extern "C" REX_FUNC(sub_822AD928) {
  const uint32_t device = ctx.r3.u32;
  if (GetMode() == Mode::kDiff) {
    const uint64_t mask = ctx.r4.u64;
    const uint32_t first = ctx.r5.u32, copy = ctx.r6.u32;
    RunAndCompare(ctx, base, g_alu_stats, __imp__sub_822AD928,
                  [&](std::vector<uint32_t>& e) { ExpectRuns(base, e, mask, first, copy, 16); });
    return;
  }
  CommandProcessor* cp = AwPm4Native(base, device);
  if (!cp) {
    __imp__sub_822AD928(ctx, base);
    return;
  }
  AwPm4FlushPending(base, cp, device);
  PushRuns(cp, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, 16);
  ctx.r3.u64 = device;
}

// Fetch constants: r4 = dirty mask (one bit per fetch constant of 6 registers at 0x4800, copy at
// device+1152).
extern "C" REX_FUNC(sub_822629B0) {
  const uint32_t device = ctx.r3.u32;
  if (GetMode() == Mode::kDiff) {
    const uint64_t mask = ctx.r4.u64;
    RunAndCompare(ctx, base, g_fetch_stats, __imp__sub_822629B0, [&](std::vector<uint32_t>& e) {
      ExpectRuns(base, e, mask, 0x4800, device + 1152, 6);
      e.insert(e.end(), std::begin(kFetchTail), std::end(kFetchTail));
    });
    return;
  }
  CommandProcessor* cp = AwPm4Native(base, device);
  if (!cp) {
    __imp__sub_822629B0(ctx, base);
    return;
  }
  AwPm4FlushPending(base, cp, device);
  PushRuns(cp, ctx.r4.u64, 0x4800, device + 1152, 6);
  cp->AwNrPushReg(0x5000, 0);
  cp->AwNrPushReg(0x5001, 0x00025000);
  cp->AwNrPushReg(0x5002, 0);
  ctx.r3.u64 = device;
}
