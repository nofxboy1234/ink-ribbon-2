#!/usr/bin/env bash
# Check that a cross-floor Link walk never teleports the player and never
# snaps its heading. Each run uses a temporary copy of the shipped levels with
# one player, starts the editor's own cross-floor double-click handler on the
# fixed cell, and reads the per-frame runtime trace. The shipped levels are
# never edited.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

root=/tmp/ink-ribbon-stair-smooth-$$
rm -rf "$root"
mkdir -p "$root/forward/levels" "$root/reverse/levels"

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

# One player on one floor, and no player anywhere else.
place_player() {
    local dir=$1 floor_file=$2 x=$3 y=$4
    cp levels/*.lvl "$dir/levels/"
    python3 - "$dir/levels" "$floor_file" "$x" "$y" <<'PYEOF'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
floor_file, x, y = sys.argv[2], sys.argv[3], sys.argv[4]
for path in root.glob("*.lvl"):
    lines = [l for l in open(path) if not l.startswith("player ")]
    path.write_text("".join(lines))
with open(root / floor_file, "a") as f:
    f.write(f"player {x} {y} 0.0000\n")
PYEOF
}

place_player "$root/forward" "re2-library-1f.lvl" 316.000 -76.000
place_player "$root/reverse" "re2-library.lvl" 331.000 -69.400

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

# The editor starts the fixed walk itself, traces every frame, and quits when
# the route reports its target. The trace is the runtime evidence.
check_trace() {
    python3 - "$1" "$2" "$3" <<'PYEOF'
import math, re, sys

tag, path, mode = sys.argv[1], sys.argv[2], sys.argv[3]
speed, turn = 55.0, 10.0
forward = mode == "forward"
want_status = (["Walking to 3F through 2 Links", "Stairs up to 2F",
                "Stairs up to 3F", "Target reached"] if forward else
               ["Walking to 1F through 2 Links", "Stairs down to 2F",
                "Stairs down to 1F", "Target reached"])
want_floor = 2 if forward else 0

statuses, rows, transitions = [], [], []
target_pos = None
pattern = re.compile(
    r"PLAYER dt=(\S+) step_dt=(\S+) floor=(-?\d+) mid=(\d+) x=(\S+) "
    r"y=(\S+) heading=(\S+) moving=(\d+) index=(\d+) count=(\d+) "
    r"route=(\d+) link=(\d+) hold=(\d+)")
for line in open(path):
    if line.startswith("STATUS "):
        statuses.append(line[len("STATUS "):].strip())
    elif line.startswith("PLAYER "):
        m = pattern.match(line)
        if not m:
            print(f"FAIL {tag}: unparsable trace line: {line.strip()}")
            raise SystemExit(1)
        keys = ("dt", "step_dt", "floor", "mid", "x", "y", "heading",
                "moving", "index", "count", "route", "link", "hold")
        rows.append({k: float(v) for k, v in zip(keys, m.groups())})
    elif line.startswith("TRANSITION "):
        fields = {}
        for item in line.split()[1:]:
            key, _, value = item.partition("=")
            fields[key] = value
        transitions.append(fields)
    elif line.startswith("TARGET "):
        m = re.search(r"pos=\(([-0-9.]+),([-0-9.]+)\)", line)
        if m:
            target_pos = (float(m.group(1)), float(m.group(2)))

if not rows:
    print(f"FAIL {tag}: the trace has no player frames")
    print(open(path).read())
    raise SystemExit(1)

# The required status lines appear in this order, with other lines between.
at = 0
for needle in want_status:
    while at < len(statuses) and needle not in statuses[at]:
        at += 1
    if at >= len(statuses):
        print(f"FAIL {tag}: no status '{needle}' after index {at}")
        print("\n".join(statuses))
        raise SystemExit(1)
    at += 1

max_pos, max_pos_at = 0.0, None
max_head, max_head_at = 0.0, None
jumps = []
for i in range(1, len(rows)):
    a, b = rows[i - 1], rows[i]
    delta = math.hypot(b["x"] - a["x"], b["y"] - a["y"])
    limit = speed * b["step_dt"]
    if delta > max_pos:
        max_pos, max_pos_at = delta, (i, a, b, limit)
    if delta > limit + 0.05:
        jumps.append((i, delta, limit, a, b))
    head = abs(math.atan2(math.sin(b["heading"] - a["heading"]),
                          math.cos(b["heading"] - a["heading"])))
    if head > max_head:
        max_head, max_head_at = head, (i, a, b, turn * b["step_dt"])

if not transitions:
    print(f"FAIL {tag}: the walk never changed floors")
    raise SystemExit(1)
arrival_gap = 0.0
for fields in transitions:
    tx, ty = (float(v) for v in fields["to"].strip("()").split(","))
    ax, ay = (float(v) for v in fields["arrival"].strip("()").split(","))
    gap = math.hypot(ax - tx, ay - ty)
    arrival_gap = max(arrival_gap, gap)
    if fields["planned"] != "1":
        print(f"FAIL {tag}: a transition was not a planned Link: {fields}")
        raise SystemExit(1)

i, a, b, limit = max_pos_at
line = (f"{tag}: max position delta {max_pos:.3f} at frame {i} "
        f"(walk step {limit:.3f}), from ({a['x']:.3f}, {a['y']:.3f}) "
        f"floor {int(a['floor'])} to ({b['x']:.3f}, {b['y']:.3f}) "
        f"floor {int(b['floor'])}")
i, a, b, limit = max_head_at
line += (f"; max heading delta {max_head:.4f} rad at frame {i} "
         f"(turn limit {limit:.4f}); max |arrival - to| {arrival_gap:.3f}")
print(line)

if jumps:
    i, delta, limit, a, b = jumps[0]
    print(f"FAIL {tag}: position jump of {delta:.3f} at frame {i}, "
          f"larger than the {limit:.3f} walk step")
    print(f"      from ({a['x']:.3f}, {a['y']:.3f}) floor "
          f"{int(a['floor'])} index {int(a['index'])}")
    print(f"      to   ({b['x']:.3f}, {b['y']:.3f}) floor "
          f"{int(b['floor'])} index {int(b['index'])}")
    for i, delta, limit, a, b in jumps[1:]:
        print(f"      also {delta:.3f} at frame {i}, limit {limit:.3f}")
    raise SystemExit(1)

if arrival_gap > 0.01:
    print(f"FAIL {tag}: a planned Link moved the player from the crossing "
          f"point to its exit by {arrival_gap:.3f}")
    raise SystemExit(1)

if max_head > max_head_at[3] + 0.002:
    print(f"FAIL {tag}: heading turned faster than the turn rate")
    raise SystemExit(1)

last = rows[-1]
if int(last["floor"]) != want_floor:
    print(f"FAIL {tag}: the player ended on floor {int(last['floor'])}, "
          f"want {want_floor}")
    raise SystemExit(1)
# The walk ends in the middle of the target nav cell.
if target_pos is None:
    print(f"FAIL {tag}: the trace has no target cell centre")
    raise SystemExit(1)
want_x, want_y = target_pos
if abs(last["x"] - want_x) > 0.01 or abs(last["y"] - want_y) > 0.01:
    print(f"FAIL {tag}: the player ended at ({last['x']:.3f}, "
          f"{last['y']:.3f}), not the cell centre ({want_x:.3f}, {want_y:.3f})")
    raise SystemExit(1)
print(f"PASS {tag}: reached floor {want_floor}, final position "
      f"({last['x']:.3f}, {last['y']:.3f}), no snap")
PYEOF
}

run_case() {
    local tag=$1 mode=$2 target=$3
    local log="/tmp/ink-ribbon-stair-smooth-$tag.log"
    : >"$log"
    ( cd "$root/$tag" && export INK_REPRO_CROSS="$mode" INK_TRACE_PLAYER=1
      export INK_REPRO_TARGET="$target"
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
        tail -20 "$log"
        return 1
    fi
    wait "$pid" 2>/dev/null || true
    pid=""
    check_trace "$tag" "$log" "$mode"
}

failures=0
echo "== 1F (316, -76) to the 3F point (331, -69.4) =="
run_case "forward" "forward" "331,-69.4" || failures=1
echo "== 3F (331, -69.4) to the 1F point (316, -76) =="
run_case "reverse" "reverse" "316,-76" || failures=1
if [ "$failures" -ne 0 ]; then
    echo "FAIL a cross-floor Link walk jumps the player or snaps its heading"
    exit 1
fi
echo "PASS no per-frame position jump and no heading snap in either direction"
