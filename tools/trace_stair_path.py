#!/usr/bin/env python3
"""Check a 3D player walk over the procedural library stairwells.

The editor writes one PLAYER line per frame when INK_TRACE_PLAYER is set. Each
line now carries the continuous elevation `z` and the two floor cross-fade
weights `alpha_lo` / `alpha_hi`. This reads that trace and checks:

  * the elevation climbs monotonically 0.0 -> 2.0 (or descends in reverse),
  * `alpha_lo + alpha_hi == 1` on every frame, and both are ~0.5 at the 1.5F and
    2.5F mid-landings,
  * each U-switchback turns clockwise going up and counterclockwise going down,
    with no opposite-direction kink.

Usage: trace_stair_path.py <trace-log> forward|reverse
"""

import math
import re
import sys

START_1F = (316.0, -76.0)
TARGET_3F = (296.0, -95.5)
TOLERANCE = 12.0
TURN_EPSILON = 0.20  # ignore smoothing noise below this many radians
# A switchback half loop turns through roughly pi. The bar stays under a full
# turn so a rounded corner cannot fail it.
MIN_TURN = 1.50
# A right-angle approach turn is allowed; a wrong-way stair flight turns much
# more.
OPPOSITE_CORNER = 0.75

PLAYER = re.compile(
    r"PLAYER dt=(\S+) step_dt=(\S+) floor=(-?\d+) x=(\S+) y=(\S+) "
    r"z=(\S+) heading=(\S+) moving=(\d+) index=(\d+) count=(\d+) "
    r"route=(\d+) sw=(-?\d+) alpha_lo=(\S+) alpha_hi=(\S+)"
)


def parse(path):
    frames = []
    for line in open(path):
        m = PLAYER.match(line)
        if not m:
            continue
        frames.append({
            "dt": float(m.group(1)),
            "floor": int(m.group(3)),
            "x": float(m.group(4)),
            "y": float(m.group(5)),
            "z": float(m.group(6)),
            "heading": float(m.group(7)),
            "moving": int(m.group(8)),
            "sw": int(m.group(12)),
            "alpha_lo": float(m.group(13)),
            "alpha_hi": float(m.group(14)),
        })
    return frames


def signed_turn(points):
    """Sum the signed direction change along a 2D polyline.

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


def segment_turn(frames, z_lo, z_hi):
    """2D points whose elevation stays inside one story's switchback band."""
    points = [(f["x"], f["y"]) for f in frames if z_lo <= f["z"] <= z_hi]
    return signed_turn(points)


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in ("forward", "reverse"):
        print(__doc__)
        return 2
    log, mode = sys.argv[1], sys.argv[2]
    frames = parse(log)
    if not frames:
        print(f"FAIL {mode}: the trace has no player frames")
        return 1

    forward = mode == "forward"
    failures = []
    first, last = frames[0], frames[-1]
    if forward:
        want_start, want_end = START_1F, TARGET_3F
        want_start_z, want_end_z = 0.0, 2.0
    else:
        want_start, want_end = TARGET_3F, START_1F
        want_start_z, want_end_z = 2.0, 0.0

    d_start = math.hypot(first["x"] - want_start[0], first["y"] - want_start[1])
    d_end = math.hypot(last["x"] - want_end[0], last["y"] - want_end[1])
    if d_start > TOLERANCE:
        failures.append(f"the walk starts {d_start:.2f} units from the "
                        f"{'1F' if forward else '3F'} node")
    if d_end > TOLERANCE:
        failures.append(f"the walk ends {d_end:.2f} units from the "
                        f"{'3F target' if forward else '1F'} node")
    if abs(first["z"] - want_start_z) > 0.06:
        failures.append(f"the walk starts at z={first['z']:.3f}, want "
                        f"{want_start_z:.1f}")
    if abs(last["z"] - want_end_z) > 0.06:
        failures.append(f"the walk ends at z={last['z']:.3f}, want "
                        f"{want_end_z:.1f}")

    # Continuous monotonic elevation, no snap back.
    worst = 0.0
    worst_at = None
    for i in range(1, len(frames)):
        dz = frames[i]["z"] - frames[i - 1]["z"]
        if forward and dz < -0.02:
            failures.append(f"elevation drops {dz:.3f} at frame {i}")
        if not forward and dz > 0.02:
            failures.append(f"elevation rises {dz:.3f} at frame {i}")
        if abs(dz) > worst:
            worst = abs(dz)
            worst_at = i

    # The two floors must always sum to one, and both sit at half opacity on
    # the mid-landings.
    half_seen = {0.5: 0, 1.5: 0}
    for frame in frames:
        total = frame["alpha_lo"] + frame["alpha_hi"]
        if abs(total - 1.0) > 0.01:
            failures.append(
                f"cross-fade weights sum to {total:.3f} at z={frame['z']:.3f}")
            break
    for frame in frames:
        for level in half_seen:
            if abs(frame["z"] - level) < 0.05:
                half_seen[level] += 1
                if not (0.45 <= frame["alpha_lo"] <= 0.55 and
                        0.45 <= frame["alpha_hi"] <= 0.55):
                    failures.append(
                        f"at z={frame['z']:.3f} the weights are "
                        f"{frame['alpha_lo']:.2f}/{frame['alpha_hi']:.2f}, "
                        f"want both about 0.5")
    for level, seen in half_seen.items():
        if forward and seen == 0:
            failures.append(f"the walk never reaches the {level + 1:.1f}F "
                            f"mid-landing")

    # Each U-switchback turns the expected way.
    turned = 1 if forward else -1
    print(f"{mode}: max |dz| {worst:.3f} at frame {worst_at}; "
          f"half-floor samples {half_seen[0.5]}/{half_seen[1.5]}")
    for label, lo, hi in (("1F loop", 0.15, 0.85), ("2F loop", 1.15, 1.85)):
        total, smallest, largest = segment_turn(frames, lo, hi)
        if not total:
            failures.append(f"{label} has no sampled path")
            continue
        if forward and total < MIN_TURN:
            failures.append(f"{label} turns {math.degrees(total):.1f} degrees, "
                            f"want clockwise")
        if not forward and total > -MIN_TURN:
            failures.append(f"{label} turns {math.degrees(total):.1f} degrees, "
                            f"want counterclockwise")
        if forward and smallest < -OPPOSITE_CORNER:
            failures.append(f"{label} has a counterclockwise corner of "
                            f"{math.degrees(smallest):.1f} degrees")
        if not forward and largest > OPPOSITE_CORNER:
            failures.append(f"{label} has a clockwise corner of "
                            f"{math.degrees(largest):.1f} degrees")
        print(f"{mode} {label}: signed turn {math.degrees(total):.1f} degrees, "
              f"opposite corners {math.degrees(smallest):.1f} / "
              f"{math.degrees(largest):.1f}")

    if failures:
        print(f"FAIL {mode}: the walk does not match the 3D stairwell plan")
        for failure in failures:
            print(f"  {failure}")
        return 1
    print(f"PASS {mode}: z 0->2 continuous, cross-fade sums to one, "
          f"clockwise up / counterclockwise down")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
