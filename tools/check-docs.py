#!/usr/bin/env python3
"""Check that required Russian/English documentation pairs exist.

The policy is in docs/LANGUAGE_POLICY.{md,ru.md}.  A markdown file under
docs/ must be registered either as a bilingual pair or as an explicit legacy
single-language document.  New architecture/user docs should be added as
pairs, not to LEGACY.
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent

# (English, Russian)
PAIRS = [
    ("README.md", "README.ru.md"),
    ("docs/ARCHITECTURE.md", "docs/ARCHITECTURE.ru.md"),
    ("docs/FS.md", "docs/FS.ru.md"),
    ("docs/GLOSSARY.md", "docs/GLOSSARY.ru.md"),
    ("docs/LANGUAGE_POLICY.md", "docs/LANGUAGE_POLICY.ru.md"),
]

# Still single-language; convert them to PAIRS as translations are written.
LEGACY = {
    "docs/ANALYSIS.md": "ru",
    "docs/DRIVER_MANAGER.md": "ru",
    "docs/KERNEL_API.md": "ru",
    "docs/LUA.md": "ru",
    "docs/HTTPS.md": "ru",
    "docs/APP_LAYER.md": "ru",
    "docs/NETWORK_TESTS.md": "ru",
    "docs/SYSCALL_API.md": "ru",
    "docs/SSH.md": "ru",
}


def main() -> int:
    errors = []
    known = set(LEGACY)
    for en, ru in PAIRS:
        known.add(en)
        known.add(ru)
    for pair in PAIRS:
        for rel in pair:
            p = ROOT / rel
            if not p.is_file():
                errors.append("missing required document: %s" % rel)
            elif p.stat().st_size == 0:
                errors.append("empty document: %s" % rel)
    for rel in LEGACY:
        p = ROOT / rel
        if not p.is_file():
            errors.append("legacy document missing: %s" % rel)
    docs = sorted((ROOT / "docs").glob("*.md"))
    for p in docs:
        rel = p.relative_to(ROOT).as_posix()
        if rel not in known:
            errors.append(
                "unregistered document %s (add it to PAIRS or LEGACY in "
                "tools/check-docs.py)" % rel
            )
    if errors:
        for e in errors:
            print("check-docs: " + e, file=sys.stderr)
        return 1
    print("check-docs: %d bilingual pairs, %d legacy documents" %
          (len(PAIRS), len(LEGACY)))
    for rel, lang in sorted(LEGACY.items()):
        print("  legacy[%s]: %s" % (lang, rel))
    return 0


if __name__ == "__main__":
    sys.exit(main())
