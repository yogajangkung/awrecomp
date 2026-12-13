#!/usr/bin/env python3
"""Write src/aw_hot_locals.cpp: copies of hot recompiled leaf functions whose volatile guest
registers (ctx.r0-r13, ctx.f0-f13, ctx.vN) live in C++ locals instead of the PPCContext.

The generated code loads and stores ctx for every guest instruction; in a leaf function (no
guest calls) nothing else can look at those registers until it returns, so each copy reads
them into locals at entry and writes them all back before every return: the same guest
state as the generated function, with the per-instruction memory traffic gone.

The copies are strong definitions of sub_XXXXXXXX, so they win over the generated weak
ones at link time (as the hooks in main.cpp do). Rerun after every codegen:
    tools/localize_hot.py 8254AD00 8254B088
"""
import collections
import glob
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "src" / "aw_hot_locals.cpp"
# Guest registers a function may keep in the context only (stack pointer, TOC, small data).
KEEP_IN_CTX = {"r1", "r2", "r13"}


def function_body(name):
    head = f"DEFINE_REX_FUNC({name}) {{"
    for path in sorted(glob.glob(str(ROOT / "generated/default/awrecomp_recomp.*.cpp"))):
        lines = Path(path).read_text().split("\n")
        for i, line in enumerate(lines):
            if line == head:
                for j in range(i + 1, len(lines)):
                    if lines[j] == "}":
                        return lines[i + 1:j]
    sys.exit(f"{name}: not found in generated/default")


def localize(addr):
    name = f"sub_{addr.upper()}"
    body = function_body(name)
    text = "\n".join(body)
    if re.search(r"\b(__imp__)?sub_[0-9A-F]{8}\(ctx|PPC_CALL|ctx\.ctr\.u32\)\(|->\w+\(ctx", text):
        sys.exit(f"{name}: calls other guest code, not a leaf function")
    regs = sorted(set(re.findall(r"\bctx\.([rfv]\d+)\b", text)) - KEEP_IN_CTX,
                  key=lambda r: (r[0], int(r[1:])))
    for r in regs:
        n = int(r[1:])
        if r[0] in "rf" and n > 13:
            sys.exit(f"{name}: ctx.{r} is a non-volatile register, expected as a local already")
    out = []
    for line in body:
        line = re.sub(r"\bctx\.([rfv]\d+)\b",
                      lambda m: m.group(0) if m.group(1) in KEEP_IN_CTX else f"l_{m.group(1)}",
                      line)
        if "ppc_trap(ctx" in line:
            # A trap hands the whole context to the runtime: give it the current registers.
            sync = " ".join(f"ctx.{r} = l_{r};" for r in regs)
            line = re.sub(r"(ppc_trap\(ctx[^;]*;)", lambda m: "{ " + sync + " " + m.group(1) + " }", line)
        elif re.search(r"\(ctx[,)]|&ctx\b", line):
            sys.exit(f"{name}: passes the context to {line.strip()!r}, not handled")
        if line.strip() == "return;":
            indent = line[:len(line) - len(line.lstrip())]
            out.extend(f"{indent}ctx.{r} = l_{r};" for r in regs)
        out.append(line)
        if line.strip() == "REX_FUNC_PROLOGUE();":
            for r in regs:
                kind = "PPCVRegister" if r[0] == "v" else "PPCRegister"
                out.append(f"\t{kind} l_{r} = ctx.{r};")
    if not any(l.strip() == "return;" for l in body) or body[-1].strip() != "return;":
        sys.exit(f"{name}: does not end in return;, write-back placement unsure")
    return name, regs, out


SAT = re.compile(r"^(\s*)l_(v\d+)\.(u16|u8)\[(\d+)\] = l_(v\d+)\.(u32|u16)\[(\d+)\] > (0xFFFF|0xFF) "
                 r"\? \8 : \((uint16_t|uint8_t)\)l_\5\.\6\[\7\];$")


