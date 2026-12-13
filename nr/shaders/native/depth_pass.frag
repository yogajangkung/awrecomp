#version 450
// aw-nr: the k_24_8_FLOAT depth resolve copied inside the open render pass (dynamic rendering local
// read of the depth and stencil attachments), so it does not end the pass. Same results as
// atlas_copy.comp (r32f = 2 * host depth) and depth_raw.comp (raw EDRAM word in rgba8).
// The InputAttachmentIndex decorations are stripped after compiling: with no index mapping set,
// local read maps the depth attachment to the float input and the stencil one to the uint input.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput depth;
layout(input_attachment_index = 1, set = 0, binding = 1) uniform usubpassInput stencil;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D dst_float;
layout(set = 0, binding = 3, rgba8) uniform writeonly image2D dst_raw;
layout(push_constant) uniform PC { ivec2 src_offset; uint round_to_nearest_even; } pc;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) - pc.src_offset;
  float d = subpassLoad(depth).r;
  imageStore(dst_float, p, vec4(2.0 * d));
  uint u = floatBitsToUint(d);
  uint b = u < (0x38800000u - (1u << 23))
               ? ((u & 0x7FFFFFu) | 0x800000u) >> min(112u - (u >> 23), 24u)
               : u - (111u << 23);
  if (pc.round_to_nearest_even != 0u) {
    b += 3u + ((b >> 3) & 1u);
  }
  uint word = (((b >> 3) & 0xFFFFFFu) << 8) | (subpassLoad(stencil).r & 0xFFu);
  imageStore(dst_raw, p,
             vec4(float(word & 0xFFu), float((word >> 8) & 0xFFu), float((word >> 16) & 0xFFu),
                  float(word >> 24)) / 255.0);
}
