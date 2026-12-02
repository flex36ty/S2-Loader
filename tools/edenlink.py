"""A trial link of Eden's graphics core for the console, to learn what it still lacks: build/eden-glue's files are compiled, linked
with build/eden-core/libedencore.a as a port is linked (unused code dropped), and what the linker can't find is listed by area in
build/eden-core/link-missing.txt.

    python tools/edenlink.py
"""
import collections
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import edencore as e

GLUE = e.B / "eden-glue"


def main():
    out = e.OUT / "obj" / "glue"
    out.mkdir(parents=True, exist_ok=True)
    objs = []
    for source in sorted(GLUE.glob("*.cpp")):
        obj = out / (source.name + ".o")
        done = subprocess.run([e.GXX, "-c", *e.FLAGS, str(source), "-o", str(obj)], capture_output=True, text=True)
        if done.returncode:
            print(f"{source.name} doesn't compile:\n" + "\n".join(l for l in done.stderr.splitlines() if "error" in l)[:3000])
            sys.exit(1)
        objs.append(str(obj))
    dkp = e.DKP
    link = [e.GXX, "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE", "-o", str(e.OUT / "trial.elf"), *objs, str(e.OUT / "libedencore.a"),
            f"-specs={dkp}/libounce/switch.specs", f"-L{dkp}/portlibs/switch2/lib", f"-L{dkp}/portlibs/switch/lib", f"-L{dkp}/libounce/lib",
            "-Wl,--gc-sections", "-Wl,-u,nx2_eden_root", "-Wl,--unresolved-symbols=report-all", "-lvulkan", "-ldrm_nouveau", "-lstdc++", "-lm", "-lnx"]
    # (the toolchain's own files name its folder by this variable, which a shell of msys's may hold as a path Windows can't open)
    done = subprocess.run(link, capture_output=True, text=True, env={**os.environ, "DEVKITPRO": dkp, "DEVKITA64": f"{dkp}/devkitA64"})
    names = sorted(set(re.findall(r"undefined reference to `([^']+)'", done.stderr)))
    (e.OUT / "link-missing.txt").write_text("\n".join(names))
    other = [l for l in done.stderr.splitlines() if "undefined reference" not in l and "in function" not in l and "more undefined references" not in l and l.strip()]
    groups = collections.Counter()
    for n in names:
        m = re.match(r"(?:vtable for |typeinfo for |VTT for )?((?:[A-Za-z_][A-Za-z0-9_]*::){1,2})", n)
        groups[m.group(1).rstrip(":") if m else "plain C names"] += 1
    print(f"the linker {'made the program' if not done.returncode else 'stopped'}: {len(names)} names it can't find")
    for k, n in groups.most_common(40):
        print(f"  {n:4d}  {k}")
    if other:
        print("what else it said:\n  " + "\n  ".join(other[:12]))


if __name__ == "__main__":
    main()
