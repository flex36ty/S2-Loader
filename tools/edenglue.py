"""The port's side of Eden's graphics core, compiled: build/eden-glue's files (not root.cpp, the trial link's) into
build/eden-core/obj/port/*.o, which tools/build.py links into a port with libedencore.a when NX2_EDEN=1 is said.

    python tools/edenglue.py
"""
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import edencore as e


def main():
    out = e.OUT / "obj" / "port"
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.o"):
        old.unlink()
    for source in sorted((e.B / "eden-glue").glob("*.cpp")):
        if source.name == "root.cpp":
            continue
        obj = out / (source.name + ".o")
        done = subprocess.run([e.GXX, "-c", *e.FLAGS, f"-I{e.B}/eden-glue", str(source), "-o", str(obj)], capture_output=True, text=True)
        if done.returncode:
            sys.exit(f"{source.name} doesn't compile:" + chr(10) + chr(10).join(l for l in done.stderr.splitlines() if "error" in l)[:3000])
        print(f"{obj.name}: {obj.stat().st_size >> 10} KB")


if __name__ == "__main__":
    main()
