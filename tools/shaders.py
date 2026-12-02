"""The translations of a Switch game's compiled shaders, for any game: no reading of the game's own archives.

A port with no translation of a shader writes it to the card as the game hands it over (<folder>/shaders-unknown.bin,
runtime/nvn2.c). This takes that file, translates each shader to GLSL (the translator of build/hades-shaders, a program for
Linux: on Windows it is run through WSL), and adds them to the port's file of translations, <folder>/shaders.bin.

    python tools/shaders.py --switch 192.168.0.110:1337 --game dd0ca7c1240eb475            (fetch, translate; nothing is sent)
    python tools/shaders.py --switch 192.168.0.110:1337 --game dd0ca7c1240eb475 --upload   (and put shaders.bin on the card)
    python tools/shaders.py --unknown shaders-unknown.bin --pack shaders.bin --out new.bin (files already here)

Run the game, run this, run the game again: the shaders the game showed the first time are drawn with the second time. A game
shows more of them as more of it is played, so it is run again whenever things are missing.
"""
import argparse
import concurrent.futures
import ftplib
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TRANSLATOR = REPO / "build" / "hades-shaders" / "translate"
MASK = (1 << 64) - 1


def shader_key(data):
    """A compiled shader's number, as the port reckons it (runtime/nvn2.c, shader_key)."""
    h = 0xCBF29CE484222325
    for (w,) in struct.iter_unpack("<Q", data[: len(data) & ~7]):
        h = ((h ^ w) * 0x100000001B3) & MASK
    return h


def read_unknown(path):
    """The records of a shaders-unknown.bin: {number: (data, where its own constants begin or 0)}. A last record cut short is
    left out. (A record of the first kind, "NX2U", has no word for the constants.)"""
    blob = Path(path).read_bytes()
    found, at, wrong = {}, 0, 0
    while at + 16 <= len(blob):
        magic, size, key = struct.unpack_from("<4sIQ", blob, at)
        head = {b"NX2U": 16, b"NX2V": 24}.get(magic)
        if not head or at + head + size > len(blob):
            break
        constants = struct.unpack_from("<I", blob, at + 16)[0] if head == 24 else 0
        data = blob[at + head : at + head + size]
        at += head + size
        if shader_key(data) != key:
            wrong += 1
            continue
        found[key] = (data, constants)
    return found, wrong


def read_pack(path):
    """A shaders.bin: {(vertex number, fragment number): (vertex text, fragment text)}."""
    rows = {}
    if not path or not Path(path).is_file():
        return rows
    blob = Path(path).read_bytes()
    magic, version, count, _ = struct.unpack_from("<4sIII", blob, 0)
    if magic != b"NX2S" or version != 1:
        raise SystemExit(f"{path} isn't a file of translations this tool knows")
    for k in range(count):
        vs, fs, at, vlen, flen = struct.unpack_from("<QQQII", blob, 16 + 32 * k)
        rows[(vs, fs)] = (blob[at : at + vlen].decode(), blob[at + vlen + 1 : at + vlen + 1 + flen].decode())
    return rows


def write_pack(path, rows):
    ordered = sorted(rows.items())
    table = bytearray(struct.pack("<4sIII", b"NX2S", 1, len(ordered), 0))
    data = bytearray()
    start = len(table) + len(ordered) * 32
    for (vs, fs), (vtext, ftext) in ordered:
        vtext, ftext = vtext.encode(), ftext.encode()
        table += struct.pack("<QQQII", vs, fs, start + len(data), len(vtext), len(ftext))
        data += vtext + b"\0" + ftext + b"\0"
    Path(path).write_bytes(table + data)


