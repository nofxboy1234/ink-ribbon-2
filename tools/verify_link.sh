#!/usr/bin/env bash
# End-to-end check for the Link tool on a real floor set, plus the existing
# top-right flight handoff. The shipped levels are copied to a temporary
# directory so the check never edits the working tree.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=/tmp/ink-ribbon-link
tmp=/tmp/ink-ribbon-link-levels
rm -f "$out"-*.png
rm -rf "$tmp"
mkdir -p "$tmp/standalone/levels" "$tmp/link/levels"
cp levels/*.lvl "$tmp/standalone/levels/"
cp levels/*.lvl "$tmp/link/levels/"
# The player starts at the foot of the same vertical run on 1F. The Link tool
# and the old standalone flight both answer a northbound walk from here.
printf 'player 320.000 -96.000 0.0000\n' >>"$tmp/standalone/levels/re2-library-1f.lvl"
printf 'player 320.000 -96.000 0.0000\n' >>"$tmp/link/levels/re2-library-1f.lvl"

echo "== build =="
if ! ./fibs build editor >/tmp/ink-ribbon-link-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-link-build.log
    echo "FAIL build"
    exit 1
fi
if grep -E "warning:|error:" /tmp/ink-ribbon-link-build.log; then
    echo "FAIL build warnings"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build without warnings"

xvfb_start
pid=""
cleanup() {
    [ -n "$pid" ] && kill "$pid" 2>/dev/null || true
    [ -n "$pid" ] && wait "$pid" 2>/dev/null || true
    xvfb_stop
    _release_display
    test_reap
    _run_unregister
}
trap cleanup EXIT INT TERM HUP

start_editor() {
    ( cd "$1" && exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >/tmp/ink-ribbon-link.log 2>&1 &
    pid=$!
    win=""
    for _ in $(seq 1 80); do
        win=$(xdotool search --name "Ink Ribbon Level Editor" 2>/dev/null | head -1 || true)
        [ -n "$win" ] && break
        sleep 0.1
    done
    [ -n "$win" ] || { echo "FAIL window"; cat /tmp/ink-ribbon-link.log; exit 1; }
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

stop_editor() {
    [ -n "$pid" ] || return 0
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    pid=""
}

key() { xdotool key --clearmodifiers "$1"; sleep 0.35; }
click() { xdotool mousemove --sync $((WX + $1)) $((WY + $2)) click 1; sleep 0.35; }
dclick() {
    xdotool mousemove --sync $((WX + $1)) $((WY + $2))
    xdotool click --repeat 2 --delay 120 1
    sleep 2.6
}
shot() { import -window "$win" "$1"; }
save_all() {
    xdotool keydown ctrl; sleep 0.1; xdotool key s; sleep 0.1
    xdotool keyup ctrl; sleep 0.8
}
open_level() {
    local path=$1
    xdotool keydown ctrl; sleep 0.1; xdotool key o; sleep 0.1
    xdotool keyup ctrl; sleep 0.6
    xdotool keydown ctrl; sleep 0.1; xdotool key a; sleep 0.1
    xdotool keyup ctrl; sleep 0.1
    xdotool type --clearmodifiers --delay 20 "$path"; sleep 0.3
    xdotool key --clearmodifiers Return; sleep 0.8
}
# Count the cyan "First end on ..." pixels in the Link panel. The crop only
# covers that line, so a non-zero count means a draft is shown.
draft_pixels() {
    convert "$1" -crop 172x18+8+441 +repage txt: 2>/dev/null |
        awk -F'[(),]' '/srgb/ { r=$3+0; g=$4+0; b=$5+0;
            if (b-r>60 && g-r>60 && b>120) c++ } END { print c+0 }'
}
expect_draft() {
    local file=$1
    local want=$2
    local got
    got=$(draft_pixels "$file")
    if [ "$want" = "set" ] && [ "$got" -le 50 ]; then
        echo "FAIL the Link draft is not shown in $file ($got cyan pixels)"
        exit 1
    fi
    if [ "$want" = "clear" ] && [ "$got" -ne 0 ]; then
        echo "FAIL the Link draft survived in $file ($got cyan pixels)"
        exit 1
    fi
}

echo "== the old standalone 1F flight still hands off on its exit =="
start_editor "$tmp/standalone"
key Down; key Down   # 3F -> 2F -> 1F
key p
shot "$out-standalone-before.png"
dclick 778 276
shot "$out-standalone-after.png"
save_all
stop_editor
python3 - "$tmp/standalone/levels/re2-library-1f.lvl" \
         "$tmp/standalone/levels/re2-library-2f.lvl" "$out-standalone-after.png" <<'PYEOF'
import sys
f1, f2, shot = sys.argv[1], sys.argv[2], sys.argv[3]
players = [l.split() for l in open(f1) if l.startswith("player ")]
if len(players) != 1:
    print("the 1F floor no longer owns one player after the old flight"); raise SystemExit(1)
x, y = float(players[0][1]), float(players[0][2])
if abs(x - 332.0) > 0.01 or abs(y + 140.0) > 0.01:
    print(f"the old flight landed at {(x, y)}, not its exit (332, -140)"); raise SystemExit(1)
if any(l.startswith("player ") for l in open(f2)):
    print("the old flight moved the player marker to 2F"); raise SystemExit(1)
print("the old 1F flight handed off and landed on its orange cross")
PYEOF
echo "PASS the old standalone flight still hands off on its exit"

echo "== Link writes one one-way record into each floor =="
base1=$(grep -c '^stair_flight ' "$tmp/link/levels/re2-library-1f.lvl")
base2=$(grep -c '^stair_flight ' "$tmp/link/levels/re2-library-2f.lvl")
start_editor "$tmp/link"
key Down; key Down   # 3F -> 2F -> 1F
key 7
click 778 276
shot "$out-draft.png"
expect_draft "$out-draft.png" set
key Up
shot "$out-draft-2f.png"
expect_draft "$out-draft-2f.png" set
click 778 306
shot "$out-linked.png"
save_all
stop_editor
python3 - "$tmp/link/levels/re2-library-1f.lvl" \
         "$tmp/link/levels/re2-library-2f.lvl" "$base1" "$base2" <<'PYEOF'
import sys
f1, f2, base1, base2 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
one = [l.split() for l in open(f1) if l.startswith("stair_flight ")]
two = [l.split() for l in open(f2) if l.startswith("stair_flight ")]
if len(one) != base1 + 1 or len(two) != base2 + 1:
    print(f"flight counts are {len(one)} and {len(two)}, want {base1 + 1} and {base2 + 1}")
    raise SystemExit(1)
# 1F top end to 2F bottom end. The first side travels north, the second south.
want1 = ["0", "0", "1", "0", "0",
         "312.000", "-132.000", "328.000", "-124.000", "320.000", "-92.000"]
want2 = ["1", "0", "0", "0", "2",
         "312.000", "-96.000", "328.000", "-88.000", "320.000", "-128.000"]
if one[-1] != ["stair_flight"] + want1:
    print("the 1F side is wrong:", " ".join(one[-1])); raise SystemExit(1)
if two[-1] != ["stair_flight"] + want2:
    print("the 2F side is wrong:", " ".join(two[-1])); raise SystemExit(1)
print("one one-way record on each floor, opposite floor pairs and directions")
PYEOF
echo "PASS Link writes the two one-way records"

echo "== the player walks the link and lands on the other exit =="
start_editor "$tmp/link"
key Down; key Down   # 3F -> 2F -> 1F
key p
shot "$out-walk-before.png"
dclick 778 276
shot "$out-walk-after.png"
save_all
stop_editor
python3 - "$tmp/link/levels/re2-library-1f.lvl" \
         "$tmp/link/levels/re2-library-2f.lvl" <<'PYEOF'
import sys
f1, f2 = sys.argv[1], sys.argv[2]
if any(l.startswith("player ") for l in open(f1)):
    print("the player marker stayed on 1F after the link"); raise SystemExit(1)
players = [l.split() for l in open(f2) if l.startswith("player ")]
if len(players) != 1:
    print("2F does not own exactly one player after the link"); raise SystemExit(1)
x, y = float(players[0][1]), float(players[0][2])
# The 1F side's exit is the 2F bottom end, far from the crossing point.
if abs(x - 320.0) > 0.01 or abs(y + 92.0) > 0.01:
    print(f"the player landed at {(x, y)}, not the linked end (320, -92)")
    raise SystemExit(1)
print("the floor changed to 2F and the player landed on the linked run end")
PYEOF
echo "PASS the player crosses the link and lands on the other exit"

echo "== the Link draft drops on Esc, a tool switch, and play mode =="
start_editor "$tmp/link"
key Down; key Down   # 1F
# Esc: a draft on 1F, Esc, then a 2F click must start a first end, not finish
# a pair. The saved count below proves no record was written.
key 7
click 778 276
expect_draft "$out-draft.png" set
key Escape
shot "$out-esc.png"
expect_draft "$out-esc.png" clear
key Up
click 778 276
shot "$out-esc-second.png"
expect_draft "$out-esc-second.png" set
key Escape
# Tool switch: the 1F draft is dropped by switching to Select before the 2F
# click, so that click is again a first end.
key Down
key 7
click 778 276
key 1
key 7
key Up
click 778 276
shot "$out-switch-second.png"
expect_draft "$out-switch-second.png" set
key Escape
# Play mode: entering play drops the draft, so the 2F click is a first end.
key Down
key 7
click 778 276
key p
shot "$out-play-draft.png"
expect_draft "$out-play-draft.png" clear
key p
key 7
key Up
click 778 276
shot "$out-play-second.png"
expect_draft "$out-play-second.png" set
key Escape
save_all
stop_editor
python3 - "$tmp/link/levels/re2-library-1f.lvl" \
         "$tmp/link/levels/re2-library-2f.lvl" "$base1" "$base2" <<'PYEOF'
import sys
f1, f2, base1, base2 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
one = sum(1 for l in open(f1) if l.startswith("stair_flight "))
two = sum(1 for l in open(f2) if l.startswith("stair_flight "))
if one != base1 + 1 or two != base2 + 1:
    print(f"a dropped draft still wrote a pair ({one}, {two})"); raise SystemExit(1)
print("no cancelled draft added a stair flight")
PYEOF
echo "PASS Esc, a tool switch, and play mode drop the Link draft"

echo "== the Link draft drops on New and Open =="
start_editor "$tmp/link"
key Down; key Down   # 1F
key 7
click 778 276
shot "$out-new-before.png"
expect_draft "$out-new-before.png" set
# File > New.
click 35 11
click 30 35
sleep 0.5
shot "$out-new-after.png"
expect_draft "$out-new-after.png" clear
# Open a single-floor level, make a draft, then open another level over it.
open_level "$tmp/link/levels/re2-library-1f.lvl"
key 7
click 825 265
shot "$out-open-draft.png"
expect_draft "$out-open-draft.png" set
open_level "$tmp/link/levels/re2-library.lvl"
shot "$out-open-after.png"
expect_draft "$out-open-after.png" clear
kill -0 "$pid" 2>/dev/null || { echo "FAIL editor died"; exit 1; }
stop_editor
echo "PASS New and Open drop the Link draft"

echo "== no leftovers =="
cleanup
overflow=$(test_leftovers)
[ -z "$overflow" ] || { echo "FAIL leftover:"; echo "$overflow"; exit 1; }
echo "PASS no leftover processes"
echo "ALL LINK CHECKS PASSED"
