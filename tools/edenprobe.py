"""The first console test of Eden's graphics core, as a homebrew program of its own: build/eden-probe/out/eden-probe.nro.

build/eden-probe/main.cpp is compiled with build/eden-glue's stand-ins (not root.cpp, which is the trial link's) and linked with
build/eden-core/libedencore.a. The program makes Eden's system, window and Vulkan renderer with no game, and writes what
happened to sdmc:/nx2-relink/eden-probe/log.txt.

    python tools/edenprobe.py
"""
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import edencore as e

PROBE = e.B / "eden-probe"


def main():
    out = PROBE / "obj"
    out.mkdir(parents=True, exist_ok=True)
    (PROBE / "out").mkdir(exist_ok=True)
    sources = [s for s in sorted((e.B / "eden-glue").glob("*.cpp")) if s.name != "root.cpp"] + [PROBE / "main.cpp"]
    objs = []
    for source in sources:
        obj = out / (source.name + ".o")
        done = subprocess.run([e.GXX, "-c", *e.FLAGS, f"-I{e.B}/eden-glue", str(source), "-o", str(obj)], capture_output=True, text=True)
        if done.returncode:
            sys.exit(f"{source.name} doesn't compile:\n" + "\n".join(l for l in done.stderr.splitlines() if "error" in l)[:3000])
        objs.append(str(obj))
    # (the console's own calls, in C: its header and Eden's can't be had in one file)
    obj = out / "console.c.o"
    done = subprocess.run([e.GXX.replace("g++", "gcc"), "-c", "-O2", "-march=armv8-a+crc+crypto", "-mtp=soft", "-fPIE", "-D__SWITCH__", "-D__SWITCH2__",
                           f"-I{e.DKP}/libounce/include", str(PROBE / "console.c"), "-o", str(obj)], capture_output=True, text=True)
    if done.returncode:
        sys.exit("console.c doesn't compile:" + chr(10) + done.stderr[:2000])
    objs.append(str(obj))
    dkp = e.DKP
    env = {**os.environ, "DEVKITPRO": dkp, "DEVKITA64": f"{dkp}/devkitA64"}
    elf = PROBE / "eden-probe.elf"
    link = [e.GXX, "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE", "-o", str(elf), *objs, str(e.OUT / "libedencore.a"),
            f"-specs={dkp}/libounce/switch.specs", f"-L{dkp}/portlibs/switch2/lib", f"-L{dkp}/portlibs/switch/lib", f"-L{dkp}/libounce/lib",
            "-Wl,--gc-sections", f"-Wl,-Map,{PROBE / 'eden-probe.map'}", "-lvulkan", "-ldrm_nouveau", "-lstdc++", "-lm", "-lnx"]
    done = subprocess.run(link, capture_output=True, text=True, env=env)
    if done.returncode:
        names = sorted(set(re.findall(r"undefined reference to `([^']+)'", done.stderr)))
        other = [l for l in done.stderr.splitlines() if "undefined reference" not in l and "in function" not in l and l.strip()]
        sys.exit(f"it doesn't link: {len(names)} names not found\n  " + "\n  ".join(n[:150] for n in names[:40]) + "\n" + "\n".join(other[:10]))
    nacp = PROBE / "eden-probe.nacp"
    subprocess.run([f"{dkp}/tools/bin/nacptool", "--create", "Eden Probe", "nx2-relink", "0.1", str(nacp)], check=True, env=env)
    nro = PROBE / "out" / "eden-probe.nro"
    subprocess.run([f"{dkp}/tools/bin/elf2nro", str(elf), str(nro), f"--nacp={nacp}"], check=True, env=env)
    print(f"{nro}: {nro.stat().st_size >> 10} KB")


if __name__ == "__main__":
    main()
