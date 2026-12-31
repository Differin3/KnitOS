#!/usr/bin/env python3
"""Generate user/www_index.h from user/www_index.html (embedded default page)."""
from pathlib import Path
import sys


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    src = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "user" / "www_index.html"
    dst = Path(sys.argv[2]) if len(sys.argv) > 2 else root / "user" / "www_index.h"
    data = src.read_bytes()
    lines = ["/* Generated from user/www_index.html; do not edit by hand. */",
             "#ifndef KNITOS_WWW_INDEX_H",
             "#define KNITOS_WWW_INDEX_H",
             "static const char default_index[] = {"]
    for i in range(0, len(data), 12):
        chunk = data[i:i + 12]
        lines.append("    " + ", ".join("0x%02x" % b for b in chunk) + ",")
    lines.append("    0x00")
    lines.append("};")
    lines.append("#endif")
    dst.write_text("\n".join(lines) + "\n", encoding="ascii")
    print("gen-www-index: %s -> %s (%d bytes)" % (src, dst, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
