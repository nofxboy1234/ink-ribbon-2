#!/usr/bin/env python3
"""Compile the declarative RPD floorplan into the three ink-level 5 documents.

Data shape
----------
``PLAN[floor]`` is the single source of truth.  It holds the hand-measured
architecture, not raster-traced line soup:

* ``rooms`` -- ``Room(name, rects, size)``.  ``rects`` is the union of
  axis-aligned world rectangles that make the room or corridor (1..16).  A
  ``size`` of 0 means the corridor/space gets a ``room_region`` but no label.
* ``links`` -- ``Link(a, b, width, hidden, at)``.  A link names two rooms that
  share a boundary and compiles exactly one door onto the shared wall.  ``at``
  optionally pins the door near a specific point; otherwise the door sits at
  the midpoint of the longest shared boundary.
* ``stairwells`` / ``ladders`` / ``visgrid`` / ``player`` / ``nav_seed`` --
  measured connector and meta records preserved verbatim from the reference
  survey so the 3D stair and cross-floor behaviour does not move.

Everything else is derived.  Each room union is compiled into its exact
perimeter, shared edges between two rectangles of the same room cancel, the
perimeters of all rooms are split on a common set of axes and deduplicated so
one continuous ``wall`` exists per shared boundary, and every link emits a
``door`` whose centre lies exactly on that wall.

Usage:
    python3 tools/build_rpd_levels.py
"""
from collections import defaultdict
from dataclasses import dataclass, field
from math import ceil, floor as math_floor, hypot
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
LEVELS = ROOT / "levels"

Rect = tuple[float, float, float, float]


@dataclass(frozen=True)
class Room:
    name: str
    rects: tuple[Rect, ...]
    size: float = 0.0  # 0 = corridor/space, region only, no label


@dataclass(frozen=True)
class Link:
    a: str
    b: str
    width: float = 11.0
    hidden: int = 0
    at: tuple[float, float] | None = None


@dataclass(frozen=True)
class Seg:
    """Axis-aligned segment.  axis 'h' fixes y, 'v' fixes x."""

    axis: str
    coord: float
    lo: float
    hi: float


