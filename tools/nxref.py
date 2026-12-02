"""nxnative's notes (../nxnative-ref, MIT, read only), looked through for what a log or a symptom says.

    python tools/nxref.py find <words...>        entries of the reference whose text has every word (symptom, cause, fix)
    python tools/nxref.py game <title id|name>   a game's own note, if there is one
    python tools/nxref.py calls <modules.bin>    the SDK's functions a game has that nxnative answers itself and this port doesn't,
                                                 and the imports no module defines
"""
import re
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
REF = HERE.parent / "nxnative-ref"


def entries():
    for f in sorted((REF / "docs" / "reference").glob("*.md")):
        text = f.read_text(encoding="utf-8", errors="replace")
        for part in re.split(r"^### ", text, flags=re.M)[1:]:
            title, _, body = part.partition("\n")
            yield f.stem, title.strip(), body.split("\n## ")[0].strip()


def find(words):
    words = [w.lower() for w in words]
    hits = [(a, t, b) for a, t, b in entries() if all(w in (t + b).lower() for w in words)]
    print(f"{len(hits)} entries")
    for area, title, body in hits[:12]:
        print(f"\n=== [{area}] {title}")
        for line in body.splitlines():
            if line.startswith("- **"):
                print("  " + line[:700])


def game(what):
    for d in sorted((REF / "dm" / "games").iterdir()):
        note = d / "README.md"
        if not note.exists():
            continue
        head = note.read_text(encoding="utf-8", errors="replace")
        if what.lower() in d.name.lower() or what.lower() in head.split("\n", 1)[0].lower():
            print(f"=== {d.name}\n{head}")
            return
    print("no note of that game")


def theirs():
    names = {}
    for f in list((REF / "dm" / "host").glob("*.c")) + list((REF / "dm" / "gfx").rglob("*.c")) + list((REF / "dm" / "host").glob("*.m")):
        for m in re.finditer(r'HLE\w*\("(_Z\w+)",\s*"([^"]*)"', f.read_text(encoding="utf-8", errors="replace")):
            names.setdefault(m[1], (f.name, m[2]))
    return names


def ours():
    text = "".join(p.read_text(encoding="utf-8", errors="replace") for p in (HERE / "runtime").glob("*.c"))
    return set(re.findall(r'"(_Z\w+)"', text)), text


def calls(path):
    blob = open(path, "rb").read()
    magic, count = struct.unpack_from("<II", blob, 0)
    assert magic == 0x31424D4E, "not a modules.bin"
    size = (8 + 12 + 4 * 13 + 4 + 4 * 2 * 165 + 7) & ~7
    defined, imported = {}, {}
    for k in range(count):
        at = 8 + k * size
        offset, = struct.unpack_from("<Q", blob, at)
        name = blob[at + 8:at + 20].split(b"\0")[0].decode()
        h = struct.unpack_from("<13I", blob, at + 20)
        image = blob[offset:offset + h[0]]
        for i in range(h[10]):
            st_name, info, other, shndx, value, st_size = struct.unpack_from("<IBBHQQ", image, h[9] + 24 * i)
            sym = image[h[11] + st_name:image.index(b"\0", h[11] + st_name)].decode(errors="replace")
            (defined if shndx else imported).setdefault(sym, name)
    known, text = ours()
    # (the port's movie functions are named by their endings)
    endings = set(re.findall(r'\{"(\d+\w+)",\s*(?:mv_|sd_)', text))
    hooked = theirs()
    here = lambda s: s in known or (s.startswith("_ZN5movie11DecoderImpl") and s[22:] in endings) or (s.startswith("_ZN5movie7Decoder") and s[17:] in endings)
    lacking = sorted((s, hooked[s]) for s in set(defined) | set(imported) if s in hooked and not here(s))
    by = {}
    for s, (f, why) in lacking:
        by.setdefault(f, []).append((s, why))
    print(f"{len(lacking)} functions this game has that nxnative answers itself and this port leaves to the SDK:")
    for f in sorted(by, key=lambda f: -len(by[f])):
        print(f"\n  {f}: {len(by[f])}")
        for s, why in by[f][:int(sys.argv[3]) if len(sys.argv) > 3 else 6]:
            print(f"     {s[:70]:70} {why[:90]}")
    nowhere = sorted(s for s in imported if s not in defined and not here(s))
    print(f"\n{len(nowhere)} imports no module defines and the port doesn't answer:")
    for s in nowhere[:40]:
        print("    ", s[:110], "  (nxnative: " + hooked[s][0] + ")" if s in hooked else "")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    a = sys.argv[1:]
    if not REF.exists():
        sys.exit("../nxnative-ref isn't there")
    if a and a[0] == "find":
        find(a[1:])
    elif a and a[0] == "game":
        game(" ".join(a[1:]))
    elif a and a[0] == "calls":
        calls(a[1])
    else:
        print(__doc__)
