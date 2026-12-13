#version 450
// aw-nr shadow atlas: atlas_copy.comp inside the open render pass (local read of the depth
// attachment, no InputAttachmentIndex after stripping, as depth_pass.frag): 2 * host depth into the
// native atlas at the resolve's destination.
layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInput depth;
layout(set = 0, binding = 2, r32f) uniform writeonly image2D dst;
layout(push_constant) uniform PC { ivec2 src_offset; ivec2 dst_offset; } pc;
void main() {
  imageStore(dst, ivec2(gl_FragCoord.xy) - pc.src_offset + pc.dst_offset,
             vec4(2.0 * subpassLoad(depth).r));
}
