#!/usr/bin/env python3
"""Check the player path over the top-right stairwell floor switcher.

The editor writes one PLAYER line per frame when INK_TRACE_PLAYER is set. This
reads that trace, splits it by floor, and checks the shape the user drew in the
annotation image: the 1F and 2F loops turn clockwise on the way up, the return
turns counterclockwise, both crossings sit on the green floor switcher at the
top of the right run, and the walk visits the orange start and the 3F target.

Usage: trace_stair_path.py <trace-log> forward|reverse
"""

import math
import re
import sys

# The annotated nodes, in world units. The crossings are taken from the trace
# itself; these are the gate lines they must sit on.
ORANGE = (319.3, -73.8)
TARGET_3F = (296.0, -95.5)
# The green switcher at the top of the right run. Upward travel crosses it
# moving south, at the north edge of the entry box; downward travel crosses it
# moving north, at the south edge.
SWITCHER_UP = (336.0, -133.5)
SWITCHER_DOWN = (336.0, -125.5)
TOLERANCE = 10.0
TURN_EPSILON = 0.20  # ignore smoothing noise below this many radians
# A switchback loop turns through most of a circle the expected way. The bar
# stays under a full turn so a rounded corner cannot fail it.
MIN_TURN = 1.80
# The landing-to-target approach is not part of the loop, so a right-angle
# turn toward the target is allowed; a wrong-way stair flight turns much more.
OPPOSITE_CORNER = 0.75

PLAYER = re.compile(
    r"PLAYER dt=(\S+) step_dt=(\S+) floor=(-?\d+) mid=(\d+) x=(\S+) "
    r"y=(\S+) heading=(\S+) moving=(\d+) index=(\d+) count=(\d+) "
    r"route=(\d+) link=(\d+) hold=(\d+)"
)


def parse(path):
    frames = []
    transitions = []
    for line in open(path):
        m = PLAYER.match(line)
        if m:
            frames.append({
                "dt": float(m.group(1)),
                "floor": int(m.group(3)),
                "x": float(m.group(5)),
                "y": float(m.group(6)),
                "heading": float(m.group(7)),
                "moving": int(m.group(8)),
            })
        elif line.startswith("TRANSITION "):
            fields = {}
            for item in line.split()[1:]:
                key, _, value = item.partition("=")
                fields[key] = value
            transitions.append(fields)
    return frames, transitions


def signed_turn(points):
    """Sum the signed direction change along a smoothed polyline.

    Positive is clockwise in the editor's y-down world. Segments shorter than
    half a world unit are skipped so the turn arcs do not add noise.
    """
    clean = []
    for x, y in points:
        if not clean or math.hypot(x - clean[-1][0], y - clean[-1][1]) >= 0.5:
            clean.append((x, y))
    total = 0.0
    smallest = 0.0
    largest = 0.0
    previous = None
    for i in range(1, len(clean)):
        dx = clean[i][0] - clean[i - 1][0]
        dy = clean[i][1] - clean[i - 1][1]
        if math.hypot(dx, dy) < 0.5:
            continue
        direction = math.atan2(dy, dx)
        if previous is not None:
            delta = math.atan2(math.sin(direction - previous),
                               math.cos(direction - previous))
            total += delta
            if abs(delta) > TURN_EPSILON:
                smallest = min(smallest, delta)
                largest = max(largest, delta)
        previous = direction
    return total, smallest, largest