# ---------------------------------------------------------------------------
# The declarative floorplan.  Coordinates are world units with +y south.
# ---------------------------------------------------------------------------
PLAN: dict[str, dict] = {
    "1f": {
        "rooms": [
            Room("Operations Room", ((-382.0, -200.3, -259.3, -70.5),), 9.0),
            Room("West Corridor", ((-259.3, -200.3, -232.7, -47.0),), 0.0),
            Room("Safety Deposit Room", ((-232.7, -200.3, -178.5, -47.0),), 7.0),
            Room("Dark Room", ((-178.5, -200.3, -95.8, -47.0),), 9.0),
            Room("West Hall", ((-231.7, -47.0, -95.8, 3.0),), 0.0),
            Room("West Office", ((-231.7, 3.0, -95.8, 84.5),
                                  (-231.7, 84.5, -173.2, 124.5)), 9.0),
            Room("Reception", ((-173.2, 84.5, -95.8, 156.2),), 9.0),
            Room("Reception Hall", ((-95.8, 3.0, -67.3, 156.2),), 0.0),
            Room("Records Room", ((-343.8, -70.5, -264.8, 124.5),
                                   (-264.8, -47.0, -231.7, 124.5)), 9.0),
            Room("West Hallway", ((-382.0, -70.5, -343.8, 156.2),), 0.0),
            Room("South Corridor", ((-343.8, 124.5, -173.2, 156.2),), 0.0),
            Room("Main Hall", ((-67.3, -151.7, 83.3, 125.5),
                                (-95.8, -200.3, -67.3, 3.0),
                                (-34.3, 125.5, 51.3, 258.5)), 14.0),
            Room("Entrance", ((-114.0, 258.5, 152.7, 331.5),), 12.0),
            Room("Interrogation Room", ((95.3, -151.7, 183.2, -100.0),), 6.0),
            Room("Observation Room", ((95.3, -100.0, 183.2, -48.0),), 6.0),
            Room("East North Hall", ((95.3, -48.0, 183.2, 3.0),), 0.0),
            Room("East Hallway", ((83.3, 3.0, 333.7, 37.2),
                                   (83.3, -48.0, 95.3, 3.0),
                                   (270.2, -75.5, 302.5, 3.0),
                                   (302.5, -75.5, 366.7, -44.2),
                                   (83.3, 37.2, 128.8, 143.0),
                                   (300.2, 37.2, 333.7, 106.3)), 0.0),
            Room("Press Room", ((183.2, -131.5, 270.2, 3.0),), 9.0),
            Room("East Stair Hall", ((270.2, -131.5, 366.7, -75.5),), 0.0),
            Room("Bathroom", ((302.5, -44.2, 366.7, 3.0),), 7.0),
            Room("Break Room", ((366.7, -151.7, 448.0, 27.8),), 9.0),
            Room("East Office", ((128.8, 37.2, 300.2, 174.2),), 9.0),
            Room("Watchman's Room", ((333.7, 3.0, 366.7, 106.3),), 7.0),
            Room("Fire Escape", ((366.7, 27.8, 448.0, 148.2),), 7.0),
            Room("Boiler Yard", ((333.7, -200.0, 448.0, -151.7),), 0.0),
            Room("Boiler Corridor", ((223.0, -246.0, 270.2, -131.5),), 0.0),
            Room("Boiler Room", ((141.5, -246.0, 223.0, -193.0),), 9.0),
        ],
        "links": [
            Link("Operations Room", "West Corridor"),
            Link("West Corridor", "Safety Deposit Room"),
            Link("Safety Deposit Room", "West Hall"),
            Link("West Hall", "Dark Room"),
            Link("West Hall", "West Office"),
            Link("West Office", "Reception"),
            Link("Reception", "Reception Hall"),
            Link("Reception Hall", "West Office"),
            Link("Reception Hall", "Main Hall"),
            Link("Main Hall", "Dark Room", width=42.0, hidden=1,
                 at=(-95.8, -145.0)),
            Link("Main Hall", "Entrance"),
            Link("Main Hall", "East Hallway"),
            Link("Operations Room", "Records Room"),
            Link("West Corridor", "Records Room"),
            Link("Records Room", "West Hallway"),
            Link("Records Room", "West Hall"),
            Link("Records Room", "South Corridor"),
            Link("West Hallway", "South Corridor"),
            Link("South Corridor", "Reception"),
            Link("Interrogation Room", "Observation Room"),
            Link("Observation Room", "East North Hall"),
            Link("East North Hall", "East Hallway", at=(139.5, 3.0)),
            Link("Interrogation Room", "Press Room"),
            Link("Press Room", "East Hallway"),
            Link("Press Room", "East Stair Hall"),
            Link("East Hallway", "East Stair Hall", at=(316.0, -75.5)),
            Link("East Stair Hall", "Break Room"),
            Link("East Hallway", "Bathroom"),
            Link("Bathroom", "Break Room"),
            Link("Break Room", "Watchman's Room"),
            Link("Watchman's Room", "East Hallway"),
            Link("Watchman's Room", "Fire Escape"),
            Link("Break Room", "Fire Escape"),
            Link("East Office", "East Hallway"),
            Link("Break Room", "Boiler Yard"),
            Link("Press Room", "Boiler Corridor"),
            Link("Boiler Corridor", "Boiler Room"),
        ],
        "stairwells": [
            "stairwell 0 1 0 0 1.000 1.000 1 -16.000 -88.000 8.000 -24.000 0 13 0.000 1.000",
            "stairwell 0 1 2 0 1.000 1.000 2 -106.000 -158.000 -64.000 -132.000 0 13 0.000 0.500 -148.000 -158.000 -106.000 -132.000 2 13 0.500 1.000 -148.000 -172.000 -64.000 -158.000 0.500",
            "stairwell 0 1 2 3 0.000 0.680 2 312.000 -128.000 328.000 -92.000 0 13 0.000 0.500 328.000 -129.500 344.000 -91.069 2 13 0.500 1.000 312.000 -152.000 344.000 -128.000 0.500",
            "stairwell 0 1 0 0 1.000 1.000 1 352.000 -152.000 416.000 -136.000 2 13 0.000 1.000",
            "stairwell 0 1 1 0 1.000 1.000 2 368.000 62.000 418.000 76.000 1 13 0.000 0.500 418.000 36.000 432.000 62.000 0 13 0.500 1.000 418.000 62.000 432.000 76.000 0.500",
            "stairwell 0 1 0 0 1.000 1.000 1 64.000 -88.000 88.000 -24.000 0 13 0.000 1.000",
        ],
        "ladders": [],
        "player": "player 12.000 68.000 3.1416",
        "nav_seed": "nav_seed 12.000 68.000",
    },
    "2f": {
        "rooms": [
            Room("Shower Room", ((-304.7, -199.3, -178.3, -146.8),), 11.0),
            Room("Library", ((-223.0, -146.8, -95.8, 85.0),
                             (-178.3, -199.3, -95.8, -146.8)), 13.0),
            Room("Armory", ((-304.7, -146.8, -223.0, -70.0),), 11.0),
            Room("S.T.A.R.S. Office", ((-344.0, -70.0, -223.0, 85.0),), 8.0),
            Room("Linen Room", ((-344.0, 85.0, -223.0, 156.7),), 11.0),
            Room("Lounge", ((-223.0, 85.0, -95.8, 156.7),), 12.0),
            Room("West Corridor", ((-95.8, -200.3, -66.7, 182.5),), 0.0),
            Room("Main Hall", ((-66.7, -151.0, 83.3, 182.5),), 14.0),
            Room("East Corridor", ((83.3, -151.0, 109.5, 182.5),), 0.0),
            Room("Chief's Office", ((109.5, -151.0, 308.8, -45.0),), 11.0),
            Room("Roof", ((308.8, -200.0, 448.0, 27.8),), 13.0),
            Room("Private Collection Room", ((109.5, -45.0, 196.5, 66.2),), 9.0),
            Room("Waiting Room", ((109.5, 66.2, 196.5, 133.3),), 9.0),
            Room("Art Room", ((196.5, -45.0, 308.8, 133.3),), 11.0),
            Room("Fire Escape", ((308.8, 27.8, 448.0, 133.3),), 9.0),
            Room("South Corridor", ((109.5, 133.3, 448.0, 182.5),), 0.0),
        ],
        "links": [
            Link("Shower Room", "Library"),
            Link("Library", "Armory"),
            Link("Library", "S.T.A.R.S. Office"),
            Link("Armory", "S.T.A.R.S. Office"),
            Link("S.T.A.R.S. Office", "Linen Room"),
            Link("Linen Room", "Lounge"),
            Link("Lounge", "Library"),
            Link("Library", "West Corridor"),
            Link("Lounge", "West Corridor"),
            Link("West Corridor", "Main Hall"),
            Link("Main Hall", "East Corridor"),
            Link("East Corridor", "Chief's Office"),
            Link("East Corridor", "Private Collection Room"),
            Link("East Corridor", "Waiting Room"),
            Link("East Corridor", "South Corridor"),
            Link("Private Collection Room", "Chief's Office"),
            Link("Private Collection Room", "Waiting Room"),
            Link("Private Collection Room", "Art Room"),
            Link("Waiting Room", "Art Room"),
            Link("Waiting Room", "South Corridor"),
            Link("Art Room", "South Corridor"),
            Link("Chief's Office", "Roof"),
            Link("Chief's Office", "Art Room", width=24.0, hidden=1,
                 at=(300.0, -45.0)),
            Link("Roof", "Art Room"),
            Link("Roof", "Fire Escape"),
            Link("Art Room", "Fire Escape"),
            Link("Fire Escape", "South Corridor"),
        ],
        "stairwells": [
            "stairwell 1 2 2 0 1.000 1.000 2 -106.000 -158.000 -64.000 -132.000 0 13 1.000 1.500 -148.000 -158.000 -106.000 -132.000 2 13 1.500 2.000 -148.000 -172.000 -64.000 -158.000 1.500",
            "stairwell 1 2 1 0 1.000 1.000 2 -140.000 40.000 -78.000 54.000 1 13 1.000 1.500 -78.000 54.000 -64.000 96.000 2 13 1.500 2.000 -78.000 40.000 -64.000 54.000 1.500",
            "stairwell 1 2 2 3 0.000 0.680 2 312.000 -128.000 328.000 -92.000 0 13 1.000 1.500 328.000 -129.500 344.000 -91.069 2 13 1.500 2.000 312.000 -152.000 344.000 -128.000 1.500",
            "stairwell 1 2 0 0 1.000 1.000 1 288.000 -40.000 312.000 8.000 2 13 1.000 2.000",
        ],
        "ladders": [
            "ladder 1 2 -215.700 -63.700 -212.000 -60.000 -212.000 -60.000 0",
            "ladder 1 2 312.000 -45.700 316.000 -44.000 308.000 -44.000 0",
        ],
        "player": None,
        "nav_seed": "nav_seed 0.000 0.000",
    },
    "3f": {
        "rooms": [
            Room("North Corridor", ((-344.0, -200.0, -255.0, -138.0),), 0.0),
            Room("Library Catwalk", ((-255.0, -200.0, -95.8, -138.0),), 0.0),
            Room("West Storage Room", ((-344.0, -138.0, -255.0, 125.0),), 13.0),
            Room("Library", ((-255.0, -138.0, -95.8, 85.0),), 13.0),
            Room("Clock Tower", ((-255.0, 85.0, -95.8, 156.7),), 12.0),
            Room("Main Hall", ((-95.8, -151.0, 95.3, 156.7),), 13.0),
            Room("East Storage Room", ((95.3, -151.0, 206.7, 3.0),), 10.0),
            Room("East Corridor", ((206.7, -151.0, 250.0, 30.0),), 0.0),
            Room("Balcony", ((250.0, -151.0, 350.0, 30.0),), 11.0),
        ],
        "links": [
            Link("North Corridor", "Library Catwalk"),
            Link("North Corridor", "West Storage Room"),
            Link("Library Catwalk", "Library"),
            Link("West Storage Room", "Library"),
            Link("West Storage Room", "Clock Tower"),
            Link("Library", "Clock Tower"),
            Link("Library", "Main Hall"),
            Link("Clock Tower", "Main Hall", at=(-95.8, 120.0)),
            Link("Main Hall", "East Storage Room"),
            Link("East Storage Room", "East Corridor"),
            Link("East Corridor", "Balcony"),
        ],
        "stairwells": [],
        "ladders": [],
        "player": None,
        "nav_seed": "nav_seed 316.000 -76.000",
    },
}

