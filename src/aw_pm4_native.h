// aw-nr only: shared by src/aw_pm4_native.cpp and the generated src/aw_pm4_draws.cpp.
#pragma once
#include <cstdint>

namespace rex::graphics {
class CommandProcessor;
}

// The command processor when the device may send native commands now (aw-nr native mode, D3D
// not recording for a replay), else nullptr.
rex::graphics::CommandProcessor* AwPm4Native(uint8_t* base, uint32_t device);
// Same, and the draw is not on the screen-extents path.
bool AwPm4DrawNative(uint8_t* base, uint32_t device);
// Sends the PM4 written since the last native command, so the order stays.
void AwPm4FlushPending(uint8_t* base, rex::graphics::CommandProcessor* cp, uint32_t device);
// VGT_INDX_OFFSET + DRAW_INDX from the words a converted draw function computed.
void AwPm4EmitDraw(uint8_t* base, uint32_t device, const uint32_t* words, uint32_t count);
