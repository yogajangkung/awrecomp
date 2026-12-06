#version 450
// aw-nr native replacement of Alan Wake pixel shader 31CA70F23BE132C0 (HDR pass lighting, 7e3 RT).
// Same interface as rexglue's translation (modification 00004F000000007F): set 1 b0 system,
// b2 float constants (22 used, compacted: c0, c4..c17, c249..c255), b4 fetch constants, set 3
// textures (u, s per fetch) + samplers, interpolators r0..r6, param gen in r7.
// Line numbers in comments are the Xenos microcode instruction numbers (logs/nr4cap shaders dump).
// Dropped vs translation: 0*x=0 emulation (as awnr_fast_mul), 21-bit transcendental rounding,
// NaN-ordered max/min, explicit-gradient sampling (implicit derivatives + the same LOD bias).
layout(early_fragment_tests) in;

layout(set = 1, binding = 0, std140) uniform XeSystemConstants {
  layout(offset = 0) uint flags;
  layout(offset = 176) uvec4 texture_swizzled_signs[2];
  layout(offset = 288) vec4 color_exp_bias;
} sys;
layout(set = 1, binding = 2, std140) uniform XeFloatConstants { vec4 k[22]; } fcon;
layout(set = 1, binding = 4, std140) uniform XeFetchConstants { uvec4 f[48]; } tcon;

layout(set = 3, binding = 0) uniform texture2DArray t6u;
layout(set = 3, binding = 1) uniform texture2DArray t6s;
layout(set = 3, binding = 2) uniform texture2DArray t2u;
layout(set = 3, binding = 3) uniform texture2DArray t2s;
layout(set = 3, binding = 4) uniform texture2DArray t1u;
layout(set = 3, binding = 5) uniform texture2DArray t1s;
layout(set = 3, binding = 6) uniform texture2DArray t0u;
layout(set = 3, binding = 7) uniform texture2DArray t0s;
layout(set = 3, binding = 8) uniform texture2DArray t3u;
layout(set = 3, binding = 9) uniform texture2DArray t3s;
layout(set = 3, binding = 10) uniform texture2DArray t4u;
layout(set = 3, binding = 11) uniform texture2DArray t4s;
layout(set = 3, binding = 12) uniform texture2DArray t5u;
layout(set = 3, binding = 13) uniform texture2DArray t5s;
layout(set = 3, binding = 14) uniform texture2DArray t9u;
layout(set = 3, binding = 15) uniform texture2DArray t9s;
layout(set = 3, binding = 16) uniform texture2DArray t10u;
layout(set = 3, binding = 17) uniform texture2DArray t10s;
layout(set = 3, binding = 18) uniform texture2DArray t8u;
layout(set = 3, binding = 19) uniform texture2DArray t8s;
layout(set = 3, binding = 20) uniform texture2DArray t7u;
layout(set = 3, binding = 21) uniform texture2DArray t7s;
layout(set = 3, binding = 22) uniform sampler s6;
layout(set = 3, binding = 23) uniform sampler s2;
layout(set = 3, binding = 24) uniform sampler s1;
layout(set = 3, binding = 25) uniform sampler s0;
layout(set = 3, binding = 26) uniform sampler s3;
layout(set = 3, binding = 27) uniform sampler s4;
layout(set = 3, binding = 28) uniform sampler s5;
layout(set = 3, binding = 29) uniform sampler s9;
layout(set = 3, binding = 30) uniform sampler s10;
layout(set = 3, binding = 31) uniform sampler s8;
layout(set = 3, binding = 32) uniform sampler s7;

layout(location = 0) in vec4 xe_in_0;
layout(location = 1) in vec4 xe_in_1;
layout(location = 2) in vec4 xe_in_2;
layout(location = 3) in vec4 xe_in_3;
layout(location = 4) in vec4 xe_in_4;
layout(location = 5) in vec4 xe_in_5;
layout(location = 6) in vec4 xe_in_6;
layout(location = 0) out vec4 xe_out_0;

// Float constant cN, compacted in ascending order.
#define C0 fcon.k[0]
#define C(n) fcon.k[(n) - 3]
#define CH(n) fcon.k[(n) - 234]