VISGRID = "visgrid -416.000 -392.000 112 98 8.000 1 1:10976"

EPS = 1e-6
NAV_CELL = 8.0
NAV_RADIUS = 3.2


# ---------------------------------------------------------------------------
# Compilation
# ---------------------------------------------------------------------------
def norm_rect(r: Rect) -> Rect:
    x0, y0, x1, y1 = r
    return (min(x0, x1), min(y0, y1), max(x0, x1), max(y0, y1))


def rect_edges(rect: Rect):
    x0, y0, x1, y1 = norm_rect(rect)
    yield ("v", x0, y0, y1, +1.0)  # interior to the east
    yield ("v", x1, y0, y1, -1.0)  # interior to the west
    yield ("h", y0, x0, x1, +1.0)  # interior to the south
    yield ("h", y1, x0, x1, -1.0)  # interior to the north


def room_perimeter(room: Room) -> list[Seg]:
    groups: dict[tuple[str, float], list[tuple[float, float, float]]] = defaultdict(list)
    for rect in room.rects:
        for axis, coord, lo, hi, side in rect_edges(rect):
            groups[(axis, coord)].append((lo, hi, side))
    out: list[Seg] = []
    for (axis, coord), edges in groups.items():
        cuts = sorted({v for lo, hi, _ in edges for v in (lo, hi)})
        for lo, hi in zip(cuts, cuts[1:]):
            cover = sum(side for a, b, side in edges
                        if a <= lo + EPS and b >= hi - EPS)
            if abs(cover) > EPS:
                out.append(Seg(axis, coord, lo, hi))
    return out


