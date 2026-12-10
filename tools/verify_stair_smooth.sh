#!/usr/bin/env bash
# Check that a 3D stairwell walk never teleports the player, never snaps its
# heading, and never jumps in elevation. Each run uses a temporary copy of the
# shipped levels with one player (optionally placed mid-stair), starts the
# editor's own cross-floor double-click handler, and reads the per-frame
# runtime trace. The shipped levels are never edited.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

root=/tmp/ink-ribbon-stair-smooth-$$
rm -rf "$root"
mkdir -p "$root"

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-stair-smooth-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-stair-smooth-build.log
    echo "FAIL build"
    exit 1
fi
if grep -E "warning:|error:" /tmp/ink-ribbon-stair-smooth-build.log; then
    echo "FAIL build warnings"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build without warnings"

# Copy the shipped floor set and place one player, optionally mid-stair.
prepare_case() {
    local dir=$1 floor_file=$2 x=$3 y=$4 z=${5:-}
    rm -rf "$dir"
    mkdir -p "$dir/levels"
    cp levels/*.lvl "$dir/levels/"
    python3 - "$dir/levels" "$floor_file" "$x" "$y" "$z" <<'PYEOF'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
floor_file, x, y, z = sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
for path in root.glob("*.lvl"):
    lines = [l for l in open(path) if not l.startswith("player ")]
    path.write_text("".join(lines))
record = f"player {x} {y} 0.0000"
if z:
    record += f" {z}"
with open(root / floor_file, "a") as f:
    f.write(record + "\n")
PYEOF
}

xvfb_start
pid=""
cleanup() {
    [ -n "$pid" ] && kill "$pid" 2>/dev/null || true
    [ -n "$pid" ] && wait "$pid" 2>/dev/null || true
    xvfb_stop
    _release_display
    test_reap
    _run_unregister
    rm -rf "$root"
}
trap cleanup EXIT INT TERM HUP

check_trace() {
    python3 - "$1" "$2" "$3" "$4" "$5" <<'PYEOF'
import math, re, sys

tag, path, want_floor, want_z, start_z = (
    sys.argv[1], sys.argv[2], int(sys.argv[3]), float(sys.argv[4]),
    float(sys.argv[5]))
speed, turn, story = 55.0, 10.0, 24.0

statuses, rows = [], []
target_pos = None
target_z = None
pattern = re.compile(
    r"PLAYER dt=(\S+) step_dt=(\S+) floor=(-?\d+) x=(\S+) y=(\S+) "
    r"z=(\S+) heading=(\S+) moving=(\d+) index=(\d+) count=(\d+) "
    r"route=(\d+) sw=(-?\d+) alpha_lo=(\S+) alpha_hi=(\S+)")
for line in open(path):
    if line.startswith("STATUS "):
        statuses.append(line[len("STATUS "):].strip())
    elif line.startswith("PLAYER "):
        m = pattern.match(line)
        if not m:
            print(f"FAIL {tag}: unparsable trace line: {line.strip()}")
            raise SystemExit(1)
        keys = ("dt", "step_dt", "floor", "x", "y", "z", "heading", "moving",
                "index", "count", "route", "sw", "alpha_lo", "alpha_hi")
        rows.append({k: float(v) for k, v in zip(keys, m.groups())})
    elif line.startswith("TARGET "):
        m = re.search(r"pos=\(([-0-9.]+),([-0-9.]+)\) z=([-0-9.]+)", line)
        if m:
            target_pos = (float(m.group(1)), float(m.group(2)))
            target_z = float(m.group(3))

if not rows:
    print(f"FAIL {tag}: the trace has no player frames")
    print(open(path).read())
    raise SystemExit(1)

if abs(rows[0]["z"] - start_z) > 0.06:
    print(f"FAIL {tag}: the walk starts at z={rows[0]['z']:.3f}, "
          f"want {start_z:.2f}")
    raise SystemExit(1)

max_pos = max_dz = max_head = 0.0
max_pos_at = max_dz_at = max_head_at = None
pos_jumps, z_jumps = [], []
for i in range(1, len(rows)):
    a, b = rows[i - 1], rows[i]
    delta = math.hypot(b["x"] - a["x"], b["y"] - a["y"])
    limit = speed * b["step_dt"]
    if delta > max_pos:
        max_pos, max_pos_at = delta, (i, a, b, limit)
    if delta > limit + 0.05:
        pos_jumps.append((i, delta, limit, a, b))
    dz = abs(b["z"] - a["z"])
    dz_limit = limit / story + 0.05
    if dz > max_dz:
        max_dz, max_dz_at = dz, (i, a, b, dz_limit)
    if dz > dz_limit:
        z_jumps.append((i, dz, dz_limit, a, b))
    head = abs(math.atan2(math.sin(b["heading"] - a["heading"]),
                          math.cos(b["heading"] - a["heading"])))
    if head > max_head:
        max_head, max_head_at = head, (i, a, b, turn * b["step_dt"])

i, a, b, limit = max_pos_at
i2, a2, b2, dz_limit = max_dz_at
i3, a3, b3, head_limit = max_head_at
print(f"{tag}: max 2D delta {max_pos:.3f} at frame {i} (step {limit:.3f}); "
      f"max |dz| {max_dz:.4f} at frame {i2} (limit {dz_limit:.4f}); "
      f"max heading delta {max_head:.4f} rad at frame {i3} "
      f"(limit {head_limit:.4f})")

if pos_jumps:
    i, delta, limit, a, b = pos_jumps[0]
    print(f"FAIL {tag}: position jump of {delta:.3f} at frame {i}, "
          f"larger than the {limit:.3f} walk step")
    print(f"      from ({a['x']:.3f}, {a['y']:.3f}, z {a['z']:.3f}) floor "
          f"{int(a['floor'])}")
    print(f"      to   ({b['x']:.3f}, {b['y']:.3f}, z {b['z']:.3f}) floor "
          f"{int(b['floor'])}")
    raise SystemExit(1)
if z_jumps:
    i, dz, limit, a, b = z_jumps[0]
    print(f"FAIL {tag}: elevation jump of {dz:.3f} at frame {i}, "
          f"larger than the {limit:.3f} floor-height step")
    print(f"      from z {a['z']:.3f} to z {b['z']:.3f}")
    raise SystemExit(1)
if max_head > head_limit + 0.002:
    print(f"FAIL {tag}: heading turned faster than the turn rate")
    raise SystemExit(1)

# Whole-floor milestones must not fire at the half landings, and a stop on
# 1.5F must read as a mid-landing rather than "Stairs up to 2F".
expected = {
    "forward": ["Walking to 3F through 2 stairwells", "Mid-landing 1.5F",
                "Stairs up to 2F", "Mid-landing 2.5F", "Stairs up to 3F",
                "Target reached"],
    "reverse": ["Walking to 1F through 2 stairwells", "Mid-landing 2.5F",
                "Stairs down to 2F", "Mid-landing 1.5F", "Stairs down to 1F",
                "Target reached"],
    "landing_stop": ["Walking to 2F through 1 stairwell", "Mid-landing 1.5F",
                     "Target reached"],
    "mid_flight_stop": ["Walking to 1F through 0 stairwells",
                        "Target reached"],
    "interactive_forward": ["Walking to 3F through 2 stairwells",
                            "Mid-landing 1.5F", "Stairs up to 2F",
                            "Mid-landing 2.5F", "Stairs up to 3F",
                            "Target reached"],
    "landing_up": ["Walking to 3F through 1 stairwell", "Stairs up to 2F",
                   "Mid-landing 2.5F", "Stairs up to 3F", "Target reached"],
    "landing_down": ["Walking to 1F through 1 stairwell", "Mid-landing 1.5F",
                     "Stairs down to 1F", "Target reached"],
    "upper_landing_down": ["Walking to 1F through 2 stairwells",
                           "Mid-landing 2.5F", "Stairs down to 2F",
                           "Mid-landing 1.5F", "Stairs down to 1F",
                           "Target reached"],
    "ladder_up": ["Ladder up to 3F", "Target reached"],
    "ladder_down": ["Ladder down to 2F", "Target reached"],
}
forbidden = {
    "landing_stop": ["Stairs up to 2F"],
    "landing_down": ["Stairs down to 2F"],
}
at = 0
for needle in expected.get(tag, []):
    while at < len(statuses) and needle not in statuses[at]:
        at += 1
    if at >= len(statuses):
        print(f"FAIL {tag}: no status '{needle}' after index {at}")
        print("\n".join(statuses))
        raise SystemExit(1)
    at += 1
for needle in forbidden.get(tag, []):
    if any(needle in s for s in statuses):
        print(f"FAIL {tag}: premature status '{needle}'")
        print("\n".join(statuses))
        raise SystemExit(1)

last = rows[-1]
if int(last["floor"]) != want_floor:
    print(f"FAIL {tag}: the player ended on floor {int(last['floor'])}, "
          f"want {want_floor}")
    raise SystemExit(1)
if abs(last["z"] - want_z) > 0.06:
    print(f"FAIL {tag}: the player ended at z={last['z']:.3f}, "
          f"want {want_z:.2f}")
    raise SystemExit(1)
if target_pos is None or target_z is None:
    print(f"FAIL {tag}: the trace has no resolved target")
    raise SystemExit(1)
want_x, want_y = target_pos
if (abs(last["x"] - want_x) > 0.05 or abs(last["y"] - want_y) > 0.05 or
        abs(last["z"] - target_z) > 0.05):
    print(f"FAIL {tag}: the player ended at ({last['x']:.3f}, "
          f"{last['y']:.3f}, {last['z']:.3f}), not the target "
          f"({want_x:.3f}, {want_y:.3f}, {target_z:.3f})")
    raise SystemExit(1)
print(f"PASS {tag}: reached floor {want_floor} at z={want_z:.2f}, "
      f"({last['x']:.3f}, {last['y']:.3f}), no snap")
PYEOF
}

run_case() {
    local tag=$1 start_file=$2 sx=$3 sy=$4 sz=$5 tx=$6 ty=$7 tfloor=$8 wz=$9
    local wfloor=${10}
    local dir="$root/$tag"
    local log="/tmp/ink-ribbon-stair-smooth-$tag.log"
    prepare_case "$dir" "$start_file" "$sx" "$sy" "$sz"
    : >"$log"
    local play_click=""
    case "$tag" in
        interactive_*) play_click=1 ;;
    esac
    ( cd "$dir" && export INK_REPRO_CROSS="forward" INK_TRACE_PLAYER=1
      export INK_REPRO_TARGET="$tx,$ty"
      export INK_REPRO_TARGET_FLOOR="$tfloor"
      export INK_REPRO_PLAY_CLICK="$play_click"
      exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >/tmp/ink-ribbon-stair-smooth-$tag.out 2>"$log" &
    pid=$!
    for _ in $(seq 1 600); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.1
    done
    if kill -0 "$pid" 2>/dev/null; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
        pid=""
        echo "FAIL $tag: the walk did not finish"
        tail -30 "$log"
        return 1
    fi
    wait "$pid" 2>/dev/null || true
    pid=""
    check_trace "$tag" "$log" "$wfloor" "$wz" "${sz:-0}"
}

failures=0
echo "== forward: 1F (316, -76, 0.0) -> 3F (296, -95.5, 2.0) =="
run_case "forward" "re2-library-1f.lvl" 316 -76 "" 296 -95.5 2 2.0 2 ||
    failures=1
echo "== reverse: 3F (296, -95.5, 2.0) -> 1F (316, -76, 0.0) =="
run_case "reverse" "re2-library.lvl" 296 -95.5 2.0 316 -76 0 0.0 0 ||
    failures=1
echo "== interactive double-click: 1F (316, -76) -> 3F =="
run_case "interactive_forward" "re2-library-1f.lvl" 316 -76 "" 296 -95.5 2 \
    2.0 2 || failures=1
echo "== mid-landing stop: 1F -> 1.5F landing (328, -140, 0.5) =="
run_case "landing_stop" "re2-library-1f.lvl" 316 -76 "" 328 -140 0 0.5 1 ||
    failures=1
echo "== mid-flight stop: 1F -> z=0.25 at (320, -110) =="
run_case "mid_flight_stop" "re2-library-1f.lvl" 316 -76 "" 320 -110 0 0.25 0 ||
    failures=1
echo "== mid-landing up: 1.5F (328, -140, 0.5) -> 3F (296, -95.5, 2.0) =="
run_case "landing_up" "re2-library-1f.lvl" 328 -140 0.5 296 -95.5 2 2.0 2 ||
    failures=1
echo "== mid-landing down: 1.5F (328, -140, 0.5) -> 1F (316, -76, 0.0) =="
run_case "landing_down" "re2-library-1f.lvl" 328 -140 0.5 316 -76 0 0.0 0 ||
    failures=1
echo "== upper landing down: 2.5F (328, -140, 1.5) -> 1F (316, -76, 0.0) =="
run_case "upper_landing_down" "re2-library-2f.lvl" 328 -140 1.5 316 -76 0 0.0 0 ||
    failures=1
echo "== ladder up: 2F Library (-212, -60, 1.0) -> 3F Library (-280, 20, 2.0) =="
run_case "ladder_up" "re2-library-2f.lvl" -212 -60 1.0 -280 20 2 2.0 2 ||
    failures=1
echo "== ladder down: 3F Library (-280, 20, 2.0) -> 2F Library (-212, -60, 1.0) =="
run_case "ladder_down" "re2-library.lvl" -280 20 2.0 -212 -60 1 1.0 1 ||
    failures=1

if [ "$failures" -ne 0 ]; then
    echo "FAIL a 3D stairwell walk jumps, snaps, or misses its target"
    exit 1
fi
echo "PASS no 2D jump, no elevation jump, no heading snap; every target reached"
