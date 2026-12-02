"""A program whose vertex shader says its triangle's layer, linked on the PC as the port links it: the vertex shader, the
geometry shader the port makes to set the layer (runtime/nvn2.c, build_translated) and the fragment shader reading what that
one passes on. For Linux (WSL): python3 tools/layercheck.py <shaders.bin> <vertex number> <fragment number>
"""
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
exec((ROOT / "build" / "hades-shaders" / "check-glsl.py").read_text().split("data = json.loads")[0])

blob = Path(sys.argv[1]).read_bytes()
want_v, want_f = int(sys.argv[2], 16), int(sys.argv[3], 16)
count = struct.unpack_from("<I", blob, 8)[0]
texts = {}
for k in range(count):
    vs, fs, at, vlen, flen = struct.unpack_from("<QQQII", blob, 16 + 32 * k)
    if vs == want_v and not fs:
        texts["v"] = blob[at:at + vlen].decode()
    if fs == want_f and not vs:
        texts["f"] = blob[at + vlen + 1:at + vlen + 1 + flen].decode()
v, f = texts["v"], texts["f"]
mark = re.search(r"//nx2 layer v_(\d+)\.([xyzw])", v)
assert mark, "the vertex shader has no layer line"
# (the port adds what the fragment shader reads and the vertex shader doesn't pass: vertex_agreeing)
for k in range(32):
    if re.search(rf"\nin vec4 v_{k};", f) and f"out vec4 v_{k};" not in v:
        v = v.replace("\nvoid main", f"\nout vec4 v_{k};\nvoid main", 1)
g = "#version 320 es\nprecision highp float;\nprecision highp int;\nlayout(triangles) in;\nlayout(triangle_strip, max_vertices = 3) out;\n"
have = [k for k in range(32) if f"out vec4 v_{k};" in v]
for k in have:
    g += f"in vec4 v_{k}[];\n{'flat ' if f'flat in vec4 v_{k};' in f else ''}out vec4 g_{k};\n"
g += "void main() {\n    for (int i = 0; i < 3; i++) {\n        gl_Position = gl_in[i].gl_Position;\n"
g += "".join(f"        g_{k} = v_{k}[i];\n" for k in have)
g += f"        gl_Layer = floatBitsToInt(v_{mark[1]}[i].{mark[2]});\n        EmitVertex();\n    }}\n    EndPrimitive();\n}}\n"
f = re.sub(r"(?<![A-Za-z0-9_])v_(?=\d)", "g_", f)
print(g)

create = bind(gl, "glCreateShader", unsigned, unsigned)
objects = []
for kind, name, text in ((0x8B31, "vertex", v), (0x8DD9, "geometry", g), (0x8B30, "fragment", f)):
    shader = create(kind)
    data = text.encode()
    source(shader, 1, (Char * 1)(data), (integer * 1)(len(data)))
    compile_shader(shader)
    said = status(shader, 0x8B81, get_shader_iv, get_shader_log)
    print(f"{name}: {'compiled' if said is None else said}")
    objects.append(shader)
p = create_program()
for o in objects:
    attach(p, o)
link(p)
said = status(p, 0x8B82, get_program_iv, get_program_log)
print("the three together:", "linked" if said is None else said)
