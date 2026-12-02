"""What the console's Vulkan driver can't take, as a homebrew program of its own: build/gpu-probe/out/gpu-probe.nro.

build/gpu-probe/main.c is compiled alone (no game, no emulator) and linked with the console's Vulkan. Its shaders
(build/gpu-probe/*.vert, *.frag) are made into SPIR-V by the Vulkan SDK's glslc and put in shaders.h.

    python tools/gpuprobe.py
"""
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import edencore as e

PROBE = e.B / "gpu-probe"
GLSLC = "C:/VulkanSDK/1.4.363.0/Bin/glslc.exe"


def main():
    (PROBE / "obj").mkdir(parents=True, exist_ok=True)
    (PROBE / "out").mkdir(exist_ok=True)
    lines = ["// (made by tools/gpuprobe.py from the shaders beside this file)", "#include <stdint.h>"]
    for source in sorted(list(PROBE.glob("*.vert")) + list(PROBE.glob("*.frag")) + list(PROBE.glob("*.geom")) + list(PROBE.glob("*.comp"))):
        spv = PROBE / "obj" / (source.name + ".spv")
        subprocess.run([GLSLC, "--target-env=vulkan1.1", "-O", str(source), "-o", str(spv)], check=True)
        words = struct.unpack(f"<{spv.stat().st_size // 4}I", spv.read_bytes())
        lines.append(f"static const uint32_t {source.name.replace('.', '_')}[] = {{" + ",".join(hex(w) for w in words) + "};")
    (PROBE / "shaders.h").write_text("\n".join(lines) + "\n")

    dkp = e.DKP
    env = {**os.environ, "DEVKITPRO": dkp, "DEVKITA64": f"{dkp}/devkitA64"}
    gcc = e.GXX.replace("g++", "gcc")
    obj = PROBE / "obj" / "main.c.o"
    done = subprocess.run([gcc, "-c", "-O2", "-g", "-Wall", "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE", "-D__SWITCH__", "-D__SWITCH2__",
                           f"-I{dkp}/libounce/include", f"-I{dkp}/portlibs/switch2/include", f"-I{PROBE}", str(PROBE / "main.c"), "-o", str(obj)],
                          capture_output=True, text=True, env=env)
    if done.returncode:
        sys.exit("main.c doesn't compile:\n" + done.stderr[:4000])
    if done.stderr.strip():
        print(done.stderr[:2000])
    elf = PROBE / "gpu-probe.elf"
    link = [e.GXX, "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE", "-o", str(elf), str(obj),
            f"-specs={dkp}/libounce/switch.specs", f"-L{dkp}/portlibs/switch2/lib", f"-L{dkp}/portlibs/switch/lib", f"-L{dkp}/libounce/lib",
            "-Wl,--gc-sections", f"-Wl,-Map,{PROBE / 'gpu-probe.map'}", "-lvulkan", "-ldrm_nouveau", "-lstdc++", "-lm", "-lnx"]
    done = subprocess.run(link, capture_output=True, text=True, env=env)
    if done.returncode:
        names = sorted(set(re.findall(r"undefined reference to `([^']+)'", done.stderr)))
        other = [l for l in done.stderr.splitlines() if "undefined reference" not in l and "in function" not in l and l.strip()]
        sys.exit(f"it doesn't link: {len(names)} names not found\n  " + "\n  ".join(n[:150] for n in names[:40]) + "\n" + "\n".join(other[:10]))
    nacp = PROBE / "gpu-probe.nacp"
    subprocess.run([f"{dkp}/tools/bin/nacptool", "--create", "GPU Probe", "nx2-relink", "0.1", str(nacp)], check=True, env=env)
    nro = PROBE / "out" / "gpu-probe.nro"
    subprocess.run([f"{dkp}/tools/bin/elf2nro", str(elf), str(nro), f"--nacp={nacp}"], check=True, env=env)
    print(f"{nro}: {nro.stat().st_size >> 10} KB")


if __name__ == "__main__":
    main()
