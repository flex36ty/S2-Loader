"""The translations of a Switch game's compute shaders.

A port writes each compute shader a game gives it to the card (<folder>/shaders-lone.bin, runtime/nvn2.c, lone_write): the
shader's data and 0x780 bytes of its control section, which has the size of its group (at 0x748) and where its own constants
begin (at 0x700). This translates each to GLSL (the translator of build/hades-shaders, run through WSL on Windows), makes it
GLSL ES 3.2 as the port builds it, and writes them all to a file the port reads, <folder>/shaders-compute.bin.

    python tools/compute.py shaders-lone.bin shaders-compute.bin

The file: "NX2K", a version (1), how many, a zero; then for each a row of 24 bytes (the shader's number, where its text is, how
long); then the texts. A text begins with lines the port reads:
    //nx2 group X Y Z          the size of its group
    //nx2 cbuf N               it reads the game's uniform buffer N (its block is at binding 48 + N)
    //nx2 ssbo B OFFSET W      its storage block at binding B has its address at OFFSET of the driver's constants; W: written
    //nx2 tex WORD             it reads the texture whose handle is at word WORD of the driver's constants (uniform ctexWORD)
"""
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import shaders  # noqa: E402


def read_lone(path):
    blob = Path(path).read_bytes()
    out, at = {}, 0
    while at + 24 <= len(blob):
        magic, size, key, control, _ = struct.unpack_from("<IIQII", blob, at)
        if magic != 0x4C32584E or at + 24 + size + control > len(blob):
            break
        out[key] = (blob[at + 24 : at + 24 + size], blob[at + 24 + size : at + 24 + size + control])
        at += 24 + size + control
    return out


def fit(text, info, group):
    head = [f"//nx2 group {group[0]} {group[1]} {group[2]}"]
    names = {}
    for line in info.splitlines():
        m = re.fullmatch(r"cbuf (\d+) (\d+)", line)
        if m:
            head.append(f"//nx2 cbuf {m[1]}")
        m = re.fullmatch(r"ssbo (\d+) bank (\d+) offset (\d+) count (\d+) written (\d+)", line)
        if m:
            if m[2] != "0" or m[4] != "1":
                raise ValueError("a storage buffer found in a way the port doesn't know")
            head.append(f"//nx2 ssbo {m[1]} {m[3]} {m[5]}")
        m = re.fullmatch(r"tex (\d+) (\d+) (\d+)", line)
        if m:
            if m[3] != "1" or int(m[2]) % 4:
                raise ValueError("a texture read in a way the port doesn't know")
            names[int(m[1])] = f"ctex{int(m[2]) // 4}"
            head.append(f"//nx2 tex {int(m[2]) // 4}")
        if line.startswith("image "):
            raise ValueError("it writes into an image, which the port doesn't do for a compute shader yet")
    text = re.sub(r"^#version [^\n]*", "#version 320 es\n" + "\n".join(head) + "\nprecision highp float;\nprecision highp int;", text, count=1)
    text = re.sub(r"^#extension GL_ARB_(?:separate_shader_objects|shading_language_420pack|shader_bit_encoding)\s*:\s*enable\s*$", "", text, flags=re.M)
    text = re.sub(r"(?m)^#extension [^\n]*$", "", text)  # (others the translator asks for and OpenGL ES hasn't, as GL_ARB_shader_ballot)
    # What the threads of one group of 32 tell one another (which of them are running, what another one has): the translator
    # writes it with GL_ARB_shader_ballot, which OpenGL ES hasn't; GL_KHR_shader_subgroup has the same, and the console's
    # OpenGL knows it. A game's world sorts its lights and counts what it draws so.
    if re.search(r"ballotARB|readInvocationARB|gl_SubGroup", text):
        text = text.replace("ballotARB(", "subgroupBallot(").replace("readInvocationARB(", "subgroupShuffle(")
        text = text.replace("gl_SubGroupInvocationARB", "gl_SubgroupInvocationID")
        text = re.sub(r"\bgl_SubGroup(Eq|Ge|Gt|Le|Lt)MaskARB\b", r"gl_Subgroup\1Mask", text)
        text = text.replace("precision highp float;", "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_ballot : require\n"
                            "#extension GL_KHR_shader_subgroup_shuffle : require\nprecision highp float;", 1)
    text = text.replace("shared uint smem[0];", "")  # (a memory its threads share, of no size: not declared)
    text = re.sub(r"layout\(binding=\d+\)\s*uniform\s+(\w+)\s+tex(\d+)\b", r"uniform highp \1 tex\2", text)
    text = re.sub(r"\btex(\d+)\b", lambda m: names[int(m[1])], text)
    text = re.sub(r"layout\(std140,binding=\d+\)\s*uniform\s+(\w+)_cbuf_(\d+)\b", lambda m: f"layout(std140, binding={48 + int(m[2])}) uniform {m[1]}_cbuf_{m[2]}", text)
    text = text.replace("void main()", "\nvoid main()")
    text = re.sub(r"(?m)^(u_\d+=)((?:int|abs)\([^;\n]+\));", r"\1uint(\2);", text)
    text = re.sub(r"\butof\((0x[0-9A-Fa-f]+)\)", r"utof(\1u)", text)
    # (a uniform block read at a place worked out as it runs: the place is unsigned, and so is what it is divided by)
    text = re.sub(r"(\b\w+_cbuf\d+\[[^\]\n]*\]\[[^\]\n]*)%4\]", r"\1%4u]", text)
    return shaders.strict(text)


def main():
    lone, out = sys.argv[1], sys.argv[2]
    translator = shaders.here_or_wsl(str(shaders.TRANSLATOR)) if hasattr(shaders, "here_or_wsl") else str(shaders.TRANSLATOR)
    rows, failed = {}, {}
    with tempfile.TemporaryDirectory() as work:
        for key, (data, control) in read_lone(lone).items():
            group = struct.unpack_from("<3I", control, 0x748)
            constants = struct.unpack_from("<I", control, 0x700)[0]  # (where its own constants begin, as of the other shaders)
            if constants >= len(data):
                constants = 0
            local, shared = struct.unpack_from("<I", control, 0x710)[0], struct.unpack_from("<I", control, 0x760)[0]
            path = Path(work) / f"{key:016x}.maxwell"
            path.write_bytes(data)
            result = subprocess.run([translator, str(path), str(constants), *map(str, group), str(local), str(shared)], capture_output=True, text=True, timeout=30)
            if result.returncode:
                failed[key] = (result.stderr.strip().splitlines() or ["the translator gave up"])[-1][:100]
                continue
            try:
                rows[key] = fit(result.stdout, result.stderr, group).encode()
            except ValueError as error:
                failed[key] = str(error)
    table, texts = b"", b""
    base = 16 + 24 * len(rows)
    for key, text in rows.items():
        table += struct.pack("<QQII", key, base + len(texts), len(text), 0)
        texts += text + b"\0"
    Path(out).write_bytes(struct.pack("<4sIII", b"NX2K", 1, len(rows), 0) + table + texts)
    print(f"{len(rows)} compute shaders translated, {len(failed)} not; written: {out} ({(base + len(texts)) >> 10} KB)")
    for key, why in failed.items():
        print(f"  {key:016x}: {why}")


if __name__ == "__main__":
    main()