def fit(shader, stage, textures):
    """The translator's GLSL made into what the port builds (GLSL ES 3.2, and the port's names for attributes, the values
    passed between the two stages, textures and blocks). textures: the translator's lines saying where each texture's handle is."""
    lut = {}
    for line in textures.splitlines():
        m = re.fullmatch(r"tex (\d+) (\d+) (\d+)", line)
        if not m:
            continue
        index, offset, count = map(int, m.groups())
        word = offset // 4
        if count != 1 or offset % 4 or word < 8 or word > 134 or word % 2:
            raise ValueError(f"a texture read in a way the port doesn't know (offset {offset}, count {count})")
        lut[index] = f"{stage}tex{word}"
    # Two textures at one place: the translator takes a texture only asked its size to be a plain 2D one, since the kind isn't in
    # that instruction, and counts it apart from the same texture read as what it is (a cube, an array). The one only asked its
    # size is the other: textureSize's first two numbers are the same of either.
    places = {}
    for index, name in lut.items():
        places.setdefault(name, []).append(index)
    for name, indexes in places.items():
        if len(indexes) < 2:
            continue
        def only_measured(i):
            uses = re.findall(rf"(\w*\()?\btex{i}\b", shader)
            return sum(1 for u in uses if u not in ("textureSize(", "textureQueryLevels(")) == 1  # (1: where it is declared)
        measured = [i for i in indexes if only_measured(i)]
        real = [i for i in indexes if i not in measured]
        # (several really read at one place: those of one kind are one, and each further kind is named with "k" and a number; nx2_fit.cpp)
        kinds = {}
        for i in real:
            kind = re.search(rf"(\w+) tex{i};", shader)[1]
            if kind in kinds:
                shader = re.sub(rf"layout\(binding=\d+\)\s*uniform\s+\w+\s+tex{i};", "", shader)
                shader = re.sub(rf"\btex{i}\b", f"tex{kinds[kind]}", shader)
            else:
                if kinds:
                    lut[i] = f"{name}k{len(kinds)}"
                kinds[kind] = i
        keep = real[0] if real else measured[0]
        for i in measured:
            if i != keep:
                shader = re.sub(rf"layout\(binding=\d+\)\s*uniform\s+\w+\s+tex{i};", "", shader)
                shader = re.sub(rf"\btex{i}\b", f"tex{keep}", shader)
    # (a vertex shader that says its triangle's layer: which of the values it passes on has it, for the port to make the
    # geometry shader that sets it; runtime/nvn2.c, build_translated)
    layer = re.search(r"^layer (\d+) ([0-3])$", textures, flags=re.M)
    marker = f"\n//nx2 layer v_{layer[1]}.{'xyzw'[int(layer[2])]}" if layer and stage == "v" else ""
    # (its storage buffers: which block is which of the game's, known by where in the driver's own constants its address is
    # found; the port reads these lines, runtime/nvn2.c, build_translated. A fragment shader's blocks are bound from 8 up, so
    # that a vertex shader's and a fragment shader's of one program don't meet.)
    for m in re.finditer(r"^ssbo (\d+) bank (\d+) offset (\d+) count (\d+) written (\d+)$", textures, flags=re.M):
        block, bank, offset, count, written = map(int, m.groups())
        if bank == 0 and count == 1:
            marker += f"\n//nx2 ssbo {block + (8 if stage == 'f' else 0)} {offset} {written}"
    if stage == "f":
        shader = re.sub(r"layout\(std430,binding=(\d+)\)\s*buffer\s+fs_ssbo_", lambda m: f"layout(std430,binding={int(m[1]) + 8}) buffer fs_ssbo_", shader)
    shader = re.sub(r"^#version [^\n]*", "#version 320 es" + marker + "\nprecision highp float;\nprecision highp int;", shader, count=1)
    shader = re.sub(r"^#extension GL_ARB_(?:separate_shader_objects|shading_language_420pack|shader_bit_encoding)\s*:\s*enable\s*$", "", shader, flags=re.M)
    shader = re.sub(r"layout\(binding=\d+\)\s*uniform\s+(\w+)\s+tex(\d+)\b", r"uniform highp \1 tex\2", shader)
    shader = re.sub(r"\btex(\d+)\b", lambda m: lut[int(m[1])], shader)
    shader = re.sub(r"layout\(std140,binding=\d+\)\s*uniform\s+(\w+)_cbuf_(\d+)\b",
                    lambda m: f"layout(std140, binding={int(m[2]) + (16 if stage == 'f' else 0)}) uniform {m[1]}_cbuf_{m[2]}", shader)
    if stage == "v":
        shader = re.sub(r"layout\(location=(\d+)\)\s*in vec4 in_attr\1;", r"layout(location=\1) in vec4 a_\1;\n", shader)
        shader = re.sub(r"\bin_attr(\d+)\b", r"a_\1", shader)
        shader = re.sub(r"\bftou\((a_\d+\.[xyzw])\)", r"U(\1)", shader)
        shader = re.sub(r"layout\(location=(\d+)\)\s*out vec4 out_attr\1;", r"\nout vec4 v_\1;\n", shader)
        shader = re.sub(r"\bout_attr(\d+)\b", r"v_\1", shader)
        shader = shader.replace("void main()", "\nuint U(float x) { return floatBitsToUint(x); }\nvoid main()")
    else:
        shader = re.sub(r"layout\(location=(\d+)\)((?:flat |smooth |noperspective )?)in vec4 in_attr\1;",
                        lambda m: f"\n{m[2]}in vec4 v_{m[1]};\n", shader)
        shader = re.sub(r"\bin_attr(\d+)\b", r"v_\1", shader)
        shader = shader.replace("void main()", "\nvoid main()")
    shader = re.sub(r"(?m)^(u_\d+=)((?:int|abs)\([^;\n]+\));", r"\1uint(\2);", shader)

    def unsigned_cbuf_index(match):
        def fix(index):
            if re.search(r"\bu_\d+\b", index):
                return re.sub(r"\b(\d+)\b(?![A-Za-z])", r"\1u", index)
            return index
        return f"{match[1]}[{fix(match[2])}][{fix(match[3])}]"

    shader = re.sub(r"\b(\w+_cbuf\d+)\[([^\]\n]+)\]\[([^\]\n]+)\]", unsigned_cbuf_index, shader)
    shader = re.sub(r"\butof\((0x[0-9A-Fa-f]+)\)", r"utof(\1u)", shader)
    for name_1d in re.findall(r"uniform highp sampler1D (\w+);", shader):
        shader = shader.replace(f"sampler1D {name_1d};", f"sampler2D {name_1d};")
        shader = re.sub(rf"\btexture\({name_1d},(\w+)\)", rf"texture({name_1d},vec2(\1,0.5))", shader)
    return strict(shader)