def neon_pack(lines, i):
    """vpkuwus128 / vpkuhus128 as emitted (one saturating lane copy per line) -> uqxtn.
    Returns (replacement, lines consumed) or None. Unsigned saturation of the unsigned source
    lane to the narrow lane is exactly what vqmovn_u32 / vqmovn_u16 do."""
    m = SAT.match(lines[i])
    if not m:
        return None
    wide = m.group(6)
    n = 8 if wide == "u32" else 16
    half = n // 2
    if i + n > len(lines):
        return None
    lanes = {}
    for line in lines[i:i + n]:
        mm = SAT.match(line)
        if not mm or mm.group(2) != m.group(2) or mm.group(6) != wide:
            return None
        lanes[int(mm.group(4))] = (mm.group(5), int(mm.group(7)))
    if sorted(lanes) != list(range(n)):
        return None
    hi = {lanes[half + k][0] for k in range(half)}
    lo = {lanes[k][0] for k in range(half)}
    if len(hi) != 1 or len(lo) != 1 or any(lanes[half + k][1] != k or lanes[k][1] != k
                                             for k in range(half)):
        return None
    dst, a, b = m.group(2), hi.pop(), lo.pop()
    if dst in (a, b):
        return None  # sequential in-place lane writes: keep the generated order of effects
    ind = m.group(1)
    if wide == "u32":
        rep = (f"{ind}vst1q_u16(l_{dst}.u16, vcombine_u16(vqmovn_u32(vld1q_u32(l_{b}.u32)), "
               f"vqmovn_u32(vld1q_u32(l_{a}.u32))));  // neon: vpkuwus")
    else:
        rep = (f"{ind}vst1q_u8(l_{dst}.u8, vcombine_u8(vqmovn_u16(vld1q_u16(l_{b}.u16)), "
               f"vqmovn_u16(vld1q_u16(l_{a}.u16))));  // neon: vpkuhus")
    return [rep], n


D3D16 = re.compile(r"^(\s*)temp\.f32 = 3\.0f;$")


def neon_unpack16(lines, i):
    """vupkd3d128 type 16 (four sign-extended shorts added to the bits of 3.0f) -> one vector add."""
    if i + 12 > len(lines) or not D3D16.match(lines[i]):
        return None
    dst = src = None
    seen = set()
    for k in range(4):
        a, b, c = lines[i + 3 * k:i + 3 * k + 3]
        if not D3D16.match(a):
            return None
        mb = re.match(r"^\s*temp\.s32 \+= l_(v\d+)\.s16\[(\d)\];$", b)
        mc = re.match(r"^\s*l_(v\d+)\.f32\[(\d)\] = temp\.f32;$", c)
        if not mb or not mc or mb.group(2) != mc.group(2):
            return None
        if (src or mb.group(1)) != mb.group(1) or (dst or mc.group(1)) != mc.group(1):
            return None
        src, dst = mb.group(1), mc.group(1)
        seen.add(int(mb.group(2)))
    if seen != {0, 1, 2, 3} or dst == src:
        return None
    ind = D3D16.match(lines[i]).group(1)
    return [f"{ind}vst1q_s32(l_{dst}.s32, vaddq_s32(vdupq_n_s32(0x40400000), "
            f"vmovl_s16(vld1_s16(l_{src}.s16))));  // neon: vupkd3d 16"], 12


def peephole(body):
    out, i, hits = [], 0, collections.Counter()
    while i < len(body):
        for rule in (neon_pack, neon_unpack16):
            r = rule(body, i)
            if r:
                out.extend(r[0])
                i += r[1]
                hits[r[0][0].split("// neon: ")[1]] += 1
                break
        else:
            out.append(body[i])
            i += 1
    return out, hits


def main():
    addrs = sys.argv[1:]
    if not addrs:
        sys.exit(__doc__)
    parts = [
        "// Generated by tools/localize_hot.py from generated/default - do not edit, rerun it.",
        "// aw-nr only: hot leaf functions with their volatile guest registers in locals.",
        "#include \"awrecomp_pch.h\"",
        "#include \"awrecomp_funcs.h\"",
        "#include <arm_neon.h>",
        "#include <sys/system_properties.h>",
        "",
        "// A/B switch: `adb shell setprop debug.awnr.hot_off 1` runs the generated functions instead.",
        "static const bool g_aw_hot_off = [] {",
        "  char value[PROP_VALUE_MAX] = {};",
        "  return __system_property_get(\"debug.awnr.hot_off\", value) > 0 && value[0] == '1';",
        "}();",
        "",
    ]
    for addr in addrs:
        name, regs, body = localize(addr)
        body, hits = peephole(body)
        parts.append(f"// {name}: {len(regs)} registers in locals: {' '.join(regs)}")
        parts.append(f"extern \"C\" REX_FUNC({name}) {{")
        parts.append(f"\tif (g_aw_hot_off) {{ __imp__{name}(ctx, base); return; }}")
        parts.extend(body)
        parts.append("}")
        parts.append("")
        print(f"{name}: {len(regs)} registers localized, NEON rewrites {dict(hits)}")
    OUT.write_text("\n".join(parts))
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
