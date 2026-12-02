"""Split a NUP into numbered parts for direct loading on a FAT32 card."""

import argparse
import os
import struct
from pathlib import Path

MIB = 1 << 20
MAX_PARTS = 999


def split_nup(source, output_dir, part_mib):
    part_size = part_mib * MIB
    if not 1 <= part_mib <= 4095:
        raise ValueError("Part size must be between 1 and 4095 MiB.")
    if source.suffix.lower() != ".nup":
        raise ValueError("Select the original .nup file.")

    with source.open("rb") as original:
        before = os.fstat(original.fileno())
        header = original.read(0x80)
        if len(header) != 0x80 or header[:4] != b"NUP\x01":
            raise ValueError("The source does not have a NUP v1 header.")
        size = struct.unpack_from("<Q", header, 0x40)[0]
        if size != before.st_size:
            raise ValueError("The source size differs from the size in the NUP header.")
        count = (size + part_size - 1) // part_size
        if count > MAX_PARTS:
            raise ValueError(f"This split would exceed {MAX_PARTS} parts. Increase the part size.")

        output_dir.mkdir(parents=True, exist_ok=True)
        prefix = source.name.casefold() + "."
        for entry in output_dir.iterdir():
            name = entry.name.casefold()
            suffix = name[len(prefix):]
            if name.startswith(prefix) and len(suffix) == 3 and suffix.isdecimal():
                raise FileExistsError(f"Numbered parts already exist in {output_dir}. Choose another output folder.")

        created = []
        try:
            # Write .001 last so the launcher only discovers a complete set.
            for index in (*range(2, count + 1), 1):
                offset = (index - 1) * part_size
                original.seek(offset)
                length = remaining = min(part_size, size - offset)
                target = output_dir / f"{source.name}.{index:03d}"
                with target.open("xb") as part:
                    created.append(target)
                    while remaining:
                        data = original.read(min(MIB, remaining))
                        if not data:
                            raise OSError("The source ended before the split was complete.")
                        part.write(data)
                        remaining -= len(data)
                print(f"Wrote {target.name} ({length:,} bytes)", flush=True)
            after = os.fstat(original.fileno())
            if (after.st_size, after.st_mtime_ns) != (before.st_size, before.st_mtime_ns):
                raise OSError("The source changed during the split.")
        except (OSError, KeyboardInterrupt):
            for target in reversed(created):
                target.unlink(missing_ok=True)
            raise
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Original .nup file")
    parser.add_argument("-o", "--output-dir", type=Path, help="Destination folder (default: beside the original)")
    parser.add_argument("--part-mib", type=int, default=2048, help="Part size in MiB (default: 2048)")
    args = parser.parse_args()
    output_dir = args.output_dir if args.output_dir is not None else args.source.parent
    try:
        count = split_nup(args.source, output_dir, args.part_mib)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")
    except KeyboardInterrupt:
        parser.exit(130, f"\n{parser.prog}: split cancelled\n")
    print(f"Created {count} part(s) in {output_dir}. Keep all parts together.")


if __name__ == "__main__":
    main()
