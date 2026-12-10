#!/usr/bin/env python3
"""Overlay generated RPD 1F-3F .lvl files onto the stitched reference panoramas.

Usage:
    python3 docs/re2-overhaul/verify_rpd_layout.py [out_dir]

Reads:
    levels/re2-library-1f.lvl -> docs/re2-overhaul/ref/aligned_1f.png
    levels/re2-library-2f.lvl -> docs/re2-overhaul/ref/aligned_2f.png
    levels/re2-library.lvl    -> docs/re2-overhaul/ref/aligned_3f.png

Writes:
    <out_dir>/overlay_1f.png, overlay_2f.png, overlay_3f.png
"""
from pathlib import Path
import sys
import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent.parent.parent
REF = Path(__file__).resolve().parent / "ref"
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/tmp/re2-layout-check")
OUT.mkdir(parents=True, exist_ok=True)

ORIGIN_X, ORIGIN_Y = 1280.0, 1200.0
SCALE = 3.0


def w2p(wx: float, wy: float) -> tuple[int, int]:
    return (int(round(ORIGIN_X + wx * SCALE)), int(round(ORIGIN_Y + wy * SCALE)))


def parse_level(path: Path):
    walls = {}
    doors = []
    stairwells = []
    ladders = []
    rooms = []
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        kind = parts[0]
        if kind == "wall" and len(parts) >= 7:
            wid = int(parts[1])
            ax, ay, bx, by = map(float, parts[3:7])
            detail = (len(parts) >= 9 and parts[8] == "1") or (len(parts) == 8 and parts[7] == "1")
            walls[wid] = (ax, ay, bx, by, detail)
        elif kind == "door" and len(parts) >= 5:
            col = int(parts[1])
            wid = int(parts[2])
            t = float(parts[3])
            w = float(parts[4])
            hidden = len(parts) >= 6 and parts[5] == "1"
            doors.append((col, wid, t, w, hidden))
        elif kind == "stairwell" and len(parts) >= 8:
            nf = int(parts[7])
            flights = []
            idx = 8
            for _ in range(nf):
                if idx + 7 < len(parts):
                    x0, y0, x1, y1 = map(float, parts[idx:idx + 4])
                    flights.append((x0, y0, x1, y1))
                    idx += 8
            stairwells.append(flights)
        elif kind == "ladder" and len(parts) >= 9:
            px, py = float(parts[3]), float(parts[4])
            ladders.append((px, py))
        elif kind == "room_region" and len(parts) >= 4:
            left = line.split("|")[0].split()
            nr = int(left[2])
            rects = []
            for k in range(nr):
                base = 3 + k * 4
                if base + 3 < len(left):
                    rects.append(tuple(map(float, left[base:base + 4])))
            rooms.append(rects)
    return walls, doors, stairwells, ladders, rooms


FLOORS = [
    ("1f", ROOT / "levels/re2-library-1f.lvl", REF / "aligned_1f.png"),
    ("2f", ROOT / "levels/re2-library-2f.lvl", REF / "aligned_2f.png"),
    ("3f", ROOT / "levels/re2-library.lvl", REF / "aligned_3f.png"),
]

for tag, lvl_path, ref_path in FLOORS:
    im = cv2.imread(str(ref_path))
    if im is None:
        raise SystemExit(f"missing reference image: {ref_path}")
    walls, doors, stairwells, ladders, rooms = parse_level(lvl_path)
    ov = im.copy()
    # Room regions in faint purple tint
    for rects in rooms:
        for (x0, y0, x1, y1) in rects:
            p0, p1 = w2p(x0, y0), w2p(x1, y1)
            cv2.rectangle(ov, p0, p1, (140, 60, 140), 1)
    # Walls in bright cyan (normal) or yellow (detail)
    for (ax, ay, bx, by, detail) in walls.values():
        col = (0, 220, 255) if detail else (255, 255, 0)
        cv2.line(ov, w2p(ax, ay), w2p(bx, by), col, 2)
    # Visible doors in magenta, hidden archways in green
    for (dcol, wid, t, width, hidden) in doors:
        if wid not in walls:
            continue
        ax, ay, bx, by, _ = walls[wid]
        dx, dy = bx - ax, by - ay
        ln = max((dx * dx + dy * dy) ** 0.5, 1e-4)
        half = (width * 0.5) / ln
        p0 = w2p(ax + dx * max(0.0, t - half), ay + dy * max(0.0, t - half))
        p1 = w2p(ax + dx * min(1.0, t + half), ay + dy * min(1.0, t + half))
        cv2.line(ov, p0, p1, (0, 255, 0) if hidden else (255, 0, 255), 5)
    # Stairwells in bright green boxes
    for flights in stairwells:
        for (x0, y0, x1, y1) in flights:
            cv2.rectangle(ov, w2p(x0, y0), w2p(x1, y1), (0, 255, 80), 2)
    # Ladders in bright orange circles
    for (lx, ly) in ladders:
        cv2.circle(ov, w2p(lx, ly), 14, (0, 140, 255), 3)

    out_path = OUT / f"overlay_{tag}.png"
    cv2.imwrite(str(out_path), ov)
    print(f"{tag}: walls={len(walls)} doors={len(doors)} stairwells={len(stairwells)} "
          f"ladders={len(ladders)} rooms={len(rooms)} -> {out_path}")
