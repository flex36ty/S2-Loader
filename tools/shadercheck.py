"""Every translation of a shaders.bin compiled by an OpenGL ES 3.2 compiler on the PC (Mesa's, the console's kind), to find
what the console would refuse before it is put on the card. For Linux (WSL): python3 tools/shadercheck.py <shaders.bin>

Says how many of each stage compile, and each kind of error with how many shaders have it and the line it was said of.
"""
import collections
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# (the EGL context and the compile, as build/hades-shaders/check-glsl.py has them)
setup = (ROOT / "build" / "hades-shaders" / "check-glsl.py").read_text().split("data = json.loads")[0]
exec(setup)

blob = Path(sys.argv[1]).read_bytes()
magic, version, count, _ = struct.unpack_from("<4sIII", blob, 0)
kinds, examples, good = collections.Counter(), {}, collections.Counter()
for k in range(count):
    vs, fs, at, vlen, flen = struct.unpack_from("<QQQII", blob, 16 + 32 * k)
    for name, text in ((f"{vs:016x}.vert", blob[at:at + vlen]), (f"{fs:016x}.frag", blob[at + vlen + 1:at + vlen + 1 + flen])):
        if not text:
            continue
        obj, said = validate_stage(name, text)
        bind(gl, "glDeleteShader", None, unsigned)(obj)
        if said is None:
            good[name[-4:]] += 1
            continue
        lines = text.decode(errors="replace").split("\n")
        seen = set()
        for m in re.finditer(r"0:(\d+)\(\d+\): error: ([^\n]*)", said):
            what = re.sub(r"`[^']*'", "`X'", m[2]) if "undeclared" in m[2] or "no matching" in m[2] else m[2]
            if what in seen:
                continue
            seen.add(what)
            kinds[(name[-4:], what)] += 1
            examples.setdefault((name[-4:], what), (name, lines[int(m[1]) - 1][:200] if int(m[1]) <= len(lines) else "?"))
        if not seen:
            kinds[(name[-4:], said[:120])] += 1
            examples.setdefault((name[-4:], said[:120]), (name, ""))
print(f"compiled: {good['vert']} vertex, {good['frag']} fragment")
for key, n in kinds.most_common(40):
    print(f"{n:6} {key[0]} {key[1]}\n         e.g. {examples[key][0]}: {examples[key][1]}")