uint fdw(uint slot, uint k) { uint i = slot * 6u + k; return tcon.f[i >> 2][i & 3u]; }
vec2 fsize(uint slot) {
  uint d = fdw(slot, 2u);
  return vec2(float((d & 0x1FFFu) + 1u), float(((d >> 13) & 0x1FFFu) + 1u));
}
// The translation scales coarse derivatives by exp2(lod_bias / 32 + 1): the same as a bias.
float fbias(uint slot) { return float(bitfieldExtract(int(fdw(slot, 4u)), 12, 10)) * 0.03125 + 1.0; }
uint fsigns(uint slot) {
  return (sys.texture_swizzled_signs[slot >> 4][(slot >> 2) & 3u] >> ((slot & 3u) * 8u)) & 0xFFu;
}
float gamma_decode(float v) {  // Xenos piecewise-linear gamma, as rexglue's translation
  float x = clamp(v, 0.0, 1.0);
  bool g3 = x >= 0.752941191, g1 = x >= 0.250980407, g2 = x >= 0.376470596;
  float a = g3 ? 0.0078125 : 0.00390625, b = g3 ? -1024.0 : -256.0;
  float c = g1 ? 0.001953125 : 0.0009765625, d = g1 ? -64.0 : 0.0;
  float s = g2 ? a : c, o = g2 ? b : d;
  float u = x * 261120.0 * s + o;
  return (u + trunc(u * s)) * 0.000977517106;
}
vec4 fetch_finish(uint slot, uint sg, vec4 u, vec4 s) {
  vec4 r;
  for (int i = 0; i < 4; ++i) {
    uint m = (sg >> (2 * i)) & 3u;
    r[i] = m == 0u ? u[i] : (m == 1u ? s[i] : (m == 2u ? u[i] * 2.0 - 1.0 : gamma_decode(u[i])));
  }
  return r * ldexp(1.0, bitfieldExtract(int(fdw(slot, 3u)), 13, 6));
}
// Sign selection (all-signed skips the unsigned view, any signed component needs the signed one)
// is uniform per draw, so only the views the fetch constant asks for are sampled.
#define FETCH(OUT, SLOT, TU, TS, SM, UV) { \
    uint sg_ = fsigns(SLOT); vec3 c_ = vec3(UV, 0.0); float b_ = fbias(SLOT); \
    vec4 u_ = vec4(0.0), s_ = vec4(0.0); \
    if (sg_ != 0x55u) u_ = texture(sampler2DArray(TU, SM), c_, b_); \
    if ((sg_ & ~(sg_ >> 1) & 0x55u) != 0u) s_ = texture(sampler2DArray(TS, SM), c_, b_); \
    OUT = fetch_finish(SLOT, sg_, u_, s_); }
#define UNNORM(SLOT, R) (((R) + 0.00146484375) / fsize(SLOT))
#define NORM(SLOT, R) ((R) + 0.00146484375 / fsize(SLOT))
#define SGT(a, b) mix(vec4(0.0), vec4(1.0), greaterThan(a, b))

