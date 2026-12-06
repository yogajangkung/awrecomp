// aw-nr: map Remedy's DX9-style HLSL (sampler2D + tex2D) onto DX10 objects glslang compiles to Vulkan.
// Each DX9 sampler becomes a texture + sampler pair; the renderer binds both per Remedy sampler name.
#ifndef VK_COMPAT_H
#define VK_COMPAT_H
struct Sampler2D_ { Texture2D tex_; SamplerState smp_; };
struct Sampler3D_ { Texture3D tex_; SamplerState smp_; };
struct SamplerCube_ { TextureCube tex_; SamplerState smp_; };
#define sampler2D Sampler2D_
#define sampler3D Sampler3D_
#define samplerCUBE SamplerCube_
#define tex2D(S_, uv) (S_).tex_.Sample((S_).smp_, (uv))
#define tex2Dlod(S_, uv) (S_).tex_.SampleLevel((S_).smp_, (uv).xy, (uv).w)
#define tex2Dbias(S_, uv) (S_).tex_.SampleBias((S_).smp_, (uv).xy, (uv).w)
#define tex3D(S_, uv) (S_).tex_.Sample((S_).smp_, (uv))
#define texCUBE(S_, uv) (S_).tex_.Sample((S_).smp_, (uv))
#endif
