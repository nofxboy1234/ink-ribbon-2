#!/usr/bin/env python3
"""Materialize the traced RE2 Remake RPD 1F-3F ink-level 5 documents.

The checked-in ``tools/rpd_base/`` files are the pixel-registered traces of
``docs/re2-overhaul/ref/aligned_*.png`` (world transform
``wx=(px-1280)/3``, ``wy=(py-1200)/3``).  Keeping them separate from the
runtime levels makes regeneration deterministic and lets the layout verifier
run against a fresh build.

Usage:
    python3 tools/build_rpd_levels.py [--check]
"""
from __future__ import annotations
import argparse
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASE = Path(__file__).resolve().parent / "rpd_base"
TARGET = ROOT / "levels"
FILES = {
    "re2-library-1f.lvl": "1F",
    "re2-library-2f.lvl": "2F",
    "re2-library.lvl": "3F",
}


def validate(path: Path) -> None:
    lines = path.read_text(encoding="utf-8").splitlines()
    if not lines or lines[0].strip() != "ink-level 5":
        raise SystemExit(f"{path}: expected ink-level 5")
    counts = {}
    for raw in lines[1:]:
        tag = raw.split(None, 1)[0] if raw.strip() else ""
        if tag:
            counts[tag] = counts.get(tag, 0) + 1
    for required in ("wall", "door", "room_region", "visgrid"):
        if not counts.get(required):
            raise SystemExit(f"{path}: missing {required} records")
    print(f"  {path.name}: rooms={counts.get('room_region', 0)} "
          f"doors={counts.get('door', 0)} "
          f"stairwells={counts.get('stairwell', 0)} "
          f"ladders={counts.get('ladder', 0)}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true",
                    help="validate the base documents without writing")
    args = ap.parse_args()
    for name, floor in FILES.items():
        src = BASE / name
        if not src.exists():
            raise SystemExit(f"missing traced base: {src}")
        print(f"{floor}: {src}")
        validate(src)
        if not args.check:
            TARGET.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, TARGET / name)
    if args.check:
        print("base levels valid")
    else:
        print(f"wrote {len(FILES)} levels to {TARGET}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
