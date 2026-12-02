"""Which function of a game's module an address in a log is in: the nearest name the module itself gives (its dynamic symbols).

    python tools/whereis.py <a port folder's modules.bin> sdk 13e890 1405b0 3f8684

modules.bin is what the launcher prepares from a dump (runtime/nupbuilt.h: Nx2BuiltHeader, then each module's image).
"""
import bisect
import struct
import subprocess
import sys

blob = open(sys.argv[1], "rb").read()
magic, count = struct.unpack_from("<II", blob, 0)
assert magic == 0x31424D4E, "not a modules.bin"
SVCS = 165
size = 8 + 12 + 4 * 13 + 4 + 4 * 2 * SVCS
size = (size + 7) & ~7
want = sys.argv[2]
for k in range(count):
    at = 8 + k * size
    offset, = struct.unpack_from("<Q", blob, at)
    name = blob[at + 8:at + 20].split(b"\0")[0].decode()
    (image_size, text_size, ro_off, ro_size, data_off, end, mod0, dynamic, module_object, dynsym, nsyms, dynstr,
     dynstr_size) = struct.unpack_from("<13I", blob, at + 20)
    if name != want:
        continue
    image = blob[offset:offset + image_size]
    names = []
    for i in range(nsyms):
        st_name, info, other, shndx, value, st_size = struct.unpack_from("<IBBHQQ", image, dynsym + 24 * i)
        if shndx and value and (info & 15) == 2:
            end_at = image.index(b"\0", dynstr + st_name)
            names.append((value, image[dynstr + st_name:end_at].decode(errors="replace")))
    names.sort()
    starts = [v for v, _ in names]
    for text in sys.argv[3:]:
        address = int(text, 16)
        i = bisect.bisect_right(starts, address) - 1
        mangled = names[i][1] if i >= 0 else "?"
        try:
            plain = subprocess.run(["c++filt", mangled], capture_output=True, text=True).stdout.strip() or mangled
        except OSError:
            plain = mangled
        print(f"{name}+{address:x}: {plain} + {address - names[i][0]:#x}" if i >= 0 else f"{name}+{address:x}: no name before it")
    break
else:
    print("no module of that name; there are:", [blob[8 + k * size + 8:8 + k * size + 20].split(b'\0')[0].decode() for k in range(count)])
