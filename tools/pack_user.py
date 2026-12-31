#!/usr/bin/env python3
"""Pack user-space ELF binaries into the KnitOS initramfs module.

Format (little-endian):
    magic "KUA1"
    u32 count
    repeated count times:
        u32 name_len
        u32 data_len
        u8  name[name_len]   (no NUL, basename only)
        u8  data[data_len]
"""
import os
import struct
import sys

# Must match RAMFS_FILE_MAX in kernel/ramfs.h: ramfs rejects larger files
# instead of silently truncating them.
MAX_FILE_BYTES = 524288


def main():
    if len(sys.argv) < 3:
        print("usage: pack_user.py <out.img> <file.elf>...", file=sys.stderr)
        return 2
    out = sys.argv[1]
    files = sys.argv[2:]
    entries = []
    seen = set()
    for path in files:
        if not os.path.isfile(path):
            print("pack_user: missing %s" % path, file=sys.stderr)
            return 1
        name = os.path.basename(path)
        if name in seen:
            print("pack_user: duplicate %s" % name, file=sys.stderr)
            return 1
        seen.add(name)
        with open(path, "rb") as f:
            data = f.read()
        if not data or len(name) > 63:
            print("pack_user: bad file %s" % path, file=sys.stderr)
            return 1
        if len(data) > MAX_FILE_BYTES:
            print("pack_user: %s is %d bytes (ramfs limit %d)" %
                  (path, len(data), MAX_FILE_BYTES), file=sys.stderr)
            return 1
        entries.append((name.encode("utf-8"), data))

    total = 8 + sum(8 + len(n) + len(d) for n, d in entries)
    tmp = out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"KUA1")
        f.write(struct.pack("<I", len(entries)))
        for name, data in entries:
            f.write(struct.pack("<II", len(name), len(data)))
            f.write(name)
            f.write(data)
    os.replace(tmp, out)
    print("pack_user: %s (%d files, %d bytes)" % (out, len(entries), total))
    return 0


if __name__ == "__main__":
    sys.exit(main())
