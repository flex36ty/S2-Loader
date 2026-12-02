"""Where a program was when the console closed it for a fault: the console's own error reports, as a port copies them to
<folder>/reports/ when <folder>/erpt is there (runtime/erpt.c).

    python tools/faultreport.py <folder of NN.bin files> [--base 8000000]

A report is a MessagePack map. Only what says where the fault was is printed (the code, the time, the thread, the registers,
the callers): a report also holds things of the console's own (its serial number among them), which are not.
"""
import datetime
import struct
import sys
from pathlib import Path


def unpack(b, at=0):
    t = b[at]
    if t < 0x80:
        return t, at + 1
    if t < 0x90:
        return unpack_map(b, at + 1, t & 15)
    if t < 0xA0:
        return unpack_array(b, at + 1, t & 15)
    if t < 0xC0:
        n = t & 31
        return b[at + 1:at + 1 + n].decode(errors="replace"), at + 1 + n
    if t == 0xC0:
        return None, at + 1
    if t in (0xC2, 0xC3):
        return t == 0xC3, at + 1
    if t in (0xC4, 0xC5, 0xC6):
        w = 1 << (t - 0xC4)
        n = int.from_bytes(b[at + 1:at + 1 + w], "big")
        return bytes(b[at + 1 + w:at + 1 + w + n]), at + 1 + w + n
    if t in (0xCA, 0xCB):
        w = 4 if t == 0xCA else 8
        return struct.unpack(">f" if w == 4 else ">d", b[at + 1:at + 1 + w])[0], at + 1 + w
    if 0xCC <= t <= 0xCF:
        w = 1 << (t - 0xCC)
        return int.from_bytes(b[at + 1:at + 1 + w], "big"), at + 1 + w
    if 0xD0 <= t <= 0xD3:
        w = 1 << (t - 0xD0)
        return int.from_bytes(b[at + 1:at + 1 + w], "big", signed=True), at + 1 + w
    if t in (0xD9, 0xDA, 0xDB):
        w = 1 << (t - 0xD9)
        n = int.from_bytes(b[at + 1:at + 1 + w], "big")
        return b[at + 1 + w:at + 1 + w + n].decode(errors="replace"), at + 1 + w + n
    if t in (0xDC, 0xDD):
        w = 2 if t == 0xDC else 4
        return unpack_array(b, at + 1 + w, int.from_bytes(b[at + 1:at + 1 + w], "big"))
    if t in (0xDE, 0xDF):
        w = 2 if t == 0xDE else 4
        return unpack_map(b, at + 1 + w, int.from_bytes(b[at + 1:at + 1 + w], "big"))
    if t >= 0xE0:
        return t - 256, at + 1
    raise ValueError(f"a kind of value this doesn't read: {t:#x}")


def unpack_map(b, at, n):
    out = {}
    for _ in range(n):
        k, at = unpack(b, at)
        v, at = unpack(b, at)
        out[k] = v
    return out, at


def unpack_array(b, at, n):
    out = []
    for _ in range(n):
        v, at = unpack(b, at)
        out.append(v)
    return out, at


SHOWN = ("ErrorCode", "OccurrenceTimestamp", "ProgramId", "ApplicationID", "ThreadName", "AbortFlag", "ExceptionInfo",
         "ProgramCounter", "LinkRegister", "StackPointer", "FramePointer", "FaultAddress", "FaultStatusRegister", "FAR", "ESR",
         "ProgramMappedAddr", "ProgramMappedAddr64", "StackBacktrace", "StackBacktrace64", "GeneralRegisterAarch64",
         "CrashReportHash", "AbortType")


def words(v):
    if isinstance(v, bytes) and len(v) % 8 == 0 and v:
        return " ".join(f"{x:x}" for (x,) in struct.iter_unpack("<Q", v))
    if isinstance(v, int):
        return f"{v:x}"
    return str(v)


folder = Path(sys.argv[1])
only_faults = "--all" not in sys.argv
for path in sorted(folder.glob("[0-9][0-9].bin")):
    try:
        report, _ = unpack(path.read_bytes())
    except (ValueError, IndexError) as error:
        print(path.name, "not read:", error)
        continue
    code = str(report.get("ErrorCode", "?"))
    if only_faults and not code.startswith("2168-"):
        print(f"{path.name}: {code} (not a program's fault; thread {report.get('ThreadName', '?')})")
        continue
    when = report.get("OccurrenceTimestamp")
    print(f"{path.name}: {code}" + (f", {datetime.datetime.fromtimestamp(when, datetime.timezone.utc):%Y-%m-%d %H:%M:%S} UTC" if isinstance(when, int) else ""))
    for key in report:
        if key in SHOWN and key not in ("ErrorCode", "OccurrenceTimestamp"):
            print(f"   {key}: {words(report[key])}")
    extra = [k for k in report if k not in SHOWN and any(s in k for s in ("Register", "Backtrace", "Stack", "Fault", "Exception", "Address", "Dying"))
             and "IP" not in k and "Mac" not in k]
    for key in extra:
        print(f"   {key}: {words(report[key])[:400]}")
