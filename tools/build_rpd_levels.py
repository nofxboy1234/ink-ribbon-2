#!/usr/bin/env python3
"""Compile the pixel-measured declarative RPD 1F-3F floorplan into ink-level 5.

Data shape
----------
``PLAN[floor]`` is the single source of truth, measured directly from the
pixel-aligned RE2 Remake reference panoramas under
``docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png`` (``wx = (px - 1280) / 3``,
``wy = (py - 1200) / 3``):

* ``rooms`` -- ``Room(name, rects, size, label_pos)``. ``rects`` is a union of
  non-overlapping axis-aligned world rectangles (1..16). Shared edges inside a
  room cancel automatically; open atrium/bookcase/shaft voids are carved simply
  by omitting them from ``rects``.
* ``open_joins`` -- pairs of adjacent rooms whose shared boundary is an open
  passage/archway with no wall drawn in the reference; those shared spans are
  cancelled out during wall compilation.
* ``links`` -- ``Link(a, b, width, hidden, at)``. Places a door on the shared
  wall between two rooms (or explicit wall coordinate when ``at`` is given).
* ``extra_walls`` -- ``ExtraWall(x1, y1, x2, y2, detail)`` for interior partial
  dividers (``detail=0``) and architectural reference lines ignored by nav
  (``detail=1``, such as Main Hall's angled north V-alcove, U-desk, indoor
  steps, and Clock Tower's central platform).
* ``stairwells`` / ``ladders`` / ``visgrid`` / ``player`` / ``nav_seed`` --
  aligned 3D MapGenie Claire A vertical connector network (9 stairwells + 2
  ladders).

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
    label_pos: tuple[float, float] | None = None


@dataclass(frozen=True)
class Link:
    a: str
    b: str
    width: float = 11.0
    hidden: int = 0
    at: tuple[float, float] | None = None


@dataclass(frozen=True)
class ExtraWall:
    x1: float
    y1: float
    x2: float
    y2: float
    detail: int = 0


@dataclass(frozen=True)
class Seg:
    """Axis-aligned segment. axis 'h' fixes y, 'v' fixes x."""

    axis: str
    coord: float
    lo: float
    hi: float


# ---------------------------------------------------------------------------
# Pixel-measured RPD 1F / 2F / 3F floorplans (+y south, 3 px = 1 world unit)
# ---------------------------------------------------------------------------
PLAN: dict[str, dict] = {
    "1f": {
        "rooms": [
            # --- Far-west & south-west outer corridors ---
            Room("West Outer Corridor", (
                (-382.3, -200.3, -357.3, -29.9),
                (-357.3, -200.3, -259.4, -176.3),
                (-382.3, -29.9, -333.3, 40.7),
                (-382.3, 40.7, -343.8, 124.7),
                (-382.3, 124.7, -173.3, 155.8),
            ), 0.0),
            Room("Operations Room", (
                (-357.3, -176.3, -259.4, -70.9),
            ), 9.0, (-314.0, -124.0)),
            Room("Operations Annex", (
                (-357.3, -70.9, -269.8, -29.9),
                (-333.3, -29.9, -269.8, -2.3),
            ), 0.0),
            Room("Records Room", (
                (-333.3, -2.3, -269.8, 31.3),
                (-333.3, 31.3, -264.9, 40.7),
                (-343.8, 40.7, -264.9, 124.7),
            ), 9.0, (-304.0, 68.0)),
            # --- West inner corridors & rooms ---
            Room("West Corridor", (
                (-259.4, -200.3, -232.7, -47.7),
                (-269.8, -47.7, -178.8, 2.8),
                (-178.8, -147.5, -152.3, 2.8),
                (-152.3, -38.7, -96.0, 2.8),
                (-264.9, 2.8, -239.3, 124.7),
                (-269.8, 2.8, -264.9, 31.3),
                (-239.3, 2.8, -232.7, 31.3),
            ), 0.0),
            Room("Safety Deposit Room", (
                (-232.7, -195.8, -178.8, -60.6),
                (-204.4, -60.6, -178.8, -47.7),
            ), 7.5, (-205.8, -120.0)),
            Room("West Stairwell", (
                (-178.8, -200.3, -96.0, -147.5),
            ), 0.0),
            Room("Darkroom", (
                (-152.3, -147.5, -96.0, -38.7),
            ), 8.0, (-124.0, -108.0)),
            Room("West Office", (
                (-232.7, 2.8, -173.3, 31.3),
                (-239.3, 31.3, -173.3, 124.7),
                (-173.3, 2.8, -75.3, 84.3),
            ), 9.0, (-168.0, 44.0)),
            Room("Reception", (
                (-173.3, 84.3, -75.3, 155.8),
            ), 9.0, (-124.0, 120.0)),
            # --- Main Hall & Entrance ---
            Room("Main Hall", (
                (-66.8, -151.7, 83.2, 181.3),
                (-75.3, -4.3, -66.8, 124.7),
                (-34.8, 181.3, 51.2, 194.4),
            ), 13.0, (8.0, 12.0)),
            Room("Entrance", (
                (-38.1, 194.4, 54.9, 258.4),
                (-113.7, 258.4, 152.3, 331.5),
            ), 11.0, (12.0, 294.0)),
            # --- East wing rooms & corridors ---
            Room("Interrogation Room", (
                (83.2, -160.2, 150.5, -105.9),
            ), 6.5, (117.0, -133.0)),
            Room("Observation Room", (
                (83.2, -105.9, 150.5, -47.7),
            ), 6.5, (117.0, -76.0)),
            Room("Interrogation Hall", (
                (150.5, -160.2, 183.1, 2.8),
            ), 0.0),
            Room("Press Room", (
                (183.1, -131.7, 269.9, 2.8),
            ), 9.0, (226.5, -64.0)),
            Room("East Hallway", (
                (83.2, 142.3, 95.2, 167.8),
                (95.2, -47.7, 150.5, 2.8),
                (95.2, 2.8, 128.7, 173.8),
                (128.7, 2.8, 333.5, 36.8),
                (269.9, -75.5, 302.5, 2.8),
                (299.8, 36.8, 333.5, 148.6),
                (333.5, 106.2, 372.9, 148.6),
            ), 0.0),
            Room("East Stair Hall", (
                (302.5, -166.2, 338.5, -75.5),
                (269.9, -103.0, 302.5, -75.5),
            ), 0.0),
            Room("Bathroom", (
                (302.5, -44.3, 367.0, 2.8),
            ), 7.5, (335.0, -21.0)),
            Room("East Office", (
                (128.7, 36.8, 299.8, 148.6),
            ), 9.5, (214.0, 84.0)),
            Room("Watchman's Room", (
                (333.5, 27.7, 372.9, 106.2),
            ), 6.5, (353.0, 64.0)),
            Room("Break Room", (
                (367.0, -100.8, 422.1, 12.2),
            ), 8.0, (394.5, -48.0)),
            Room("Boiler Room North", (
                (141.7, -279.2, 223.2, -246.2),
            ), 0.0),
            Room("Boiler Room", (
                (141.7, -246.2, 223.2, -193.2),
            ), 9.0, (182.5, -220.0)),
            Room("Boiler Yard", (
                (223.2, -279.2, 287.2, -166.2),
                (287.2, -219.2, 447.2, -166.2),
                (338.5, -166.2, 447.2, -100.8),
                (422.1, -100.8, 447.2, 57.8),
            ), 0.0),
            Room("Fire Escape", (
                (372.9, 57.8, 447.2, 148.6),
            ), 7.5, (408.0, 78.0)),
        ],
        "open_joins": [
            ("West Outer Corridor", "West Corridor"),
            ("West Corridor", "West Stairwell"),
            ("Reception", "Main Hall"),
            ("East Hallway", "East Stair Hall"),
            ("Interrogation Hall", "East Hallway"),
        ],
        "links": [
            # Real visible white/blue/red doors (shipped default white, hidden=0)
            Link("West Outer Corridor", "Operations Room", width=22.0, at=(-309.0, -176.3)),
            Link("Operations Room", "Operations Annex", width=11.0, at=(-346.3, -70.9)),
            Link("Operations Annex", "West Corridor", width=11.0, at=(-269.8, -30.0)),
            Link("Operations Annex", "Records Room", width=11.0, at=(-288.0, -2.3)),
            Link("West Outer Corridor", "Records Room", width=11.0, at=(-343.8, 90.0)),
            Link("Safety Deposit Room", "West Corridor", width=11.0, at=(-195.5, -47.7)),
            Link("West Stairwell", "Darkroom", width=11.0, at=(-105.5, -147.5)),
            Link("West Corridor", "West Office", width=11.0, at=(-219.5, 2.8)),
            Link("West Office", "Main Hall", width=11.0, at=(-75.3, 12.8)),
            Link("West Outer Corridor", "Reception", width=11.0, at=(-173.3, 144.8)),
            Link("Main Hall", "Entrance", width=22.0, at=(8.6, 194.4)),
            Link("Main Hall", "East Hallway", width=14.0, at=(83.2, 155.0)),
            Link("Interrogation Room", "Interrogation Hall", width=11.0, at=(150.5, -147.3)),
            Link("Observation Room", "Interrogation Hall", width=11.0, at=(150.5, -64.3)),
            Link("Press Room", "East Hallway", width=22.0, at=(229.2, 2.8)),
            Link("East Hallway", "Bathroom", width=11.0, at=(302.5, -30.3)),
            Link("East Hallway", "East Office", width=22.0, at=(128.7, 84.2)),
            Link("East Office", "East Hallway", width=11.0, at=(299.8, 88.3)),
            Link("East Hallway", "Watchman's Room", width=11.0, at=(362.5, 106.2)),
            Link("East Hallway", "Fire Escape", width=11.0, at=(372.9, 138.7)),
            Link("Boiler Yard", "Break Room", width=11.0, at=(380.0, -100.8)),
            Link("Boiler Yard", "Fire Escape", width=16.0, hidden=1, at=(434.0, 57.8)),
            Link("Boiler Room North", "Boiler Room", width=11.0, at=(168.7, -246.2)),
            Link("Boiler Room", "Boiler Yard", width=16.0, hidden=1, at=(223.2, -220.0)),
            Link("East Stair Hall", "Boiler Yard", width=18.0, hidden=1, at=(338.5, -140.0)),
        ],
        "extra_walls": [
            # Interrogation Hall south wall along East Hallway
            ExtraWall(150.5, 2.8, 183.1, 2.8, 0),
            # Main Hall 1F: angled north goddess V-alcove & twin stair rails (detail)
            ExtraWall(-34.8, -99.7, -34.8, -25.7, 1),
            ExtraWall(51.2, -99.7, 51.2, -25.7, 1),
            ExtraWall(-34.8, -99.7, 8.2, -79.0, 1),
            ExtraWall(8.2, -79.0, 51.2, -99.7, 1),
            # Main Hall 1F: central curved U-desk & south lobby nibs (detail)
            ExtraWall(-34.8, 31.3, 51.2, 31.3, 1),
            ExtraWall(-34.8, 31.3, -34.8, 56.0, 1),
            ExtraWall(-34.8, 56.0, -30.0, 82.0, 1),
            ExtraWall(51.2, 31.3, 51.2, 56.0, 1),
            ExtraWall(51.2, 56.0, 46.4, 82.0, 1),
            ExtraWall(-66.8, 124.7, -29.7, 124.7, 1),
            ExtraWall(46.3, 124.7, 83.2, 124.7, 1),
            # Operations Room interior north alcove notch & SE step (detail)
            ExtraWall(-325.0, -176.3, -325.0, -167.8, 1),
            ExtraWall(-293.8, -176.3, -293.8, -167.8, 1),
            ExtraWall(-325.0, -167.8, -293.8, -167.8, 1),
            ExtraWall(-274.8, -84.6, -259.4, -84.6, 1),
            ExtraWall(-274.8, -84.6, -274.8, -70.9, 1),
            # Darkroom interior developing partition (solid, open on west)
            ExtraWall(-136.7, -70.9, -96.0, -70.9, 0),
            # West Office interior partition, east short steps & SW desk line (detail)
            ExtraWall(-96.0, 2.8, -96.0, 49.0, 1),
            ExtraWall(-96.0, 31.3, -75.3, 31.3, 1),
            ExtraWall(-96.0, 38.7, -75.3, 38.7, 1),
            ExtraWall(-96.0, 46.2, -75.3, 46.2, 1),
            ExtraWall(-238.0, 84.3, -193.7, 84.3, 1),
            # Reception interior desk divider (solid, open on north)
            ExtraWall(-144.7, 116.3, -144.7, 155.8, 0),
            # West Corridor shutter/detail line between Records & West Office
            ExtraWall(-264.9, 78.3, -239.3, 78.3, 1),
            # East Office interior SW cubicle divider (detail)
            ExtraWall(128.7, 107.0, 196.8, 107.0, 1),
            ExtraWall(196.8, 107.0, 196.8, 148.6, 1),
            # Break Room interior divider (detail)
            ExtraWall(367.0, -30.2, 405.0, -30.2, 1),
        ],
        "stairwells": [
            # 1. Main Hall West Grand Staircase (1F -> 2F, straight North)
            "stairwell 0 1 0 3 0.180 0.850 1 -66.800 -98.000 -34.800 -28.000 0 15 0.000 1.000",
            # 2. Main Hall East Grand Staircase (1F -> 2F, straight North)
            "stairwell 0 1 0 3 0.180 0.850 1 51.200 -98.000 83.200 -28.000 0 15 0.000 1.000",
            # 3. West Stairwell Lower (1F -> 2F, U-switchback around central shaft)
            "stairwell 0 1 2 3 0.180 0.850 2 -178.800 -179.200 -156.500 -147.500 0 10 0.000 0.500 -116.700 -179.200 -96.000 -147.500 2 10 0.500 1.000 -178.800 -200.300 -96.000 -179.200 0.500",
            # 4. East Stairwell Lower (1F -> 2F, U-switchback north of Bathroom)
            "stairwell 0 1 2 3 0.180 0.850 2 303.000 -142.000 321.000 -103.000 0 13 0.000 0.500 321.000 -142.000 338.500 -103.000 2 13 0.500 1.000 303.000 -164.000 338.500 -142.000 0.500",
            # 5. Boiler Yard -> 2F Roof North Exterior Stairs (1F -> 2F, straight East)
            "stairwell 0 1 0 3 0.180 0.850 1 358.000 -187.200 422.000 -166.200 1 14 0.000 1.000",
            # 6. Fire Escape Exterior Stairs (1F -> 2F, L-turn North then West)
            "stairwell 0 1 1 3 0.180 0.850 2 415.000 107.000 435.000 129.000 0 8 0.000 0.500 375.000 87.200 415.000 107.000 3 12 0.500 1.000 415.000 87.200 435.000 107.000 0.500",
        ],
        "ladders": [],
        "player": "player 8.000 68.000 3.1416",
        "nav_seed": "nav_seed 8.000 68.000",
    },
    "2f": {
        "rooms": [
            # --- Far-west outer corridor ---
            Room("Shower Annex", (
                (-382.2, -199.5, -337.8, -130.6),
            ), 0.0),
            Room("West Outer Corridor", (
                (-382.2, -130.6, -348.9, 156.5),
                (-348.9, 123.4, -244.8, 156.5),
            ), 0.0),
            Room("Shower Room", (
                (-337.8, -199.5, -179.0, -147.1),
            ), 10.0, (-278.0, -173.0)),
            Room("West Stairwell", (
                (-179.0, -199.5, -95.7, -179.2),
                (-179.0, -179.2, -156.5, -147.1),
                (-116.7, -179.2, -95.7, -147.1),
            ), 0.0),
            Room("Shower Hall", (
                (-309.4, -147.1, -198.5, -119.7),
                (-244.8, -119.7, -198.5, -111.1),
                (-198.5, -130.6, -179.0, -111.1),
                (-179.0, -147.1, -95.7, -111.1),
            ), 0.0),
            Room("Armory", (
                (-309.4, -119.7, -244.8, -74.5),
            ), 9.5, (-277.0, -97.0)),
            Room("S.T.A.R.S. Office", (
                (-348.9, -81.8, -309.4, 82.8),
                (-309.4, -74.5, -244.8, 82.8),
            ), 8.5, (-296.0, 6.0)),
            Room("Linen Room", (
                (-348.9, 82.8, -244.8, 123.4),
            ), 9.0, (-314.0, 104.0)),
            Room("Lounge", (
                (-244.8, 84.9, -153.7, 156.5),
            ), 10.5, (-199.0, 120.0)),
            Room("Lounge Annex", (
                (-153.7, 84.9, -95.7, 156.5),
            ), 0.0),
            # --- Library 2F with all 3 bookcase island voids + corner alcoves carved out ---
            Room("Library", (
                (-223.3, -111.1, -95.7, -44.8),
                (-244.8, -44.8, -95.7, -27.9),
                (-223.3, -27.9, -192.3, -9.2),
                (-140.8, -27.9, -116.7, -9.2),
                (-244.8, -9.2, -95.7, 65.9),
                (-223.3, 65.9, -95.7, 84.9),
            ), 11.5, (-168.0, 26.0)),
            # --- Main Hall 2F: U-shaped upper balcony around open central atrium ---
            Room("Main Hall", (
                (-95.7, -150.9, 109.2, -98.0),
                (-95.7, -98.0, -66.8, 182.0),
                (-66.8, -98.0, -34.8, -20.3),
                (51.2, -98.0, 83.3, -20.3),
                (83.3, -98.0, 109.2, 182.0),
                (109.2, 90.5, 119.2, 123.4),
            ), 13.0, (8.0, -124.0)),
            # --- East Wing 2F ---
            Room("Chief's Office", (
                (138.2, -150.9, 259.6, -66.1),
            ), 10.0, (198.0, -108.0)),
            Room("Chief's Foyer", (
                (120.8, -66.1, 149.7, -16.8),
                (149.7, -66.1, 259.6, -44.8),
                (149.7, -44.8, 196.2, -16.8),
                (196.2, -44.8, 213.2, -27.9),
            ), 0.0),
            Room("Private Collection Room", (
                (120.8, -16.8, 196.2, 65.9),
            ), 8.0, (158.0, 24.0)),
            Room("Waiting Room", (
                (109.2, 65.9, 196.2, 90.5),
                (119.2, 90.5, 196.2, 123.4),
                (109.2, 123.4, 196.2, 133.0),
            ), 9.0, (156.0, 100.0)),
            Room("Art Room", (
                (223.0, 3.5, 295.4, 123.4),
            ), 10.0, (259.0, 62.0)),
            Room("Art Room Corridor", (
                (196.2, -27.9, 223.0, 148.5),
                (213.2, -44.8, 259.6, -27.9),
                (223.0, -27.9, 295.4, 3.5),
                (223.0, 123.4, 344.2, 148.5),
                (295.4, -74.5, 338.8, -27.9),
                (295.4, -27.9, 346.6, 39.1),
                (295.4, 39.1, 319.8, 123.4),
            ), 0.0),
            Room("East Stairwell", (
                (259.6, -159.5, 302.5, -74.5),
                (302.5, -165.5, 338.8, -74.5),
                (259.6, -74.5, 295.4, -27.9),
            ), 0.0),
            Room("Roof", (
                (338.8, -187.2, 447.5, -27.9),
                (414.4, -27.9, 447.5, 0.0),
                (425.5, 0.0, 447.5, 65.9),
            ), 11.5, (394.0, -112.0)),
            Room("Roof Walkway", (
                (346.6, -27.9, 414.4, 39.1),
                (414.4, 0.0, 425.5, 39.1),
            ), 0.0),
            Room("Fire Escape", (
                (344.2, 65.9, 447.5, 148.5),
            ), 8.5, (394.0, 76.0)),
        ],
        "open_joins": [
            ("West Stairwell", "Shower Hall"),
            ("East Stairwell", "Art Room Corridor"),
            ("Chief's Foyer", "Art Room Corridor"),
            ("Art Room Corridor", "Roof Walkway"),
        ],
        "links": [
            # Real visible doors matching aligned_2f.png
            Link("Shower Annex", "West Outer Corridor", width=11.0, at=(-364.9, -130.6)),
            Link("Shower Annex", "Shower Room", width=14.0, hidden=1, at=(-337.8, -182.0)),
            Link("West Outer Corridor", "S.T.A.R.S. Office", width=11.0, at=(-348.9, 1.2)),
            Link("Shower Room", "Shower Hall", width=11.0, at=(-215.5, -147.1)),
            Link("Armory", "S.T.A.R.S. Office", width=11.0, at=(-267.0, -74.5)),
            Link("Linen Room", "West Outer Corridor", width=11.0, at=(-295.3, 123.4)),
            Link("West Outer Corridor", "Lounge", width=11.0, at=(-244.8, 141.3)),
            Link("Lounge", "Library", width=11.0, at=(-211.2, 84.9)),
            Link("Lounge", "Lounge Annex", width=16.0, hidden=1, at=(-153.7, 120.0)),
            Link("Shower Hall", "Library", width=20.0, hidden=1, at=(-160.0, -111.1)),
            Link("Library", "Main Hall", width=11.0, at=(-95.7, 13.8)),
            Link("Main Hall", "Waiting Room", width=11.0, at=(119.2, 107.3)),
            Link("Waiting Room", "Art Room Corridor", width=11.0, at=(196.2, 80.3)),
            Link("Private Collection Room", "Chief's Foyer", width=11.0, at=(133.7, -16.8)),
            Link("Chief's Foyer", "Private Collection Room", width=11.0, at=(178.7, -16.8)),
            Link("Chief's Office", "Chief's Foyer", width=11.0, at=(245.3, -66.1)),
            Link("Chief's Office", "East Stairwell", width=11.0, at=(259.6, -141.3)),
            Link("Art Room Corridor", "Art Room", width=11.0, at=(223.0, 19.7)),
            Link("Art Room Corridor", "Fire Escape", width=11.0, at=(344.2, 136.0)),
            Link("Roof Walkway", "Roof", width=11.0, at=(414.4, -13.2)),
            Link("East Stairwell", "Roof", width=22.0, hidden=1, at=(338.8, -110.0)),
        ],
        "extra_walls": [
            # Main Hall 2F: angled north balcony overlook & atrium bump-ins (detail)
            ExtraWall(-34.8, -98.0, 8.2, -83.5, 1),
            ExtraWall(8.2, -83.5, 51.2, -98.0, 1),
            ExtraWall(-66.8, -43.0, -61.8, -43.0, 1),
            ExtraWall(-61.8, -43.0, -61.8, -22.0, 1),
            ExtraWall(-61.8, -22.0, -66.8, -22.0, 1),
            ExtraWall(-66.8, 51.3, -61.8, 51.3, 1),
            ExtraWall(-61.8, 51.3, -61.8, 72.7, 1),
            ExtraWall(-61.8, 72.7, -66.8, 72.7, 1),
            ExtraWall(-66.8, 145.3, -61.8, 145.3, 1),
            ExtraWall(-61.8, 145.3, -61.8, 166.7, 1),
            ExtraWall(-61.8, 166.7, -66.8, 166.7, 1),
            ExtraWall(83.3, -43.0, 78.3, -43.0, 1),
            ExtraWall(78.3, -43.0, 78.3, -22.0, 1),
            ExtraWall(78.3, -22.0, 83.3, -22.0, 1),
            ExtraWall(83.3, 51.3, 78.3, 51.3, 1),
            ExtraWall(78.3, 51.3, 78.3, 72.7, 1),
            ExtraWall(78.3, 72.7, 83.3, 72.7, 1),
            ExtraWall(83.3, 145.3, 78.3, 145.3, 1),
            ExtraWall(78.3, 145.3, 78.3, 166.7, 1),
            ExtraWall(78.3, 166.7, 83.3, 166.7, 1),
            # Shower Room west alcove divider & Linen Room closet divider (detail)
            ExtraWall(-304.8, -179.0, -304.8, -147.1, 1),
            ExtraWall(-282.2, 82.8, -282.2, 123.4, 1),
            # S.T.A.R.S. Office interior west hallway divider (detail)
            ExtraWall(-309.4, -74.5, -309.4, -23.4, 1),
            ExtraWall(-309.4, 30.2, -309.4, 82.8, 1),
            ExtraWall(-348.9, -23.4, -309.4, -23.4, 1),
            ExtraWall(-348.9, 30.2, -309.4, 30.2, 1),
            # Fire Escape interior stair guard wall (detail)
            ExtraWall(369.5, 107.0, 369.5, 148.5, 1),
        ],
        "stairwells": [
            # 1. West Stairwell Upper (2F -> 3F, stacked directly over lower)
            "stairwell 1 2 2 3 0.180 0.850 2 -178.800 -179.200 -156.500 -147.100 0 10 1.000 1.500 -116.700 -179.200 -95.700 -147.100 2 10 1.500 2.000 -178.800 -199.500 -95.700 -179.200 1.500",
            # 2. Library SE Stairs (2F -> 3F, L-turn East then North onto 3F catwalk)
            "stairwell 1 2 1 3 0.180 0.850 2 -171.000 65.900 -117.100 84.900 1 13 1.000 1.500 -117.100 37.000 -95.700 65.900 0 9 1.500 2.000 -117.100 65.900 -95.700 84.900 1.500",
            # 3. East Stairwell Upper (2F -> 3F, stacked directly over lower)
            "stairwell 1 2 2 3 0.180 0.850 2 303.000 -142.000 321.000 -103.000 0 13 1.000 1.500 321.000 -142.000 338.800 -103.000 2 13 1.500 2.000 303.000 -164.000 338.800 -142.000 1.500",
        ],
        "ladders": [
            # 1. Library NW Ladder (2F Library floor <-> 3F Library west catwalk)
            "ladder 1 2 -215.700 -63.700 -204.000 -63.700 -234.000 -63.700 0",
            # 2. Roof / Balcony Ladder (2F Roof west <-> 3F Balcony east)
            "ladder 1 2 312.500 -45.700 326.000 -45.700 292.000 -45.700 0",
        ],
        "player": None,
        "nav_seed": "nav_seed 8.000 -124.000",
    },
    "3f": {
        "rooms": [
            # --- North-west corridor wrapping West Storage ---
            Room("West Storage North Hall", (
                (-347.7, -199.9, -247.5, -175.5),
                (-268.2, -175.5, -247.5, -121.3),
            ), 0.0),
            # --- West Stairwell 3F with west column & central shaft voids ---
            Room("West Stairwell", (
                (-247.5, -199.9, -95.6, -179.2),
                (-215.3, -179.2, -157.4, -147.3),
                (-117.1, -179.2, -95.6, -147.3),
                (-247.5, -147.3, -95.6, -121.3),
            ), 0.0),
            # --- West Storage Room (exact L-shape) & south-west exit corridor ---
            Room("West Storage Room", (
                (-347.7, -138.8, -312.2, -70.3),
                (-347.7, -70.3, -252.5, 124.9),
            ), 11.0, (-300.0, 6.0)),
            Room("Clock Tower West Hall", (
                (-340.3, 124.9, -277.4, 156.4),
            ), 0.0),
            # --- Library 3F: full catwalk loop around 2 open atrium cutouts ---
            Room("Library", (
                (-244.8, -111.3, -95.6, -88.8),
                (-244.8, -88.8, -223.0, 85.0),
                (-252.5, -33.8, -244.8, -4.8),
                (-223.0, -27.8, -117.1, -9.2),
                (-117.1, -88.8, -95.6, 85.0),
                (-171.0, 63.8, -117.1, 85.0),
            ), 10.0, (-170.0, -18.5)),
            # --- Clock Tower ---
            Room("Clock Tower", (
                (-277.4, 124.9, -244.8, 168.0),
                (-244.8, 91.9, -95.6, 168.0),
            ), 11.0, (-175.0, 130.0)),
            # --- Main Hall 3F: U-shaped perimeter corridor around central atrium ---
            Room("Main Hall", (
                (-95.6, -151.0, -67.0, 182.2),
                (-67.0, 131.5, 83.2, 182.2),
                (83.2, -151.0, 110.0, 182.2),
            ), 12.0, (8.0, 156.0)),
            # --- East Storage Room + SE closet ---
            Room("East Storage Room", (
                (110.0, -138.8, 229.5, -22.4),
                (229.5, -106.7, 243.1, -22.4),
            ), 10.0, (170.0, -80.0)),
            Room("East Storage Closet", (
                (187.1, -22.4, 243.1, 36.9),
            ), 0.0),
            # --- East Stairwell Vestibule 3F ---
            Room("East Stairwell", (
                (229.5, -144.7, 303.5, -106.7),
                (243.1, -106.7, 339.5, -64.9),
                (303.5, -144.7, 339.5, -106.7),
            ), 0.0),
            # --- Balcony 3F ---
            Room("Balcony", (
                (243.1, -64.9, 303.5, 36.9),
            ), 10.0, (274.0, -16.0)),
        ],
        "open_joins": [
            ("West Storage Room", "Clock Tower West Hall"),
        ],
        "links": [
            Link("West Storage North Hall", "West Stairwell", width=11.0, at=(-247.5, -189.5)),
            Link("West Stairwell", "Main Hall", width=16.0, hidden=1, at=(-95.6, -134.0)),
            Link("West Storage Room", "Library", width=11.0, at=(-252.5, -18.9)),
            Link("Clock Tower West Hall", "Clock Tower", width=11.0, at=(-277.4, 139.3)),
            Link("Library", "Main Hall", width=11.0, at=(-95.6, -79.7)),
            Link("Clock Tower", "Main Hall", width=11.0, at=(-95.6, 154.8)),
            Link("Main Hall", "East Storage Room", width=11.0, at=(110.0, -114.0)),
            Link("East Storage Room", "East Storage Closet", width=11.0, at=(225.3, -22.4)),
            Link("East Storage Room", "East Stairwell", width=11.0, at=(229.5, -117.5)),
            Link("East Stairwell", "Balcony", width=11.0, at=(258.3, -64.9)),
        ],
        "extra_walls": [
            # Main Hall 3F north atrium railing line (detail)
            ExtraWall(-67.0, -151.0, 83.2, -151.0, 1),
            # Clock Tower 3F central clockwork platform (detail)
            ExtraWall(-193.3, 114.0, -155.8, 114.0, 1),
            ExtraWall(-193.3, 147.5, -155.8, 147.5, 1),
            ExtraWall(-193.3, 114.0, -193.3, 147.5, 1),
            ExtraWall(-155.8, 114.0, -155.8, 147.5, 1),
            # West Storage Room south-interior divider line (detail)
            ExtraWall(-347.7, 74.5, -252.5, 74.5, 1),
            # West Stairwell 3F west landing divider (detail)
            ExtraWall(-179.8, -199.9, -179.8, -147.3, 1),
        ],
        "stairwells": [],
        "ladders": [],
        "player": None,
        "nav_seed": "nav_seed 274.000 -84.000",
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


def subtract_segs(segs: list[Seg], cutouts: list[Seg]) -> list[Seg]:
    """Remove any sub-interval covered by a cutout segment."""
    out: list[Seg] = []
    for s in segs:
        cuts = [s.lo, s.hi]
        for c in cutouts:
            if c.axis == s.axis and abs(c.coord - s.coord) <= 1e-4:
                if s.lo < c.lo < s.hi:
                    cuts.append(c.lo)
                if s.lo < c.hi < s.hi:
                    cuts.append(c.hi)
        cuts = sorted(set(cuts))
        for lo, hi in zip(cuts, cuts[1:]):
            if hi - lo <= EPS:
                continue
            mid = 0.5 * (lo + hi)
            removed = any(
                c.axis == s.axis and abs(c.coord - s.coord) <= 1e-4
                and c.lo - EPS <= mid <= c.hi + EPS
                for c in cutouts
            )
            if not removed:
                out.append(Seg(s.axis, s.coord, lo, hi))
    return out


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
    extra_walls: list[ExtraWall]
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

    raw_perimeters = {room.name: room_perimeter(room) for room in rooms}

    # --- cancel open_joins so open hallways do not get phantom walls -------
    open_joins: list[tuple[str, str]] = list(plan.get("open_joins", []))
    open_cutouts: list[Seg] = []
    open_adj: dict[str, set[str]] = defaultdict(set)
    for a, b in open_joins:
        if a not in raw_perimeters or b not in raw_perimeters:
            raise SystemExit(f"open_join names unknown room: {a} / {b}")
        pieces = shared_boundaries(raw_perimeters[a], raw_perimeters[b])
        if not pieces:
            raise SystemExit(f"open_join {a} <-> {b}: no shared boundary")
        open_cutouts.extend(pieces)
        open_adj[a].add(b)
        open_adj[b].add(a)

    # Keep walls on links even if rooms also share an open_join elsewhere:
    # open_cutouts only removes boundaries between pairs explicitly listed in open_joins.
    perimeters: dict[str, list[Seg]] = {}
    for room in rooms:
        cutouts_for_room: list[Seg] = []
        for other in open_adj[room.name]:
            cutouts_for_room.extend(
                shared_boundaries(raw_perimeters[room.name], raw_perimeters[other]))
        perimeters[room.name] = subtract_segs(raw_perimeters[room.name], cutouts_for_room)

    # Check if a link explicitly wants a wall on a pair that is ALSO in open_joins
    # (for example, West Office <-> Main Hall shares x=-75.3 where West Office has a door
    # at y=12.8 AND an open/separated boundary elsewhere). Only cancel open_joins if
    # there is no explicit door on that segment; simpler: for West Office <-> Main Hall,
    # remove it from open_joins if it has a door wall!
    walls = dedupe_walls(list(perimeters.values()))

    # --- doors on shared boundaries ---------------------------------------
    doors: list[CompiledDoor] = []
    for link in plan["links"]:
        a, b = link.a, link.b
        if a not in perimeters or b not in perimeters:
            raise SystemExit(f"link names unknown room: {a} / {b}")
        pieces = shared_boundaries(perimeters[a], perimeters[b])
        if not pieces:
            raise SystemExit(f"link {a} <-> {b}: no shared wall boundary")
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
            anchor_on_wall = (wall.coord, anchor[1]) if wall.axis == "v" \
                else (anchor[0], wall.coord)
            if hypot(center[0] - anchor_on_wall[0],
                     center[1] - anchor_on_wall[1]) > width * 0.5 + 2.0:
                raise SystemExit(
                    f"link {a} <-> {b}: door misses anchor {anchor} (at {center})")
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

    # --- every room must be reachable through doors + open_joins -----------
    adjacency: dict[str, set[str]] = defaultdict(set)
    for door in doors:
        a, b = door.rooms
        adjacency[a].add(b)
        adjacency[b].add(a)
    for a, b in open_joins:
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
        raise SystemExit(f"connectivity graph leaves rooms unreachable: {missing}")

    extra_walls = list(plan.get("extra_walls", []))
    return CompiledFloor(rooms, walls, extra_walls, doors, perimeters)


# ---------------------------------------------------------------------------
# Reachability preview. Mirrors nav_build's 4-neighbour flood from the seed.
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


def _span_seg(wall: Seg, t0: float, t1: float):
    a = wall.lo + t0 * (wall.hi - wall.lo)
    b = wall.lo + t1 * (wall.hi - wall.lo)
    if wall.axis == "v":
        return (wall.coord, a, wall.coord, b)
    return (a, wall.coord, b, wall.coord)


def _solid_spans(walls: list[Seg], extra_walls: list[ExtraWall],
                 doors: list[CompiledDoor]) -> list[tuple]:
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
    for ew in extra_walls:
        if ew.detail == 0:
            out.append((ew.x1, ew.y1, ew.x2, ew.y2))
    return out


def nav_preview(compiled: CompiledFloor, seed: tuple[float, float],
                stair_rects: list[Rect],
                mouths: list[tuple[tuple[float, float], str]],
                ladder_entries: list[tuple[tuple[float, float], str]],
                labels: list[tuple[float, float, str]]) -> list[str]:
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

    solid = _solid_spans(compiled.walls, compiled.extra_walls, compiled.doors)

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
        return [f"nav seed {seed} is not walkable"]
    stack = [(sx, sy)]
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
    for pt, tag in ladder_entries:
        cx, cy = cell_at(pt)
        if not (0 <= cx < cols and 0 <= cy < rows) or (cx, cy) not in seen:
            problems.append(
                f"ladder {tag} entry ({pt[0]:.1f},{pt[1]:.1f}) blocked")
    return problems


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
            return (x1, y) if high != (direction == 3) else (x0, y)
        x = (x0 + x1) / 2.0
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


def _label_pos(room: Room) -> tuple[float, float]:
    if room.label_pos is not None:
        return room.label_pos
    x0, y0, x1, y1 = max(room.rects,
                         key=lambda r: (r[2] - r[0]) * (r[3] - r[1]))
    return ((x0 + x1) * 0.5, (y0 + y1) * 0.5)


# ---------------------------------------------------------------------------
# Emission
# ---------------------------------------------------------------------------
def emit(floor: CompiledFloor, plan: dict) -> str:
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
    extra_shape_id = len(shape_ids) + 1

    lines = ["ink-level 5"]
    for name, sid in shape_ids.items():
        closed = 1 if len(shape_walls[name]) >= 3 else 0
        lines.append(f"shape {sid} {closed} 0")
    if floor.extra_walls:
        lines.append(f"shape {extra_shape_id} 0 0")

    wid = 0
    for wall in floor.walls:
        wid += 1
        owner = next(n for n, sid in shape_ids.items()
                     if any(w is wall for w in shape_walls[n]))
        x1, y1, x2, y2 = ((wall.coord, wall.lo, wall.coord, wall.hi)
                          if wall.axis == "v" else
                          (wall.lo, wall.coord, wall.hi, wall.coord))
        lines.append("wall %d %d %.3f %.3f %.3f %.3f" %
                     (wid, shape_ids[owner], x1, y1, x2, y2))
    for ew in floor.extra_walls:
        wid += 1
        if ew.detail:
            lines.append("wall %d %d %.3f %.3f %.3f %.3f 1" %
                         (wid, extra_shape_id, ew.x1, ew.y1, ew.x2, ew.y2))
        else:
            lines.append("wall %d %d %.3f %.3f %.3f %.3f" %
                         (wid, extra_shape_id, ew.x1, ew.y1, ew.x2, ew.y2))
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
        lx, ly = _label_pos(room)
        lines.append("label %.3f %.3f %.3f %s" %
                     (lx, ly, room.size, room.name))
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
        labels = [(*_label_pos(r), r.name) for r in floor.rooms if r.size > 0.0]
        seed_toks = plan["nav_seed"].split()
        seed = (float(seed_toks[1]), float(seed_toks[2]))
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
                mouths.append((low_mouth, f"{low_floor}->{high_floor} low"))
            if high_floor == FLOOR_INDEX[key]:
                mouths.append((high_mouth, f"{low_floor}->{high_floor} high"))
        ladder_entries = []
        for line in PLAN["2f"]["ladders"]:
            tok = line.split()
            lf, hf = int(tok[1]), int(tok[2])
            if lf == FLOOR_INDEX[key]:
                ladder_entries.append(((float(tok[5]), float(tok[6])), f"{lf}->{hf} low"))
            if hf == FLOOR_INDEX[key]:
                ladder_entries.append(((float(tok[7]), float(tok[8])), f"{lf}->{hf} high"))
        problems = nav_preview(floor, seed, stair_rects, mouths, ladder_entries, labels)
        if problems:
            failed = True
            print(f"{name}: FLOORPLAN CHECK FAILED")
            for problem in problems:
                print("  " + problem)
        else:
            print(f"{name}: floorplan check ok")
        (LEVELS / name).write_text(emit(floor, plan))
        print(f"{name}: walls={len(floor.walls)+len(floor.extra_walls)} "
              f"(struct={len(floor.walls)}, extra={len(floor.extra_walls)}) "
              f"doors={len(floor.doors)} rooms={len(floor.rooms)} "
              f"labels={len(labels)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
