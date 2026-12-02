"""Whether a homebrew program on the console can hear of writes to its own memory, as a program of its own:
build/fault-probe/out/fault-probe.nro (build/fault-probe/main.c has the story).

    python tools/faultprobe.py
"""
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import edencore as e

PROBE = e.B / "fault-probe"


def main():
    (PROBE / "obj").mkdir(parents=True, exist_ok=True)
    (PROBE / "out").mkdir(exist_ok=True)
    dkp = e.DKP
    env = {**os.environ, "DEVKITPRO": dkp, "DEVKITA64": f"{dkp}/devkitA64"}
    gcc = e.GXX.replace("g++", "gcc")
    arch = ["-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE"]
    obj = PROBE / "obj" / "main.c.o"
    done = subprocess.run([gcc, "-c", "-O2", "-g", "-Wall", *arch, "-D__SWITCH__", "-D__SWITCH2__", f"-I{dkp}/libounce/include", str(PROBE / "main.c"), "-o", str(obj)],
                          capture_output=True, text=True, env=env)
    if done.returncode:
        sys.exit("main.c doesn't compile:\n" + done.stderr[:4000])
    if done.stderr.strip():
        print(done.stderr[:2000])
    elf = PROBE / "fault-probe.elf"
    done = subprocess.run([gcc, *arch, "-o", str(elf), str(obj), f"-specs={dkp}/libounce/switch.specs", f"-L{dkp}/libounce/lib", "-Wl,--gc-sections",
                           "-Wl,--wrap=__libnx_exception_entry", f"-Wl,-Map,{PROBE / 'fault-probe.map'}", "-lnx"], capture_output=True, text=True, env=env)
    if done.returncode:
        sys.exit("it doesn't link:\n" + done.stderr[:4000])
    nacp = PROBE / "fault-probe.nacp"
    subprocess.run([f"{dkp}/tools/bin/nacptool", "--create", "Fault Probe", "nx2-relink", "0.1", str(nacp)], check=True, env=env)
    nro = PROBE / "out" / "fault-probe.nro"
    subprocess.run([f"{dkp}/tools/bin/elf2nro", str(elf), str(nro), f"--nacp={nacp}"], check=True, env=env)
    print(f"{nro}: {nro.stat().st_size >> 10} KB")


if __name__ == "__main__":
    main()
