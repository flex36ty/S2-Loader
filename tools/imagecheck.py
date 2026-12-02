"""The fragment shaders of a pack that write into images, compiled on the PC as the port declares their images
(runtime/nvn2.c, build_translated: a format and a precision given). For Linux (WSL): python3 tools/imagecheck.py <shaders.bin>
"""
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
exec((ROOT / "build" / "hades-shaders" / "check-glsl.py").read_text().split("data = json.loads")[0])

blob = Path(sys.argv[1]).read_bytes()
count = struct.unpack_from("<I", blob, 8)[0]
create = bind(gl, "glCreateShader", unsigned, unsigned)
good = bad = 0
for k in range(count):
    vs, fs, at, vlen, flen = struct.unpack_from("<QQQII", blob, 16 + 32 * k)
    if not fs or vs:
        continue
    f = blob[at + vlen + 1:at + vlen + 1 + flen].decode(errors="replace")
    if "uniform writeonly uimage" not in f and ")uniform uimage" not in f:
        continue
    f = re.sub(r"layout\(binding=(\d+)[^)]*\)uniform (writeonly )?uimage", r"layout(binding=\1,r32ui)uniform \2highp uimage", f)
    shader = create(0x8B30)
    data = f.encode()
    source(shader, 1, (Char * 1)(data), (integer * 1)(len(data)))
    compile_shader(shader)
    said = status(shader, 0x8B81, get_shader_iv, get_shader_log)
    print(f"{fs:016x}: {'compiled' if said is None else said}")
    good += said is None
    bad += said is not None
print(good, "compiled,", bad, "didn't")