def covered(segs: list[Seg], axis: str, coord: float, lo: float, hi: float) -> bool:
    for s in segs:
        if s.axis == axis and abs(s.coord - coord) < EPS and \
           s.lo <= lo + EPS and s.hi >= hi - EPS:
            return True
    return False


def dedupe_walls(all_perimeters: list[list[Seg]]) -> list[Seg]:
    lines: dict[tuple[str, float], list[Seg]] = defaultdict(list)
    for perim in all_perimeters:
        for s in perim:
            lines[(s.axis, s.coord)].append(s)
    walls: list[Seg] = []
    for (axis, coord), segs in lines.items():
        cuts = sorted({v for s in segs for v in (s.lo, s.hi)})
        kept: list[tuple[float, float]] = []
        for lo, hi in zip(cuts, cuts[1:]):
            if any(s.lo <= lo + EPS and s.hi >= hi - EPS for s in segs):
                if kept and abs(kept[-1][1] - lo) < EPS:
                    kept[-1] = (kept[-1][0], hi)
                else:
                    kept.append((lo, hi))
        walls += [Seg(axis, coord, lo, hi) for lo, hi in kept if hi - lo > EPS]
    walls.sort(key=lambda s: (s.axis, s.coord, s.lo))
    return walls


def shared_boundaries(a: list[Seg], b: list[Seg]) -> list[Seg]:
    pieces: list[Seg] = []
    for sa in a:
        for sb in b:
            if sa.axis != sb.axis or abs(sa.coord - sb.coord) > 1e-4:
                continue
            lo = max(sa.lo, sb.lo)
            hi = min(sa.hi, sb.hi)
            if hi - lo > EPS:
                pieces.append(Seg(sa.axis, sa.coord, lo, hi))
    return pieces


def wall_of(walls: list[Seg], axis: str, coord: float,
            value: float) -> Seg | None:
    for w in walls:
        if w.axis == axis and abs(w.coord - coord) < 1e-4 and \
           w.lo - 1e-4 <= value <= w.hi + 1e-4:
            return w
    return None


@dataclass
class CompiledDoor:
    wall: Seg
    t: float
    width: float
    hidden: int
    rooms: tuple[str, str]


@dataclass
class CompiledFloor:
    rooms: list[Room]
    walls: list[Seg]
    doors: list[CompiledDoor]
    perimeters: dict[str, list[Seg]] = field(default_factory=dict)

    def wall_id(self, wall: Seg) -> int:
        return self.walls.index(wall) + 1


