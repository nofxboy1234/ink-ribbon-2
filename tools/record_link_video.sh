#!/usr/bin/env bash
# Record the fresh Links carrying the player from 1F to 3F and back.
# The run uses a temp copy, puts the player on 1F, turns the Link debug guides
# on in play mode, and drives the cross-floor target with xdotool.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=${1:-docs/videos/link-1f-3f-back.mp4}
root=/tmp/ink-ribbon-video-$$
status=/tmp/ink-ribbon-video-status.log
rm -rf "$root"
mkdir -p "$root/levels" "$(dirname "$out")"
cp levels/*.lvl "$root/levels/"
python3 - "$root/levels" <<'PYEOF'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
for path in root.glob("*.lvl"):
    lines = [l for l in open(path) if not l.startswith("player ")]
    path.write_text("".join(lines))
with open(root / "re2-library-1f.lvl", "a") as f:
    f.write("player 320.000 -96.000 0.0000\n")
PYEOF

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-video-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-video-build.log
    echo "FAIL build"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build"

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
    rm -rf "$root"
}
trap cleanup EXIT INT TERM HUP

editor_log=/tmp/ink-ribbon-video-editor.log
start_editor() {
    ( cd "$1" && export INK_TRACE_PLAYER=1
      exec -a "$EDITOR_TAG" "$editor_bin" ) >"$editor_log" 2>&1 &
    pid=$!
    win=""
    for _ in $(seq 1 80); do
        win=$(xdotool search --name "Ink Ribbon Level Editor" 2>/dev/null | head -1 || true)
        [ -n "$win" ] && break
        sleep 0.1
    done
    [ -n "$win" ] || { echo "FAIL window"; cat /tmp/ink-ribbon-video-editor.log; exit 1; }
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
# Plain mousemove: --sync can hang when the pointer already sits on the target.
click() {
    xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.15
    xdotool click 1; sleep 0.6
}
dclick() {
    xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.15
    xdotool click --repeat 2 --delay 120 1
}
status_text() {
    convert "$1" -crop 560x24+190+776 +repage -resize 300% \
        -colorspace gray -auto-level "$1.status.png" 2>/dev/null
    tesseract "$1.status.png" stdout --psm 7 2>/dev/null | tr -d '\r'
}
# Wait for the route's Target reached line in the editor trace. Polling the
# trace keeps the editor at full speed while the clip records, and the status
# strip is captured once at the end as the machine-checkable evidence.
wait_target() {
    local i want
    want=$(( $(grep -c "STATUS Target reached" "$editor_log" 2>/dev/null || true) + 1 ))
    for i in $(seq 1 240); do
        if [ "$(grep -c "STATUS Target reached" "$editor_log" 2>/dev/null || true)" -ge "$want" ]; then
            import -window "$win" /tmp/ink-ribbon-video-status.png
            status_text /tmp/ink-ribbon-video-status.png >>"$status"
            return 0
        fi
        sleep 0.25
    done
    echo "FAIL the walk never reached its target"
    tail -8 "$editor_log"
    exit 1
}

start_editor "$root"
: >"$status"
ffmpeg -hide_banner -loglevel error -y \
    -f x11grab -draw_mouse 0 -framerate 30 -video_size 1280x800 -i "$DISPLAY" \
    -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p \
    -movflags +faststart "$out" &
ff_pid=$!
sleep 1.2
key p
key d
sleep 0.6

echo "== 1F to 3F =="
click 936 457
sleep 0.8
click 936 361
sleep 0.8
click 702 319
sleep 0.6
dclick 702 319
wait_target
sleep 0.8
key f
sleep 0.4

echo "== 3F back to 1F =="
click 936 457
sleep 0.8
click 762 297
sleep 0.6
dclick 762 297
wait_target
sleep 1.0
key Escape
sleep 0.4

kill -INT "$ff_pid" 2>/dev/null || true
wait "$ff_pid" 2>/dev/null || true
ff_pid=""

echo "PASS the player walked 1F to 3F and back through both Links"
ls -l "$out"
ffprobe -v error -show_entries format=duration,size -of default=nw=1 "$out"
