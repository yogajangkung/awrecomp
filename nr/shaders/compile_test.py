"""aw-nr: compile every technique's VS/PS of Remedy's .rfx effects from HLSL to SPIR-V (all property bits 0).

    python3 compile_test.py [GLSLC] [PLATFORM_DEFINE]   -> per-shader result + error summary in out/
"""
import concurrent.futures, glob, os, re, subprocess, sys, collections

GLSLC = sys.argv[1] if len(sys.argv) > 1 else "glslc"
PLATFORM = sys.argv[2] if len(sys.argv) > 2 else "RMD_XBOX360"
os.makedirs("out", exist_ok=True)
jobs = []
for path in sorted(glob.glob("rfx/*.rfx")):
    src = open(path, encoding="latin1").read()
    for tech, body in re.findall(r"technique\s+(\w+)\s*\{(.*?)\}", src, re.S):
        for stage, key in (("vert", "VertexShader"), ("frag", "PixelShader")):
            m = re.search(key + r"\s*=\s*(\w+)", body)
            if m:
                jobs.append((path, tech, stage, m.group(1)))

def run(job):
    path, tech, stage, entry = job
    defs = [f"-DPROPERTY{i}=0" for i in range(32)] + [f"-D{PLATFORM}",
            "-DVERTEX_SHADER" if stage == "vert" else "-DPIXEL_SHADER"]
    wrap = f"out/{os.path.basename(path)[:-4]}.{tech}.{stage}.hlsl"
    open(wrap, "w").write(f'#include <vk_compat.h>\n#include "../{path}"\n')
    out = f"out/{os.path.basename(path)[:-4]}.{tech}.{stage}.spv"
    r = subprocess.run([GLSLC, "-x", "hlsl", f"-fshader-stage={stage}", f"-fentry-point={entry}",
                        "-Iinclude", *defs, wrap, "-o", out], capture_output=True, text=True)
    return job, r.returncode, r.stderr.strip().splitlines()[:1]

ok = 0; errs = collections.Counter(); fails = []
with concurrent.futures.ThreadPoolExecutor(16) as ex:
    for (path, tech, stage, entry), rc, err in ex.map(run, jobs):
        if rc == 0: ok += 1
        else:
            msg = re.sub(r"^.*?: error: ", "", err[0] if err else "?")
            errs[re.sub(r"'[^']*'", "'X'", msg)[:90]] += 1; fails.append(f"{path} {tech} {stage}: {msg}")
print(f"{PLATFORM}: {ok}/{len(jobs)} shaders compiled")
for e, n in errs.most_common(15): print(f"{n:4d}  {e}")
open(f"out/fails_{PLATFORM}.txt", "w").write("\n".join(fails))
