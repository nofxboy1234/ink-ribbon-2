#!/usr/bin/env bash
# Record the exact stairwell runs: a 1F player at (332, -68.8) walks to the 3F
# cell (332, -68), then a 3F player at (331, -69.4) walks back to the same cell
# on 1F. Both runs use play-mode Link guides and the real double-click.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=${1:-docs/videos/stair-smooth-1f-3f-back.mp4}
root=/tmp/ink-ribbon-stair-video-$$
clips=/tmp/ink-ribbon-stair-clips-$$
rm -rf "$root" "$clips"
mkdir -p "$root/forward/levels" "$root/reverse/levels" "$clips" "$(dirname "$out")"

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-stair-video-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-stair-video-build.log
    echo "FAIL build"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build"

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

place_player "$root/forward" "re2-library-1f.lvl" 332.000 -68.800
place_player "$root/reverse" "re2-library.lvl" 331.000 -69.400

xvfb_start
pid=""
ff_pid=""
cleanup() {
    if [ -n "$ff_pid" ]; then
        kill -INT "$ff_pid" 2>/dev/null || true
        wait "$ff_pid" 2>/dev/null || true
    fi
    [ -n "$pid" ] && kill "$pid" 2>/dev/null || true
    [ -n "$pid" ] && wait "$pid" 2>/dev/null || true
    xvfb_stop
    _release_display
    test_reap
    _run_unregister
    rm -rf "$root" "$clips"
}
trap cleanup EXIT INT TERM HUP

editor_log=""

start_editor() {
    local dir=$1
    editor_log="/tmp/ink-ribbon-stair-video-$2.log"
    : >"$editor_log"
    ( cd "$dir" && export INK_TRACE_PLAYER=1
      exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >/tmp/ink-ribbon-stair-video.out 2>"$editor_log" &
    pid=$!
    win=""
    for _ in $(seq 1 80); do
        win=$(xdotool search --name "Ink Ribbon Level Editor" 2>/dev/null |
              head -1 || true)
        [ -n "$win" ] && break
        sleep 0.1
    done
    [ -n "$win" ] || { echo "FAIL window"; cat "$editor_log"; exit 1; }
    eval "$(xdotool getwindowgeometry --shell "$win" | tr -d '\r')"
    WX=$X
    WY=$Y
    [ "$WIDTH" = "1280" ] && [ "$HEIGHT" = "800" ] || {
        echo "FAIL window is ${WIDTH}x${HEIGHT}, not 1280x800"
        exit 1
    }
    xdotool windowfocus "$win" 2>/dev/null || true
    sleep 0.8
}

key() { xdotool key --clearmodifiers "$1"; sleep 0.35; }
click() {
    xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.2
    xdotool click 1; sleep 0.7
}
dclick() {
    xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.2
    xdotool click --repeat 2 --delay 120 1
}
wait_target() {
    local i
    for i in $(seq 1 300); do
        if grep -q "STATUS Target reached" "$editor_log" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
    done
    echo "FAIL the walk never reached its target"
    grep -E "^(STATUS|TRANSITION|REPRO)" "$editor_log" | tail -8
    exit 1
}
record() {
    local clip=$1
    ffmpeg -hide_banner -loglevel error -y \
        -f x11grab -draw_mouse 0 -framerate 30 -video_size 1280x800 \
        -i "$DISPLAY" -t 20 -c:v libx264 -preset veryfast -crf 20 \
        -pix_fmt yuv420p -movflags +faststart "$clip" &
    ff_pid=$!
    sleep 1.2
}
stop_record() {
    kill -INT "$ff_pid" 2>/dev/null || true
    wait "$ff_pid" 2>/dev/null || true
    ff_pid=""
}

echo "== 1F (332, -68.8) to 3F cell (332, -68) =="
start_editor "$root/forward" forward
key p
key d
click 788 324           # set the 3F target cell
record "$clips/forward.mp4"
dclick 788 324
wait_target
sleep 1.0
key f
sleep 0.4
stop_record
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
pid=""
sleep 0.5

echo "== 3F (331, -69.4) to 1F cell (332, -68) =="
start_editor "$root/reverse" reverse
key p
key d
click 936 457           # 1F tab
sleep 0.8
click 788 325           # set the 1F target cell
record "$clips/reverse.mp4"
dclick 788 325
wait_target
sleep 1.0
key f
sleep 0.4
stop_record
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
pid=""

printf "file '%s'\nfile '%s'\n" "$clips/forward.mp4" "$clips/reverse.mp4" \
    >"$clips/list.txt"
ffmpeg -hide_banner -loglevel error -y -f concat -safe 0 -i "$clips/list.txt" \
    -c copy -movflags +faststart "$out"
echo "PASS recorded the forward and reverse stairwell runs"
ls -l "$out"
ffprobe -v error -show_entries format=duration,size -of default=nw=1 "$out"