def compile_floor(plan: dict) -> CompiledFloor:
    rooms: list[Room] = list(plan["rooms"])
    names = [r.name for r in rooms]
    if len(set(names)) != len(names):
        raise SystemExit("duplicate room name in plan")

    # --- room rectangles must tile without overlap -------------------------
    all_rects: list[tuple[str, Rect]] = []
    for room in rooms:
        if not 1 <= len(room.rects) <= 16:
            raise SystemExit(f"{room.name}: rect count {len(room.rects)}")
        for rect in room.rects:
            x0, y0, x1, y1 = norm_rect(rect)
            if x1 - x0 <= EPS or y1 - y0 <= EPS:
                raise SystemExit(f"{room.name}: degenerate rect {rect}")
            all_rects.append((room.name, (x0, y0, x1, y1)))
    for i in range(len(all_rects)):
        room_a, a = all_rects[i]
        for j in range(i + 1, len(all_rects)):
            room_b, b = all_rects[j]
            if room_a == room_b:
                continue
            w = min(a[2], b[2]) - max(a[0], b[0])
            h = min(a[3], b[3]) - max(a[1], b[1])
            if w > EPS and h > EPS:
                raise SystemExit(
                    f"rooms overlap: {room_a} {a} / {room_b} {b} "
                    f"({w:.2f}x{h:.2f})")

    perimeters = {room.name: room_perimeter(room) for room in rooms}
    walls = dedupe_walls(list(perimeters.values()))

    # every perimeter span must survive as a wall
    for room in rooms:
        for seg in perimeters[room.name]:
            if not covered(walls, seg.axis, seg.coord, seg.lo, seg.hi):
                raise SystemExit(
                    f"{room.name}: perimeter {seg} missing from wall set")

    # --- doors on shared boundaries ---------------------------------------
    doors: list[CompiledDoor] = []
    for link in plan["links"]:
        a, b = link.a, link.b
        if a not in perimeters or b not in perimeters:
            raise SystemExit(f"link names unknown room: {a} / {b}")
        pieces = shared_boundaries(perimeters[a], perimeters[b])
        if not pieces:
            raise SystemExit(f"link {a} <-> {b}: no shared boundary")
        anchor = link.at
        if anchor is None:
            longest = max(pieces, key=lambda s: s.hi - s.lo)
            mid = (longest.lo + longest.hi) * 0.5
            anchor = ((longest.coord, mid) if longest.axis == "v"
                      else (mid, longest.coord))
        pieces.sort(key=lambda s: hypot(
            (anchor[0] - (s.coord if s.axis == "v" else
                          min(max(anchor[0], s.lo), s.hi))),
            (anchor[1] - (min(max(anchor[1], s.lo), s.hi)
                          if s.axis == "v" else s.coord))))
        piece = pieces[0]
        value = anchor[1] if piece.axis == "v" else anchor[0]
        value = min(max(value, piece.lo + 0.5), piece.hi - 0.5)
        wall = wall_of(walls, piece.axis, piece.coord, value)
        if wall is None:
            raise SystemExit(f"link {a} <-> {b}: no host wall at {piece}")
        length = wall.hi - wall.lo
        width = min(link.width, length - 0.5)
        if width < 8.0:
            raise SystemExit(
                f"link {a} <-> {b}: shared wall {length:.1f} too short for a door")
        t = (value - wall.lo) / length
        half = width * 0.5 / length
        t = min(max(t, half), 1.0 - half)
        center = (wall.coord, wall.lo + t * length) if wall.axis == "v" \
            else (wall.lo + t * length, wall.coord)
        if link.at is not None:
            # The anchor is a placement hint: the door must still cover it.
            anchor_on_wall = (wall.coord, anchor[1]) if wall.axis == "v" \
                else (anchor[0], wall.coord)
            if hypot(center[0] - anchor_on_wall[0],
                     center[1] - anchor_on_wall[1]) > width * 0.5 + 0.5:
                raise SystemExit(
                    f"link {a} <-> {b}: door misses anchor by more than half")
        doors.append(CompiledDoor(wall, t, width, link.hidden, (a, b)))

    # doors on one wall must not overlap
    for i in range(len(doors)):
        for j in range(i + 1, len(doors)):
            d0, d1 = doors[i], doors[j]
            if d0.wall is not d1.wall:
                continue
            c0, c1 = d0.t, d1.t
            h0 = d0.width * 0.5 / (d0.wall.hi - d0.wall.lo)
            h1 = d1.width * 0.5 / (d1.wall.hi - d1.wall.lo)
            if min(c0 + h0, c1 + h1) - max(c0 - h0, c1 - h1) > EPS:
                raise SystemExit(
                    f"doors overlap on wall {d0.wall}: {d0.rooms} {d1.rooms}")

    # --- every room must be reachable through the door graph --------------
    adjacency: dict[str, set[str]] = defaultdict(set)
    for door in doors:
        a, b = door.rooms
        adjacency[a].add(b)
        adjacency[b].add(a)
    start = "Main Hall"
    seen, stack = {start}, [start]
    while stack:
        cur = stack.pop()
        for nxt in adjacency[cur]:
            if nxt not in seen:
                seen.add(nxt)
                stack.append(nxt)
    missing = [r.name for r in rooms if r.name not in seen]
    if missing:
        raise SystemExit(f"door graph leaves rooms unreachable: {missing}")

    return CompiledFloor(rooms, walls, doors, perimeters)


