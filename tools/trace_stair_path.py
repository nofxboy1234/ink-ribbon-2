#!/usr/bin/env python3
"""Check the player path over the top-right stairwell Links.

The editor writes one PLAYER line per frame when INK_TRACE_PLAYER is set. This
reads that trace, splits it by floor, and checks the shape the user drew in
the three annotation images: the 1F and 2F loops turn clockwise on the way up,
the return turns counterclockwise, the crossings sit on the right run bottom,
and the walk visits the orange, purple, and cyan nodes in order.

Usage: trace_stair_path.py <trace-log> forward|reverse
"""

import math
import re
import sys

# The annotated nodes, in world units. The Link crossings are taken from the
# trace itself; these are the drawn dots beside them.
ORANGE = (319.3, -73.8)
RIGHT_BOTTOM = (335.0, -91.5)  # purple on the way up, cyan on the way down
LEFT_BOTTOM = (320.0, -92.0)   # the reverse A Link crosses here
TARGET_3F = (296.0, -95.5)
TOLERANCE = 10.0
TURN_EPSILON = 0.20  # ignore smoothing noise below this many radians
# A loop must turn at least this far the expected way. The 1F leg is half a
# turn plus a little, the 2F leg is three quarters, and the reverse is the
# mirror. Keep the bar under a full turn so a rounded corner cannot fail it.
MIN_TURN = 1.40

PLAYER = re.compile(
    r"PLAYER dt=(\S+) step_dt=(\S+) floor=(-?\d+) mid=(\d+) x=(\S+) "
    r"y=(\S+) heading=(\S+) moving=(\d+) index=(\d+) count=(\d+) "
    r"route=(\d+) link=(\d+) hold=(\d+)"
)
TRANSITION = re.compile(r"TRANSITION planned=(\d+)")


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

    # The Link crossings, in the order they happen.
    crossing_points = []
    for fields in transitions:
        if fields.get("planned") != "1":
            continue
        tx, ty = (float(v) for v in fields["to"].strip("()").split(","))
        crossing_points.append((tx, ty))
    want_crossings = 2
    if len(crossing_points) != want_crossings:
        failures.append(
            f"made {len(crossing_points)} Link crossings, want {want_crossings}")
    # The forward pair crosses at the right run bottom both times. The
    # reverse B crosses there too, then the reverse A crosses at the left run
    # bottom, which is the foot of the 1F descent.
    wants = [RIGHT_BOTTOM, RIGHT_BOTTOM] if forward else [RIGHT_BOTTOM,
                                                          LEFT_BOTTOM]
    for i, point in enumerate(crossing_points):
        node = wants[i] if i < len(wants) else RIGHT_BOTTOM
        d = math.hypot(point[0] - node[0], point[1] - node[1])
        if d > TOLERANCE:
            failures.append(
                f"crossing {i + 1} at ({point[0]:.2f}, {point[1]:.2f}) is "
                f"{d:.2f} from the expected run bottom node")

    # The annotated nodes, in the order the user drew them.
    path = [(frame["x"], frame["y"]) for frame in frames]
    if forward:
        nodes = [("orange", ORANGE), ("purple/cyan", RIGHT_BOTTOM),
                 ("target", TARGET_3F)]
    else:
        nodes = [("cyan", RIGHT_BOTTOM), ("purple", RIGHT_BOTTOM),
                 ("orange", ORANGE)]
    found = []
    for name, node in nodes:
        distance, index = nearest(path, node)
        found.append((name, distance, index))
        if distance > TOLERANCE:
            failures.append(
                f"the path misses the {name} node by {distance:.2f} units")
    if forward:
        if not (found[0][2] <= found[1][2] <= found[2][2]):
            failures.append(
                "the forward path does not visit orange, purple, then target")
    else:
        if not (found[0][2] <= found[1][2] <= found[2][2]):
            failures.append(
                "the reverse path does not visit cyan, purple, then orange")

    # Each stairwell loop must turn the expected way at every corner. The 3F
    # target leg is a plain approach, so only the 1F and 2F pieces are loops.
    loop_pieces = [piece for piece in pieces if piece[0]["floor"] in (0, 1)]
    if forward:
        loop_pieces = [piece for piece in pieces if piece[0]["floor"] == 0]
        loop_pieces += [piece for piece in pieces if piece[0]["floor"] == 1]
    else:
        loop_pieces = [piece for piece in pieces if piece[0]["floor"] == 1]
        loop_pieces += [piece for piece in pieces if piece[0]["floor"] == 0]
    for piece in loop_pieces:
        floor = piece[0]["floor"]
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
        if turns > 0 and smallest < -0.35:
            failures.append(
                f"floor {floor} has a counterclockwise corner of "
                f"{math.degrees(smallest):.1f} degrees")
        if turns < 0 and largest > 0.35:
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
    print(f"PASS {mode}: floors {got_floors}, two Link crossings on the "
          f"stairwell bottoms, clockwise loop forward / counterclockwise back")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
