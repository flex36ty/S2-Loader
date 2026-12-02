"""Eden's graphics core, compiled for the console: build/eden-core/libedencore.a.

What is compiled: src/video_core (the Vulkan renderer; not the OpenGL one, the null one, or the optional screen effects), the
shader recompiler with its SPIR-V backend, sirit, and the Switch's graphics services (nvdrv, nvnflinger). The sources are
Eden's own, in ../eden-nx2, untouched; what they lack on the console is stood in for by build/eden-shim, and the libraries they
use are in build/eden-deps (tools note: fetched at the versions Eden's cpmfile.json names). The built-in shaders are made by
tools/edenshaders.py first.

    python tools/edencore.py [only-this-folder ...]     (only what changed is compiled again)
"""
import concurrent.futures
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EDEN = ROOT.parent / "eden-nx2" / "src"
B = ROOT / "build"
OUT = B / "eden-core"
OBJ = OUT / "obj"
DKP = next((d for d in (os.environ.get("DEVKITPRO", "").replace("\\", "/"), "C:/devkitPro", "/opt/devkitpro") if d and os.path.isdir(f"{d}/devkitA64")), "C:/devkitPro")
GXX = f"{DKP}/devkitA64/bin/aarch64-none-elf-g++"
AR = f"{DKP}/devkitA64/bin/aarch64-none-elf-ar"
FLAGS = ["-std=gnu++23", "-O3", "-g0", "-march=armv8.2-a+crc+crypto+lse", "-mtune=cortex-a78", "-mno-outline-atomics", "-mtp=soft", "-fPIE", "-ffunction-sections", "-fdata-sections", "-w",
         "-D__SWITCH__", "-D__SWITCH2__", "-DFMT_HEADER_ONLY=0", "-DVK_NO_PROTOTYPES", "-include", f"{B}/eden-shim/posix_more.h",
         f"-I{B}/eden-over", f"-I{EDEN}", f"-I{B}/eden-gen", f"-I{B}/eden-shim", f"-I{B}/eden-deps/vma/include", f"-I{B}/eden-deps/sirit/include", f"-I{B}/eden-deps/sirit/src",
         f"-I{B}/eden-deps/spirv-headers/include", f"-I{B}/eden-deps/vul/include", f"-I{B}/eden-deps/boost", f"-I{B}/translator/fmt/include",
         f"-I{EDEN}/../externals/stb", f"-I{EDEN}/../externals/bc_decoder", f"-I{EDEN}/../externals/FidelityFX-FSR",
         f"-I{DKP}/portlibs/switch2/include", f"-I{DKP}/libounce/include", f"-I{DKP}/portlibs/switch/include"]
PARTS = {"video_core": EDEN / "video_core", "shader_recompiler": EDEN / "shader_recompiler", "nvdrv": EDEN / "core/hle/service/nvdrv",
         "nvnflinger": EDEN / "core/hle/service/nvnflinger", "sirit": B / "eden-deps/sirit/src", "common": EDEN / "common", "bcn": EDEN / "../externals/bc_decoder", "stb": EDEN / "../externals/stb"}
PARTS["core"] = EDEN
# (the files of the emulator's core that stand on their own: its timing and counters, the window's layout, how a service reads a
# request and the base every service is built on. Its kernel, memory and system are not taken: the console's own are used.)
CORE_FILES = ["core/core_timing.cpp", "core/perf_stats.cpp", "core/frontend/emu_window.cpp", "core/frontend/framebuffer_layout.cpp", "core/hle/service/hle_ipc.cpp",
              "core/hle/service/service.cpp"]
LEFT_OUT = ("/renderer_opengl/", "/post_processing/", "/backend/glasm/", "/host1x/codecs/codec.cpp", "/present/post_process.cpp",
            "/common/android/", "/common/windows/", "/common/x64/", "/common/net/", "/common/host_memory.cpp", "/fs_android.cpp", "/zbic_compression.cpp", "/common/fiber.cpp", "/fs_symlink.cpp", "/common/heap_tracker.cpp")


def compile_one(job):
    part, base, source = job
    obj = OBJ / part / (str(source.relative_to(base)).replace("\\", "_").replace("/", "_") + ".o")
    # (a file the port needs changed is compiled from its changed copy: tools/edenover.py)
    try:
        changed = B / "eden-over" / source.resolve().relative_to(EDEN.resolve())
        if changed.is_file():
            source = changed
    except ValueError:
        pass
    if obj.is_file() and obj.stat().st_mtime > source.stat().st_mtime:
        return part, source, obj, 0, ""
    obj.parent.mkdir(parents=True, exist_ok=True)
    done = subprocess.run([GXX, "-c", *FLAGS, str(source), "-o", str(obj)], capture_output=True, text=True)
    return part, source, obj, done.returncode, done.stderr


def main():
    wanted = sys.argv[1:] or list(PARTS)
    jobs = []
    for part in wanted:
        if part == "core":  # (of the emulator's core, only these: the rest is stood in for by build/eden-glue)
            for name in CORE_FILES:
                jobs.append((part, EDEN, EDEN / name))
            continue
        base = PARTS[part]
        for source in sorted(base.rglob("*.cpp")):
            if not any(x in source.as_posix() for x in LEFT_OUT):
                jobs.append((part, base, source))
    tally, objs, shown = {}, [], 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for part, source, obj, code, said in pool.map(compile_one, jobs):
            t = tally.setdefault(part, [0, 0])
            t[1] += 1
            if code:
                if shown < 12:
                    shown += 1
                    first = next((l for l in said.splitlines() if "error" in l), said[:200])
                    print(f"  {part}: {source.name}: {first[-220:]}")
            else:
                t[0] += 1
                objs.append(obj)
    for part, (ok, n) in tally.items():
        print(f"{part}: {ok} of {n} files compiled")
    if all(ok == n for ok, n in tally.values()) and not sys.argv[1:]:
        lib = OUT / "libedencore.a"
        lib.unlink(missing_ok=True)
        # (the names in a file: there are too many for one command line on Windows)
        names = OUT / "objects.txt"
        names.write_text("\n".join(o.as_posix() for o in objs))
        subprocess.run([AR, "rcs", str(lib), f"@{names}"], check=True)
        print(f"{lib}: {lib.stat().st_size >> 20} MB, of {len(objs)} files")


if __name__ == "__main__":
    main()