# ---------------------------------------------------------------------------
# Reachability preview.  Mirrors nav_build's 4-neighbour flood from the
# placed player or nav seed so a bad floorplan fails here, before the C tests.
# ---------------------------------------------------------------------------
def _seg_dist(p, a, b) -> float:
    px, py = p
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 <= 1e-12:
        return hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return hypot(px - (ax + dx * t), py - (ay + dy * t))


def _seg_seg_dist(a, b, c, d) -> float:
    def orient(p, q, r):
        return (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])

    def on(p, q, r):
        return min(p[0], r[0]) - EPS <= q[0] <= max(p[0], r[0]) + EPS and \
               min(p[1], r[1]) - EPS <= q[1] <= max(p[1], r[1]) + EPS

    o1, o2 = orient(a, b, c), orient(a, b, d)
    o3, o4 = orient(c, d, a), orient(c, d, b)
    if (o1 * o2 < 0 and o3 * o4 < 0) or \
       (abs(o1) <= EPS and on(a, c, b)) or (abs(o2) <= EPS and on(a, d, b)) or \
       (abs(o3) <= EPS and on(c, a, d)) or (abs(o4) <= EPS and on(c, b, d)):
        return 0.0
    return min(_seg_dist(a, c, d), _seg_dist(b, c, d),
               _seg_dist(c, a, b), _seg_dist(d, a, b))


def _solid_spans(walls: list[Seg], doors: list[CompiledDoor]) -> list[tuple]:
    out = []
    for wall in walls:
        length = wall.hi - wall.lo
        holes = []
        for door in doors:
            if door.wall is not wall:
                continue
            half = door.width * 0.5 / length
            pad = NAV_RADIUS / length
            holes.append((max(0.0, door.t - half - pad),
                          min(1.0, door.t + half + pad)))
        holes.sort()
        start = 0.0
        for a, b in holes:
            if a > start + EPS:
                out.append(_span_seg(wall, start, a))
            start = max(start, b)
        if start < 1.0 - EPS:
            out.append(_span_seg(wall, start, 1.0))
    return out


def _span_seg(wall: Seg, t0: float, t1: float):
    a = wall.lo + t0 * (wall.hi - wall.lo)
    b = wall.lo + t1 * (wall.hi - wall.lo)
    if wall.axis == "v":
        return (wall.coord, a, wall.coord, b)
    return (a, wall.coord, b, wall.coord)