LITERAL = r"(?:0x[0-9A-Fa-f]+|\d+)"
UNSIGNED = rf"(?:\bu_\d+|\b{LITERAL}u|\bcarry|\bborrow)"
OPERATOR = r"\s*(?:==|!=|<=|>=|[+\-*/%&|^<>])\s*"


def strict(shader):
    """The translator writes GLSL for a PC's OpenGL, where a whole number becomes an unsigned one where one is wanted. OpenGL ES
    has no such thing: each place is said outright. (Found with tools/shadercheck.py, on a 3D game's shaders.)"""
    # which way up the picture is, which a PC's renderer passes in a place OpenGL ES hasn't: as NVN has it
    shader = shader.replace("gl_FrontMaterial.ambient.a", "1.0")
    # a number beside an unsigned value is unsigned
    for _ in range(4):
        before = shader
        shader = re.sub(rf"({UNSIGNED})({OPERATOR})({LITERAL})\b(?![.\w])", r"\1\2\3u", shader)
        shader = re.sub(rf"(?<![\w.])({LITERAL})({OPERATOR})(\bu_\d+\b)", r"\1u\2\3", shader)
        if shader == before:
            break
    # what an unsigned variable is given is made unsigned, whatever it was worked out as
    shader = re.sub(r"(?m)^(u_\d+=)(?!uint\()([^;\n]+);$", r"\1uint(\2);", shader)
    return shader


def translate_one(translator, work, key, shader):
    """(number, stage, text) or (number, None, why not)."""
    data, constants = shader
    if len(data) < 0x88:
        return key, None, "too short to be a shader"
    kind = struct.unpack_from("<I", data, 0x30)[0] >> 10 & 15
    if kind not in (1, 5):
        return key, None, f"a stage this port doesn't draw with ({kind})"
    stage = "v" if kind == 1 else "f"
    path = Path(work) / f"{key:016x}.maxwell"
    path.write_bytes(data)
    try:
        result = subprocess.run([str(translator), str(path), str(constants)], capture_output=True, text=True, timeout=20)
        if result.returncode:
            return key, None, (result.stderr.strip().splitlines() or ["the translator gave up"])[-1][:120]
        return key, stage, fit(result.stdout, stage, result.stderr)
    except subprocess.TimeoutExpired:
        return key, None, "the translator took too long"
    except (ValueError, KeyError) as error:
        return key, None, str(error)
    finally:
        path.unlink(missing_ok=True)


def translate_all(unknown, pack, out, summary, translator):
    """Everything of the file `unknown` that the file `pack` has no translation of is translated; the two together are written
    to `out`, and what was done to `summary`. Runs where the translator can be run."""
    shaders, wrong = read_unknown(unknown)
    rows = read_pack(pack)
    have = {vs for vs, fs in rows if not fs} | {fs for vs, fs in rows if not vs}
    todo = {key: data for key, data in shaders.items() if key not in have}
    failures, added = {}, Counter()
    with tempfile.TemporaryDirectory() as work, concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        jobs = [pool.submit(translate_one, translator, work, key, data) for key, data in todo.items()]
        for n, job in enumerate(concurrent.futures.as_completed(jobs), 1):
            key, stage, text = job.result()
            if stage == "v":
                rows[(key, 0)] = (text, "")
            elif stage == "f":
                rows[(0, key)] = ("", text)
            else:
                failures[f"{key:016x}"] = text
            added[stage] += 1
            if n % 500 == 0:
                print(f"  {n} of {len(jobs)}", flush=True)
    write_pack(out, rows)
    Path(summary).write_text(json.dumps({
        "in the card's file": len(shaders), "records not matching their number": wrong, "translated before": len(shaders) - len(todo),
        "vertex shaders added": added["v"], "fragment shaders added": added["f"], "translations in the result": len(rows),
        "not translated": failures}, indent=1))


