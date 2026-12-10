#!/usr/bin/env bash
# Walk the top-right 3D stairwells with the real editor and check the shape
# of the player path. The forward run starts at the orange dot from the 1F
# annotation and targets the East Storage cell from the 3F annotation; the
# reverse run starts there and targets the orange. The editor starts the route
# itself, traces every frame, and quits when the target is reached.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=${1:-/tmp/ink-ribbon-stair-path}
root=/tmp/ink-ribbon-stair-path-$$
rm -rf "$root"
mkdir -p "$root/forward/levels" "$root/reverse/levels"

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-stair-path-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-stair-path-build.log
    echo "FAIL build"
    exit 1
fi
if grep -E "warning:|error:" /tmp/ink-ribbon-stair-path-build.log; then
    echo "FAIL build warnings"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build without warnings"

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

# The orange dot from 1F and the East Storage target from 3F.
place_player "$root/forward" "re2-library-1f.lvl" 319.300 -73.800
place_player "$root/reverse" "re2-library.lvl" 296.000 -95.500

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

run_case() {
    local tag=$1 mode=$2 target=$3
    local log="$out-$tag.log"
    : >"$log"
    ( cd "$root/$tag" && export INK_REPRO_CROSS="$mode" INK_TRACE_PLAYER=1 \
        INK_REPRO_TARGET="$target"
      exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >"$out-$tag.out" 2>"$log" &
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
    python3 tools/trace_stair_path.py "$log" "$mode"
}

echo "== 1F orange to the 3F East Storage target =="
run_case forward forward 296.0,-95.5
echo "== 3F East Storage to the 1F orange =="
run_case reverse reverse 319.3,-73.8
echo "PASS the top-right stairwells carry the player around the clockwise loops"