def nearest(points, node):
    best = None
    for i, (x, y) in enumerate(points):
        d = math.hypot(x - node[0], y - node[1])
        if best is None or d < best[0]:
            best = (d, i)
    return best


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in ("forward", "reverse"):
        print(__doc__)
        return 2
    log, mode = sys.argv[1], sys.argv[2]
    frames, transitions = parse(log)
    if not frames:
        print(f"FAIL {mode}: the trace has no player frames")
        return 1

    forward = mode == "forward"
    want_floors = [0, 1, 2] if forward else [2, 1, 0]
    turns = 1 if forward else -1
    failures = []

    # Split the frames where the floor changes. The crossing keeps the world
    # position, so each floor's piece starts at the handoff point.
    pieces = []
    current = []
    for frame in frames:
        if current and frame["floor"] != current[-1]["floor"]:
            pieces.append(current)
            current = []
        current.append(frame)
    if current:
        pieces.append(current)
    got_floors = [piece[0]["floor"] for piece in pieces]
    if got_floors != want_floors:
        failures.append(
            f"floor order is {got_floors}, want {want_floors}")

    # The floor-switcher crossings, in the order they happen.
    crossing_points = []
    crossing_floors = []
    for fields in transitions:
        if fields.get("planned") != "1":
            continue
        tx, ty = (float(v) for v in fields["to"].strip("()").split(","))
        crossing_points.append((tx, ty))
        crossing_floors.append((int(fields["from_floor"]),
                                int(fields["to_floor"])))
    want_crossings = 2
    if len(crossing_points) != want_crossings:
        failures.append(
            f"made {len(crossing_points)} floor-switcher crossings, want "
            f"{want_crossings}")
    want_floor_pairs = ([(0, 1), (1, 2)] if forward else [(2, 1), (1, 0)])
    if crossing_floors != want_floor_pairs:
        failures.append(
            f"crossings change floors {crossing_floors}, want "
            f"{want_floor_pairs}")
    gate = SWITCHER_UP if forward else SWITCHER_DOWN
    for i, point in enumerate(crossing_points):
        d = math.hypot(point[0] - gate[0], point[1] - gate[1])
        if d > TOLERANCE:
            failures.append(
                f"crossing {i + 1} at ({point[0]:.2f}, {point[1]:.2f}) is "
                f"{d:.2f} from the expected floor switcher")

    # The annotated start and end nodes.
    path = [(frame["x"], frame["y"]) for frame in frames]
    start_node = ORANGE if forward else TARGET_3F
    end_node = TARGET_3F if forward else ORANGE
    d_start, _ = nearest([path[0]], start_node)
    d_end, _ = nearest([path[-1]], end_node)
    if d_start > TOLERANCE:
        failures.append(
            f"the path starts {d_start:.2f} units from the "
            f"{'orange' if forward else '3F'} node")
    if d_end > TOLERANCE:
        failures.append(
            f"the path ends {d_end:.2f} units from the "
            f"{'3F target' if forward else 'orange'} node")

    # Each stairwell switchback must turn the expected way. The first piece on
    # the way up is the 1F loop and the second is the 2F loop; the final piece
    # is the plain approach to the target. The reverse mirrors both loops.
    loop_floors = [0, 1] if forward else [1, 0]
    for piece in pieces:
        floor = piece[0]["floor"]
        if floor not in loop_floors:
            continue
        total, smallest, largest = signed_turn(
            [(f["x"], f["y"]) for f in piece])
        if turns > 0 and total < MIN_TURN:
            failures.append(
                f"floor {floor} turns {math.degrees(total):.1f} degrees, "
                f"want clockwise")
        if turns < 0 and total > -MIN_TURN:
            failures.append(
                f"floor {floor} turns {math.degrees(total):.1f} degrees, "
                f"want counterclockwise")
        if turns > 0 and smallest < -OPPOSITE_CORNER:
            failures.append(
                f"floor {floor} has a counterclockwise corner of "
                f"{math.degrees(smallest):.1f} degrees")
        if turns < 0 and largest > OPPOSITE_CORNER:
            failures.append(
                f"floor {floor} has a clockwise corner of "
                f"{math.degrees(largest):.1f} degrees")
        print(f"{mode} floor {floor}: signed turn "
              f"{math.degrees(total):.1f} degrees, "
              f"opposite corners {math.degrees(smallest):.1f} / "
              f"{math.degrees(largest):.1f}")

    if failures:
        print(f"FAIL {mode}: the path does not match the annotated loops")
        for failure in failures:
            print(f"  {failure}")
        return 1
    print(f"PASS {mode}: floors {got_floors}, two switches at the green gate, "
          f"clockwise loops forward / counterclockwise back")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
