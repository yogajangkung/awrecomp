#version 450
// aw-nr: copy the color attachment IDX of the open render pass (read from tile memory, dynamic
// rendering local read) into a native texture image, so the resolve does not end the pass.
// Built per IDX 0-3 and FMT: rgba16f, rgba8, r16f; SNORM32 as in color_copy.comp.
layout(input_attachment_index = IDX, set = 0, binding = 0) uniform subpassInput src;
layout(set = 0, binding = 1, FMT) uniform writeonly image2D dst;
layout(push_constant) uniform PC { ivec2 src_offset; } pc;
#ifdef F7E3
// k_2_10_10_10_FLOAT target (host rgba16f): the guest resolve stores it in EDRAM as 7e3 (xenia
// UnclampedFloat32To7e3: NClamp to [0, 31.875], round to nearest even) and 2-bit unorm alpha,
// then reads it back (Float7e3To32, alpha / 3). Same steps here, so the copy is bit-exact.
uint F32To7e3(float f) {
  f = isnan(f) ? 0.0 : clamp(f, 0.0, 31.875);
  uint u = floatBitsToUint(f);
  uint b = u < 0x3E800000u ? ((u & 0x7FFFFFu) | 0x800000u) >> min(125u - (u >> 23), 24u)
                           : u - (124u << 23);
  return ((b + 0x7FFFu + ((b >> 16) & 1u)) >> 16) & 0x3FFu;
}
float F7e3To32(uint v) {
  uint e = (v >> 7) & 7u, m = v & 0x7Fu;
  if (e == 0u) {
    if (m == 0u) return 0.0;
    uint msb = uint(findMSB(m));
    e = msb - 6u;
    m = m << (7u - msb);
  }
  return uintBitsToFloat(bitfieldInsert(m, e + 124u, 7, 8) << 16);
}
vec4 Through7e3(vec4 c) {
  float a = isnan(c.a) ? 0.0 : clamp(c.a, 0.0, 1.0);
  return vec4(F7e3To32(F32To7e3(c.r)), F7e3To32(F32To7e3(c.g)), F7e3To32(F32To7e3(c.b)),
              float(uint(a * 3.0 + 0.5)) / 3.0);
}
#endif
void main() {
  vec4 c = subpassLoad(src);
#ifdef SNORM32
  c = max(roundEven(clamp(c, -1.0, 1.0) * 32767.0) * (32.0 / 32767.0), vec4(-1.0));
#endif
#ifdef F7E3
  c = Through7e3(c);
#endif
#ifdef UNORM10
  // k_2_10_10_10 destination (front buffer): saturate(c) * 1023 + 0.5, alpha already k / 3.
  c.rgb = floor(clamp(c.rgb, 0.0, 1.0) * 1023.0 + 0.5) / 1023.0;
#endif
  imageStore(dst, ivec2(gl_FragCoord.xy) - pc.src_offset, c);
}
