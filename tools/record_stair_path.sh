#!/usr/bin/env bash
# Record the top-right Link walk from the annotated 1F orange to the 3F East
# Storage target and back. The editor starts the route itself and shows the
# Link guides, so the clip is the real play-mode walk at a readable zoom.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=${1:-docs/videos/stair-clockwise-1f-3f-back.mp4}
root=/tmp/ink-ribbon-stair-path-video-$$
clips=/tmp/ink-ribbon-stair-path-clips-$$
rm -rf "$root" "$clips"
mkdir -p "$root/forward/levels" "$root/reverse/levels" "$clips" "$(dirname "$out")"

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-stair-path-video-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-stair-path-video-build.log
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

place_player "$root/forward" "re2-library-1f.lvl" 319.300 -73.800
place_player "$root/reverse" "re2-library.lvl" 296.000 -95.500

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

record_case() {
    local tag=$1 mode=$2 target=$3
    ( cd "$root/$tag" && export INK_REPRO_CROSS="$mode" INK_TRACE_PLAYER=1 \
        INK_REPRO_TARGET="$target" INK_REPRO_ZOOM=3.0
      exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >/tmp/ink-ribbon-stair-path-video-$tag.out 2>/tmp/ink-ribbon-stair-path-video-$tag.log &
    pid=$!
    ffmpeg -hide_banner -loglevel error -y \
        -f x11grab -draw_mouse 0 -framerate 30 -video_size 1280x800 \
        -i "$DISPLAY" -t 24 -c:v libx264 -preset veryfast -crf 20 \
        -pix_fmt yuv420p -movflags +faststart "$clips/$tag.mp4" &
    ff_pid=$!
    for _ in $(seq 1 600); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.1
    done
    kill -0 "$pid" 2>/dev/null && { echo "FAIL $tag did not finish"; exit 1; }
    wait "$pid" 2>/dev/null || true
    pid=""
    sleep 0.6
    kill -INT "$ff_pid" 2>/dev/null || true
    wait "$ff_pid" 2>/dev/null || true
    ff_pid=""
}

echo "== 1F orange to the 3F East Storage target =="
record_case forward forward 296.0,-95.5
echo "== 3F East Storage to the 1F orange =="
record_case reverse reverse 319.3,-73.8

printf "file '%s'\nfile '%s'\n" "$clips/forward.mp4" "$clips/reverse.mp4" \
    >"$clips/list.txt"
ffmpeg -hide_banner -loglevel error -y -f concat -safe 0 -i "$clips/list.txt" \
    -c copy -movflags +faststart "$out"
echo "PASS recorded the clockwise walk and its reverse"
ls -l "$out"
ffprobe -v error -show_entries format=duration,size -of default=nw=1 "$out"
