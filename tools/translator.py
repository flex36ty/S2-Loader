"""The shader translator, built for the console as a library a port is linked with: build/translator/libnx2translate.a.

build/translator holds the recompiler's source as build/hades-shaders/build-translator.sh lays it out (shader_recompiler,
common, fmt, boost), and the port's own two files: nx2_translate.cpp (a compiled shader in, text out) and nx2_fit.cpp (what
tools/shaders.py's fit() does to that text). tools/build.py links the library when it is there.

    python tools/translator.py            (only what changed is compiled again)
"""
import concurrent.futures
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "build" / "translator"
OBJ = SRC / "obj"
# (the variable may hold a path of msys's, which this Python can't open: the first place that has the compiler's folder)
DKP = next((d for d in (os.environ.get("DEVKITPRO", "").replace("\\", "/"), "C:/devkitPro", "/opt/devkitpro") if d and os.path.isdir(f"{d}/devkitA64")), "C:/devkitPro")
GXX = f"{DKP}/devkitA64/bin/aarch64-none-elf-g++"
AR = f"{DKP}/devkitA64/bin/aarch64-none-elf-ar"
FLAGS = ["-std=gnu++23", "-O2", "-g0", "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE", "-ffunction-sections", "-fdata-sections",
         "-D__SWITCH__", "-D__SWITCH2__", "-DFMT_HEADER_ONLY=0", "-w", f"-I{SRC}", f"-I{SRC}/boost", f"-I{SRC}/fmt/include",
         f"-I{DKP}/libounce/include", f"-I{DKP}/portlibs/switch2/include", f"-I{DKP}/portlibs/switch/include"]


def compile_one(source):
    obj = OBJ / (str(source.relative_to(SRC)).replace("\\", "_").replace("/", "_") + ".o")
    if obj.is_file() and obj.stat().st_mtime > source.stat().st_mtime:
        return source, obj, 0, ""
    done = subprocess.run([GXX, "-c", *FLAGS, str(source), "-o", str(obj)], capture_output=True, text=True)
    return source, obj, done.returncode, done.stderr


def main():
    OBJ.mkdir(parents=True, exist_ok=True)
    sources = [p for p in (SRC / "shader_recompiler").rglob("*.cpp") if "/backend/spirv/" not in p.as_posix() and "/backend/glasm/" not in p.as_posix()]
    sources += [SRC / "fmt" / "src" / "format.cc", SRC / "nx2_translate.cpp", SRC / "nx2_fit.cpp"]
    objs, failed = [], 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for source, obj, code, said in pool.map(compile_one, sources):
            objs.append(obj)
            if code:
                failed += 1
                if failed <= 3:
                    print(f"{source.relative_to(SRC)}:\n" + "\n".join(l for l in said.splitlines() if "error" in l)[:1500])
    if failed:
        sys.exit(f"{failed} of {len(sources)} files didn't compile")
    lib = SRC / "libnx2translate.a"
    lib.unlink(missing_ok=True)
    subprocess.run([AR, "rcs", str(lib), *map(str, objs)], check=True)
    print(f"{lib}: {lib.stat().st_size >> 10} KB, of {len(objs)} files")


if __name__ == "__main__":
    main()
