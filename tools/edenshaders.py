"""Eden's built-in shaders, compiled to SPIR-V headers as its build does (src/video_core/host_shaders/CMakeLists.txt), with the
Vulkan SDK's glslangValidator: build/eden-gen/video_core/host_shaders/<name>_spv.h.

    python tools/edenshaders.py
"""
import concurrent.futures
import glob
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EDEN = ROOT.parent / "eden-nx2"
SRC = EDEN / "src" / "video_core" / "host_shaders"
OUT = ROOT / "build" / "eden-gen" / "video_core" / "host_shaders"
FSR = EDEN / "externals" / "FidelityFX-FSR" / "ffx-fsr"
TOOL = next(iter(sorted(glob.glob("C:/VulkanSDK/*/Bin/glslangValidator.exe"), reverse=True)), "glslangValidator")
VARIANTS = [("convert_msaa_to_non_msaa.frag", "sint", "isampler2DMS", "ivec4"), ("convert_msaa_to_non_msaa.frag", "uint", "usampler2DMS", "uvec4"),
            ("convert_non_msaa_to_msaa.frag", "sint", "isampler2D", "ivec4"), ("convert_non_msaa_to_msaa.frag", "uint", "usampler2D", "uvec4")]


def run(source, name, more=()):
    out = OUT / f"{name}_spv.h"
    done = subprocess.run([TOOL, "-V", "--quiet", f"-I{FSR}", "-DUseUniformBlock=1", *more, "--variable-name", f"{name.upper()}_SPV", "-o", str(out), str(source),
                           "--target-env", "spirv1.3"], capture_output=True, text=True)
    return name, done.returncode, (done.stdout + done.stderr).strip()


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    jobs = []
    for source in sorted(SRC.iterdir()):
        # (fidelityfx_fsr.frag is included by others, not compiled on its own)
        if source.suffix not in (".vert", ".frag", ".comp", ".geom") or source.name.startswith("opengl") or source.name == "fidelityfx_fsr.frag":
            continue
        jobs.append((source, source.name.replace(".", "_"), ()))
    for file, suffix, sampler, texel in VARIANTS:
        stem, ext = file.split(".")
        jobs.append((SRC / file, f"{stem}_{suffix}_{ext}", (f"-DSAMPLER_TYPE={sampler}", f"-DTEXEL_TYPE={texel}")))
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for name, code, said in pool.map(lambda j: run(*j), jobs):
            if code:
                failed += 1
                print(f"{name}: {said[:300]}")
    print(f"{len(jobs) - failed} of {len(jobs)} built-in shaders compiled to {OUT}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