void main() {
  vec4 r0 = xe_in_0, r1 = xe_in_1, r2 = xe_in_2, r3 = xe_in_3, r4 = xe_in_4, r5 = xe_in_5,
       r6 = xe_in_6;
  vec4 r7 = vec4(floor(gl_FragCoord.xy), 0.0, 0.0);  // param gen; only |r7.xy| is read
  vec4 r8 = vec4(0.0), r9 = vec4(0.0), r10 = vec4(0.0), r11 = vec4(0.0), r12 = vec4(0.0);
  vec4 t;
  float s;

  r5.xy = abs(r7.xy) + C0.xy;                                         // 8
  r3.y = dot(r0, C(8));                                               // 9
  r3.x = dot(r0, C(7));                                               // 10
  FETCH(t, 6u, t6u, t6s, s6, NORM(6u, r3.xy)); r4.x = t.x;            // 11
  FETCH(r9, 2u, t2u, t2s, s2, UNNORM(2u, r5.xy));                     // 12
  FETCH(r7, 1u, t1u, t1s, s1, UNNORM(1u, r5.xy));                     // 13
  FETCH(t, 0u, t0u, t0s, s0, UNNORM(0u, r5.xy)); r3.xyw = t.xyz;      // 14
  r3.z = dot(r0.xyz, r0.xyz);                                         // 15
  r8.yzw = r3.xyw + r3.xyw;                                           // 16
  r7 = r7 - r0.zzzz; r4.y = CH(249).z * r3.x;                         // 17
  r9 = r9 * CH(254).w; r4.z = CH(249).z * r3.y;                       // 18
  r9 = SGT(abs(r9), CH(250).wwww); r4.w = CH(249).z * r3.w;           // 19
  r7 = r9.xwyz * CH(255).x + abs(r7.xwyz);                            // 20
  r11 = r4 + CH(250).yzzz; r3.x = inversesqrt(abs(r3.z));             // 21
  r4.xyz = r3.x * -r0.xyz; r3.x = r11.x;                              // 22 (vector reads old r3.x)
  r7.xyz = r7.xzy + CH(249).x; r8.x = C(5).w * r3.x;                  // 23
  r9 = r8 + CH(250).xyyy; r3.x = min(r7.x, r7.y);                     // 24
  r4.w = r3.x > r7.w ? 1.0 : 0.0;                                     // 25 (+ maxs r3.x, r3.xx)
  r3.w = dot(r4.zxy, r9.wyz); r3.z = r7.w;                            // 26
  r3.y = dot(r9.wyz, C(6).zxy); r7.w = min(r3.x, r3.z);               // 27
  r5.z = r7.x > r7.y ? 1.0 : 0.0; r5.w = r7.w > r7.z ? 1.0 : 0.0;     // 28
  r3.xz = r5.z == 0.0 ? CH(252).xy : CH(252).yx;                      // 29
  r3.xz = r4.w == 0.0 ? r3.xz : CH(253).ww;                           // 30
  r3.xz = r5.w == 0.0 ? r3.xz : CH(250).xx;                           // 31
  r5.xy = r5.xy + r3.xz;                                              // 32
  FETCH(t, 3u, t3u, t3s, s3, UNNORM(3u, r5.xy)); r3.xz = t.xw;        // 33
  FETCH(r8, 4u, t4u, t4s, s4, UNNORM(4u, r5.xy));                     // 34
  FETCH(t, 5u, t5u, t5s, s5, NORM(5u, r3.yw)); r10.x = t.x;           // 35
  FETCH(r7, 9u, t9u, t9s, s9, NORM(9u, r2.xy));                       // 36
  FETCH(t, 10u, t10u, t10s, s10, NORM(10u, r2.zw)); r5.xyz = t.zyx;   // 37
  FETCH(r12, 8u, t8u, t8s, s8, NORM(8u, r1.zw));                      // 38
  FETCH(t, 7u, t7u, t7s, s7, NORM(7u, r1.xy)); r2.xyz = t.xyz;        // 39
  r10.y = -C(11).x * CH(251).w;                                       // 40
  r1.y = dot(r0.xyz, r0.xyz);                                         // 41
  r12.xyz = r12.xyz - r2.xyz;                                         // 42
  r1.x = r7.w - r5.y;                                                 // 43
  r1.z = r12.w - r5.z; r1.w = inversesqrt(abs(r1.y));                 // 44
  r0.yzw = r1.w * r0.xyz; r0.x = clamp(CH(249).y * r1.x, 0.0, 1.0);   // 45
  r0.z = dot(r0.wyz, C(9).zxy); r0.y = clamp(CH(249).y * r1.z, 0.0, 1.0);  // 46
  r0.w = r0.z * C(14).z + C(14).y;                                    // 47
  r0.xy = CH(250).xx - r0.xy;                                         // 48
  r1.xzw = r12.xyz * r0.y + r2.xyz;                                   // 49
  r2.xyz = r7.xyz - r1.xzw;                                           // 50
  r7.xyz = r2.xyz * r0.x + r1.xzw;                                    // 51
  r1.xzw = r11.yzw * r3.y - C(6).xyz;                                 // 52
  r0.x = clamp(dot(r4.zxy, r1.wxz), 0.0, 1.0); r4.z = sqrt(abs(r1.y));  // 53
  r1.x = C(13).z * C(14).x; r10.z = log2(r0.x);                       // 54
  r0.xy = r10.zx * CH(251).yx; r4.x = log2(abs(r0.w));                // 55
  r3.w = r0.z * r0.z; r4.w = exp2(r0.x);                              // 56
  r0.xz = r4.xz * CH(251).zw;                                         // 57
  r0.w = r0.y * r10.x; r0.y = exp2(r0.x);                             // 58
  r1.w = r0.z * -C(15).y; r0.y = 1.0 / r0.y;                          // 59
  r5.z = r1.x * r0.y;                                                 // 60
  r1.xyz = r8.xyz * CH(253).xyz;                                      // 61
  r2 = r8.xwzy * C(4).y;                                              // 62
  r8.xyz = r5.x * r6.xyz;                                             // 63
  r0.x = dot(r1.zxy, C(4).yyy);                                       // 64
  r1.x = clamp(dot(r9.wyz, C(6).zxy), 0.0, 1.0);                      // 65
  r5.xyw = r9.x * C(5).xyz;                                           // 66
  r5.xyw = r5.xwy * r3.x;                                             // 67
  r6.xyz = r1.x * r7.xyz;                                             // 68
  r1.xyz = r2.xwz * r7.xyz;                                           // 69
  r3.xy = r0.z * -C(11).yz; r0.z = C(14).x * r0.y;                    // 70
  r0.xyw = r0.xwz + CH(254).yzx;                                      // 71
  r10.x = min(r0.y, CH(250).x); r4.y = 1.0 / r0.x;                    // 72
  r9.xyz = r2.xwz * r4.y; r4.y = exp2(r3.x);                          // 73
  r2.xw = r10.xy * r4.wz; r4.z = exp2(r3.y);                          // 74
  r9.xyz = r9.xzy * r2.y; r4.w = exp2(r1.w);                          // 75
  r2.xyz = r2.x * r7.xyz; r4.x = exp2(r2.w);                          // 76
  r1.xyz = r9.xzy * r7.xyz + r1.xyz;                                  // 77
  r1.xyz = r8.xzy * r7.xzy + r1.xzy;                                  // 78
  r2.xyz = r6.xzy * CH(249).w + r2.xzy;                               // 79
  r1.xyz = r5.xwy * r2.xzy + r1.xzy;                                  // 80
  r2.xyz = r4.xyz * r4.w; r3.x = C(16).x * r0.w;                      // 81
  r4 = CH(250).xxxx - r4; r3.y = C(16).y * r0.w;                      // 82
  r2.xyz = r2.xzy * r3.z; r3.z = C(16).z * r0.w;                      // 83
  r3.xyz = r3.xzy * r4.w;                                             // 84
  r3 = r3.xzyw * CH(252).zzzw; r5.x = C(13).x * r0.z;                 // 85
  r0.y = r3.w + CH(252).w; r5.y = C(13).y * r0.z;                     // 86
  r0.xyz = r0.y * C(12).xyz + r5.xyz;                                 // 87
  r0.xyz = r0.xyz * C(10).xyz;                                        // 88
  r0.xyz = r0.xyz * r4.xyz + r3.xyz;                                  // 89
  r0.xyz = r2.xzy * r1.xyz + r0.xyz;                                  // 90
  r0.xyz = r0.xyz + C(17).xyz;                                        // 91
  vec4 o = vec4(r0.xyz * C(4).x, 1.0) * sys.color_exp_bias.x;         // 92 + color exp bias
  if ((sys.flags & 0x80000u) != 0u) {  // gamma render target: piecewise-linear encode
    vec3 x = clamp(o.rgb, 0.0, 1.0);
    bvec3 a = greaterThanEqual(x, vec3(0.500488758)), b = greaterThanEqual(x, vec3(0.0625610948)),
          c = greaterThanEqual(x, vec3(0.12512219));
    vec3 sa = mix(vec3(255.75), vec3(127.875), a), oa = mix(vec3(0.250980407), vec3(0.501960814), a);
    vec3 sb = mix(vec3(1023.0), vec3(511.5), b), ob = mix(vec3(0.0), vec3(0.125490203), b);
    vec3 sc = mix(sb, sa, c), oc = mix(ob, oa, c);
    o.rgb = trunc(x * sc) * 0.00392156886 + oc;
  }
  xe_out_0 = o;
}