def nav_preview(compiled: CompiledFloor, seed: tuple[float, float],
                stair_rects: list[Rect],
                mouths: list[tuple[tuple[float, float], str]],
                labels: list[tuple[float, float, str]],
                targets: tuple[tuple[float, float], ...]) -> list[str]:
    xs = [w.coord for w in compiled.walls if w.axis == "v"]
    ys = [w.coord for w in compiled.walls if w.axis == "h"]
    for x0, y0, x1, y1 in stair_rects:
        xs += [x0, x1]
        ys += [y0, y1]
    for x, y, _ in labels:
        xs.append(x)
        ys.append(y)
    minx, maxx = min(xs), max(xs)
    miny, maxy = min(ys), max(ys)
    pad = NAV_CELL * 2.0
    ox = math_floor((minx - pad) / NAV_CELL) * NAV_CELL
    oy = math_floor((miny - pad) / NAV_CELL) * NAV_CELL
    maxx = ceil((maxx + pad) / NAV_CELL) * NAV_CELL
    maxy = ceil((maxy + pad) / NAV_CELL) * NAV_CELL
    cols = int((maxx - ox) / NAV_CELL)
    rows = int((maxy - oy) / NAV_CELL)

    solid = _solid_spans(compiled.walls, compiled.doors)

    def clear(p) -> bool:
        return all(_seg_dist(p, s[:2], s[2:]) >= NAV_RADIUS - 1e-6
                   for s in solid)

    def cell_at(p):
        return (int(math_floor((p[0] - ox) / NAV_CELL)),
                int(math_floor((p[1] - oy) / NAV_CELL)))

    center = lambda cx, cy: (ox + (cx + 0.5) * NAV_CELL,
                             oy + (cy + 0.5) * NAV_CELL)
    open_ = [[False] * cols for _ in range(rows)]
    for cy in range(rows):
        for cx in range(cols):
            open_[cy][cx] = clear(center(cx, cy))
    sx, sy = cell_at(seed)
    if not (0 <= sx < cols and 0 <= sy < rows):
        return ["nav seed outside preview grid"]
    if not open_[sy][sx]:
        return ["nav seed is not walkable"]
    stack = [(sx, sy)]
    open_[sy][sx] = True
    seen = {(sx, sy)}
    while stack:
        cx, cy = stack.pop()
        ci = center(cx, cy)
        for nx, ny in ((cx + 1, cy), (cx - 1, cy), (cx, cy + 1), (cx, cy - 1)):
            if not (0 <= nx < cols and 0 <= ny < rows) or (nx, ny) in seen:
                continue
            nj = center(nx, ny)
            if not open_[ny][nx]:
                continue
            if any(_seg_seg_dist(ci, nj, s[:2], s[2:]) < NAV_RADIUS - 1e-6
                   for s in solid):
                continue
            seen.add((nx, ny))
            stack.append((nx, ny))

    problems = []
    for room in compiled.rooms:
        ok = False
        for x0, y0, x1, y1 in room.rects:
            for cy in range(rows):
                for cx in range(cols):
                    p = center(cx, cy)
                    if (cx, cy) in seen and x0 < p[0] < x1 and \
                       y0 < p[1] < y1:
                        ok = True
                        break
                if ok:
                    break
            if ok:
                break
        if not ok:
            problems.append(f"{room.name}: no reachable nav cell")
    for x, y, text in labels:
        cx, cy = cell_at((x, y))
        if not (0 <= cx < cols and 0 <= cy < rows) or (cx, cy) not in seen:
            problems.append(f"label '{text}' at ({x:.1f},{y:.1f}) unreachable")
    for pt, tag in mouths:
        cx, cy = cell_at(pt)
        if not (0 <= cx < cols and 0 <= cy < rows) or (cx, cy) not in seen:
            problems.append(
                f"stairwell {tag} mouth ({pt[0]:.1f},{pt[1]:.1f}) blocked")
    for pt in targets:
        cx, cy = cell_at(pt)
        if not (0 <= cx < cols and 0 <= cy < rows) or (cx, cy) not in seen:
            problems.append(
                f"harness target ({pt[0]:.1f},{pt[1]:.1f}) blocked")
    return problems


HARNESS_TARGETS = {0: ((316.0, -76.0), (296.0, -95.5)),
                   1: ((316.0, -76.0),), 2: ((296.0, -95.5),)}

DIRS = {0: (0.0, -1.0), 1: (1.0, 0.0), 2: (0.0, 1.0), 3: (-1.0, 0.0)}


def _stair_mouths(line: str):
    p = line.split()
    count = int(p[7])
    idx = 8
    flights = []
    for _ in range(count):
        x0, y0, x1, y1 = map(float, p[idx:idx + 4])
        direction, _steps, z0, z1 = int(p[idx + 4]), int(p[idx + 5]), \
            float(p[idx + 6]), float(p[idx + 7])
        flights.append(((x0, y0, x1, y1), direction, z0, z1))
        idx += 8

    def end_center(rect, direction, high: bool):
        x0, y0, x1, y1 = rect
        if direction in (1, 3):
            y = (y0 + y1) / 2.0
            x = x1 if direction == 1 else x0
            return (x1, y) if high != (direction == 3) else (x0, y)
        x = (x0 + x1) / 2.0
        y = y0 if direction == 0 else y1
        return (x, y0) if high != (direction == 2) else (x, y1)

    low_rect, low_dir, _, _ = flights[0]
    high_rect, high_dir, _, _ = flights[-1]
    lx, ly = end_center(low_rect, low_dir, False)
    hx, hy = end_center(high_rect, high_dir, True)
    dx, dy = DIRS[low_dir]
    low = (lx - dx * 4.0, ly - dy * 4.0)
    dx, dy = DIRS[high_dir]
    high = (hx + dx * 4.0, hy + dy * 4.0)
    return low, high