def here_or_wsl(path):
    """A path for the translating step's command line: as it is on Linux, as WSL names it on Windows."""
    path = Path(path).resolve()
    if sys.platform != "win32":
        return str(path)
    return f"/mnt/{path.drive[0].lower()}{path.as_posix()[2:]}"


def connect(where):
    host, _, port = where.partition(":")
    ftp = ftplib.FTP()
    ftp.connect(host, int(port or 21), timeout=20)
    ftp.login()
    return ftp


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--switch", help="the console's FTP server, HOST:PORT")
    ap.add_argument("--game", help="the port's folder under /nx2-relink on the card (16 hexadecimal digits)")
    ap.add_argument("--unknown", help="a shaders-unknown.bin already on this PC, instead of the card's")
    ap.add_argument("--pack", help="a shaders.bin to add to, instead of the card's")
    ap.add_argument("--out", help="where the new shaders.bin goes (default: build/shaders/<game>/shaders.bin)")
    ap.add_argument("--upload", action="store_true", help="put the new shaders.bin on the card (the one there is kept as shaders.bin.bak)")
    ap.add_argument("--translator", default=str(TRANSLATOR))
    ap.add_argument("--worker", nargs=4, metavar=("UNKNOWN", "PACK", "OUT", "SUMMARY"), help=argparse.SUPPRESS)
    args = ap.parse_args()
    if args.worker:
        translate_all(*args.worker, args.translator)
        return
    if not args.unknown and not (args.switch and args.game):
        ap.error("give --switch and --game, or --unknown")
    if args.upload and not (args.switch and args.game):
        ap.error("--upload needs --switch and --game")
    work = REPO / "build" / "shaders" / (args.game or "local")
    work.mkdir(parents=True, exist_ok=True)
    unknown, pack = args.unknown, args.pack
    folder = f"/nx2-relink/{args.game}/"
    if args.switch and args.game and not (unknown and pack):
        ftp = connect(args.switch)
        for name, given in (("shaders-unknown.bin", unknown), ("shaders.bin", pack)):
            if given:
                continue
            local = work / ("card-" + name)
            try:
                with open(local, "wb") as f:
                    ftp.retrbinary("RETR " + folder + name, f.write)
                print(f"fetched {folder}{name}: {local.stat().st_size >> 10} KB")
            except (ftplib.error_perm, ftplib.error_temp):  # (this server answers 450 for a file that isn't there)
                local.unlink(missing_ok=True)
                print(f"{folder}{name} isn't on the card")
                local = None
            if name == "shaders.bin":
                pack = local
            else:
                unknown = local
        ftp.quit()
    if not unknown:
        raise SystemExit("No shaders to translate: the game has to be run once with a port that writes them out.")
    out = Path(args.out) if args.out else work / "shaders.bin"
    summary = work / "summary.json"
    if not Path(args.translator).is_file():
        raise SystemExit(f"The translator isn't at {args.translator} (build/hades-shaders/build-translator.sh makes it).")
    paths = [here_or_wsl(p) if p else "" for p in (unknown, pack, out, summary)]
    command = ["python3", here_or_wsl(__file__), "--translator", here_or_wsl(args.translator), "--worker", *paths]
    if sys.platform == "win32":
        command = ["wsl", "--", *command]
    else:
        command[0] = sys.executable
    subprocess.run(command, check=True)
    done = json.loads(summary.read_text())
    failures = done.pop("not translated")
    for what, count in done.items():
        print(f"{count:7} {what}")
    print(f"{len(failures):7} not translated" + (":" if failures else ""))
    for why, count in Counter(failures.values()).most_common(12):
        print(f"        {count} x {why}")
    print(f"written: {out} ({out.stat().st_size >> 10} KB); the whole account: {summary}")
    if args.upload:
        ftp = connect(args.switch)
        try:
            ftp.rename(folder + "shaders.bin", folder + "shaders.bin.bak")
        except (ftplib.error_perm, ftplib.error_temp):
            try:  # (a .bak from before is in the way, or there was no shaders.bin)
                ftp.delete(folder + "shaders.bin.bak")
                ftp.rename(folder + "shaders.bin", folder + "shaders.bin.bak")
            except (ftplib.error_perm, ftplib.error_temp):
                pass
        with open(out, "rb") as f:
            ftp.storbinary("STOR " + folder + "shaders.bin", f)
        ftp.quit()
        print(f"put on the card: {folder}shaders.bin")


if __name__ == "__main__":
    main()
