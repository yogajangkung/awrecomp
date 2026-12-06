#version 450
// aw-nr: copy the color attachment IDX of the open render pass (read from tile memory, dynamic
// rendering local read) into a native texture image, so the resolve does not end the pass.
// Built per IDX 0-3 and FMT: rgba16f, rgba8, r16f.
layout(input_attachment_index = IDX, set = 0, binding = 0) uniform subpassInput src;
layout(set = 0, binding = 1, FMT) uniform writeonly image2D dst;
layout(push_constant) uniform PC { ivec2 src_offset; } pc;
void main() {
  imageStore(dst, ivec2(gl_FragCoord.xy) - pc.src_offset, subpassLoad(src));
}
