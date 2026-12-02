"""The fragment shaders of a pack that read the pixel beside them (readInvocationARB), compiled on the PC as the port rewrites
them (runtime/nvn2.c, build_translated). For Linux (WSL): python3 tools/besidecheck.py <shaders.bin>
"""
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
exec((ROOT / "build" / "hades-shaders" / "check-glsl.py").read_text().split("data = json.loads")[0])

FNS = ("uint nx2_beside(uint v){float f=uintBitsToFloat(v);float d=dFdx(f);return floatBitsToUint((int(gl_FragCoord.x)&1)==0?f+d:f-d);}\n"
       "uint nx2_below(uint v){float f=uintBitsToFloat(v);float d=dFdy(f);return floatBitsToUint((int(gl_FragCoord.y)&1)==0?f+d:f-d);}\n")
blob = Path(sys.argv[1]).read_bytes()
count = struct.unpack_from("<I", blob, 8)[0]
create = bind(gl, "glCreateShader", unsigned, unsigned)
good = bad = 0
for k in range(count):
    vs, fs, at, vlen, flen = struct.unpack_from("<QQQII", blob, 16 + 32 * k)
    if not fs or vs:
        continue
    f = blob[at + vlen + 1:at + vlen + 1 + flen].decode(errors="replace")
    if "readInvocationARB(" not in f:
        continue
    f = re.sub(r"readInvocationARB\(([^,]{1,60}),\(gl_SubGroupInvocationARB\^\(([01])u\+1u\)\)\)", lambda m: ("nx2_beside(" if m[2] == "0" else "nx2_below(") + m[1] + ")", f)
    f = f.replace("\nvoid main", "\n" + FNS + "void main", 1)
    f = re.sub(r"layout\(binding=(\d+)[^)]*\)uniform (writeonly )?uimage", r"layout(binding=\1,r32ui)uniform \2highp uimage", f)
    shader = create(0x8B30)
    data = f.encode()
    source(shader, 1, (Char * 1)(data), (integer * 1)(len(data)))
    compile_shader(shader)
    said = status(shader, 0x8B81, get_shader_iv, get_shader_log)
    if said is not None and bad < 3:
        print(f"{fs:016x}: {said[:300]}")
    good += said is None
    bad += said is not None
print(good, "compiled,", bad, "didn't")