# ---------------------------------------------------------------------------
# Emission
# ---------------------------------------------------------------------------
def emit(floor: CompiledFloor, plan: dict) -> str:
    # One shape per room so the editor groups each room's outline together.
    shape_ids: dict[str, int] = {}
    shape_walls: dict[str, list[Seg]] = defaultdict(list)
    for wall in floor.walls:
        best, best_len = None, 0.0
        for room in floor.rooms:
            overlap = sum(max(0.0, min(wall.hi, s.hi) - max(wall.lo, s.lo))
                          for s in floor.perimeters[room.name]
                          if s.axis == wall.axis and
                          abs(s.coord - wall.coord) < 1e-4)
            if overlap > best_len:
                best, best_len = room.name, overlap
        if best is None:
            raise SystemExit(f"wall {wall} has no owning room")
        shape_walls[best].append(wall)
    for room in floor.rooms:
        if shape_walls[room.name]:
            shape_ids[room.name] = len(shape_ids) + 1

    lines = ["ink-level 5"]
    for name, sid in shape_ids.items():
        closed = 1 if len(shape_walls[name]) >= 3 else 0
        lines.append(f"shape {sid} {closed} 0")
    for wid, wall in enumerate(floor.walls, 1):
        owner = next(n for n, sid in shape_ids.items()
                     if any(w is wall for w in shape_walls[n]))
        x1, y1, x2, y2 = ((wall.coord, wall.lo, wall.coord, wall.hi)
                          if wall.axis == "v" else
                          (wall.lo, wall.coord, wall.hi, wall.coord))
        lines.append("wall %d %d %.3f %.3f %.3f %.3f" %
                     (wid, shape_ids[owner], x1, y1, x2, y2))
    for door in floor.doors:
        lines.append("door %d %d %.4f %.3f %d" %
                     (0, floor.wall_id(door.wall), door.t, door.width,
                      door.hidden))
    for room in floor.rooms:
        rects = " ".join("%.3f %.3f %.3f %.3f" % r for r in room.rects)
        lines.append("room_region 0 %d %s | %s" %
                     (len(room.rects), rects, room.name))
    for room in floor.rooms:
        if room.size <= 0.0:
            continue
        x0, y0, x1, y1 = max(room.rects,
                            key=lambda r: (r[2] - r[0]) * (r[3] - r[1]))
        lines.append("label %.3f %.3f %.3f %s" %
                     ((x0 + x1) * 0.5, (y0 + y1) * 0.5, room.size, room.name))
    lines += plan["stairwells"]
    lines += plan["ladders"]
    lines.append(VISGRID)
    if plan["player"]:
        lines.append(plan["player"])
    lines.append(plan["nav_seed"])
    return "\n".join(lines) + "\n"


def main() -> int:
    LEVELS.mkdir(exist_ok=True)
    files = {
        "1f": "re2-library-1f.lvl",
        "2f": "re2-library-2f.lvl",
        "3f": "re2-library.lvl",
    }
    failed = False
    FLOOR_INDEX = {"1f": 0, "2f": 1, "3f": 2}
    for key, name in files.items():
        plan = PLAN[key]
        floor = compile_floor(plan)
        labels = [((max(r.rects, key=lambda b: (b[2] - b[0]) * (b[3] - b[1]))[0] +
                    max(r.rects, key=lambda b: (b[2] - b[0]) * (b[3] - b[1]))[2]) * 0.5,
                   (max(r.rects, key=lambda b: (b[2] - b[0]) * (b[3] - b[1]))[1] +
                    max(r.rects, key=lambda b: (b[2] - b[0]) * (b[3] - b[1]))[3]) * 0.5,
                   r.name)
                  for r in floor.rooms if r.size > 0.0]
        seed = (12.0, 68.0) if key == "1f" else \
               ((0.0, 0.0) if key == "2f" else (316.0, -76.0))
        stair_rects = []
        for line in plan["stairwells"]:
            tok = line.split()
            for i in range(8, 8 + 8 * int(tok[7]), 8):
                stair_rects.append(tuple(map(float, tok[i:i + 4])))
        mouths = []
        for line in (PLAN["1f"]["stairwells"] + PLAN["2f"]["stairwells"]):
            low_floor, high_floor = int(line.split()[1]), int(line.split()[2])
            low_mouth, high_mouth = _stair_mouths(line)
            if low_floor == FLOOR_INDEX[key]:
                mouths.append((low_mouth, "low"))
            if high_floor == FLOOR_INDEX[key]:
                mouths.append((high_mouth, "high"))
        problems = nav_preview(floor, seed, stair_rects, mouths, labels,
                               HARNESS_TARGETS[FLOOR_INDEX[key]])
        if problems:
            failed = True
            print(f"{name}: FLOORPLAN CHECK FAILED")
            for problem in problems:
                print("  " + problem)
        else:
            print(f"{name}: floorplan check ok")
        (LEVELS / name).write_text(emit(floor, plan))
        print(f"{name}: walls={len(floor.walls)} doors={len(floor.doors)} "
              f"rooms={len(floor.rooms)} "
              f"labels={sum(1 for r in floor.rooms if r.size > 0)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
