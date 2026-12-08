#!/usr/bin/env bash
# End-to-end check for a play-mode target on another floor. The shipped 3F
# player walks to a 1F target through the reverse Links, then back to a 3F
# target through the forward Links. Every session runs on a temporary copy of
# the shipped levels under /tmp.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=/tmp/ink-ribbon-cross
root=/tmp/ink-ribbon-cross-$$
rm -rf "$root"
rm -f "$out"-*.png "${out}-status.log"
rm -rf "$out"-frames-*
mkdir -p "$root"/levels

echo "== build =="
if ! ./fibs build --rebuild editor >/tmp/ink-ribbon-cross-build.log 2>&1; then
    tail -30 /tmp/ink-ribbon-cross-build.log
    echo "FAIL build"
    exit 1
fi
if grep -E "warning:|error:" /tmp/ink-ribbon-cross-build.log; then
    echo "FAIL build warnings"
    exit 1
fi
fibs_config=$(./fibs config --get)
editor_bin="$(pwd)/.fibs/dist/$fibs_config/editor"
echo "PASS build without warnings"

echo "== the shipped set starts with one player on 3F =="
cp levels/*.lvl "$root/levels/"
python3 - "$root/levels" <<'PYEOF'
import sys, pathlib
root = pathlib.Path(sys.argv[1])
def players(name):
    return [l.split() for l in open(root / name) if l.startswith("player ")]
if not players("re2-library.lvl"):
    print("the shipped 3F player is missing"); raise SystemExit(1)
if players("re2-library-1f.lvl") or players("re2-library-2f.lvl"):
    print("a player record sits on 1F or 2F"); raise SystemExit(1)
for name in ("re2-library-1f.lvl", "re2-library-2f.lvl", "re2-library.lvl"):
    first = open(root / name).readline().strip()
    if first != "ink-level 4":
        print(f"{name} starts with {first!r}, not ink-level 4")
        raise SystemExit(1)
    if any(l.startswith(("target ", "cross_", "route ")) for l in open(root / name)):
        print(f"{name} saved editor-only route state")
        raise SystemExit(1)
print("ink-level 4, no target record, one 3F player")
PYEOF
echo "PASS the shipped set starts with one player on 3F"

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

start_editor() {
    ( cd "$1" && exec -a "$EDITOR_TAG" "$editor_bin" ) \
        >/tmp/ink-ribbon-cross.log 2>&1 &
    pid=$!
    win=""
    for _ in $(seq 1 80); do
        win=$(xdotool search --name "Ink Ribbon Level Editor" 2>/dev/null | head -1 || true)
        [ -n "$win" ] && break
        sleep 0.1
    done
    [ -n "$win" ] || { echo "FAIL window"; cat /tmp/ink-ribbon-cross.log; exit 1; }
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
shot() { import -window "$win" "$1"; }
save_all() {
    xdotool keydown ctrl; sleep 0.1; xdotool key s; sleep 0.1
    xdotool keyup ctrl; sleep 0.8
}
status_text() {
    convert "$1" -crop 560x24+190+776 +repage -resize 300% \
        -colorspace gray -auto-level "$1.status.png" 2>/dev/null
    tesseract "$1.status.png" stdout --psm 7 2>/dev/null | tr -d '\r'
}
expect_status() {
    local file=$1
    local text=$2
    local got
    got=$(status_text "$file")
    if ! printf '%s' "$got" | grep -qF "$text"; then
        echo "FAIL the status in $file does not show '$text'"
        printf '%s\n' "$got"
        exit 1
    fi
}
# Amber target diamond pixels inside a crop. The marker is #ffd166; waypoints
# and Link guides use other colours, and the play-mode player sprite sits at
# the camera centre, so an empty crop is a real absence.
amber() {
    python3 - "$1" "$2" <<'PYEOF'
import subprocess, sys
path, crop = sys.argv[1], sys.argv[2]
out = subprocess.check_output(
    ["convert", path, "-crop", crop, "+repage", "txt:"],
    stderr=subprocess.DEVNULL).decode()
n = 0
for line in out.splitlines():
    if line.startswith("#") or "srgb" not in line:
        continue
    rgb = line.split("(")[-1].split(")")[0].split(",")
    r, g, b = (int(v) for v in rgb[:3])
    if r > 200 and 150 < g < 220 and b < 140:
        n += 1
print(n)
PYEOF
}
expect_amber() {
    local file=$1
    local crop=$2
    local want=$3
    local mode=$4
    local got
    got=$(amber "$file" "$crop")
    if [ "$mode" = "present" ] && [ "$got" -le "$want" ]; then
        echo "FAIL the target marker is missing in $file ($got amber pixels)"
        exit 1
    fi
    if [ "$mode" = "absent" ] && [ "$got" -gt "$want" ]; then
        echo "FAIL the target marker draws in $file ($got amber pixels)"
        exit 1
    fi
}
# Capture the whole walk at screenshot rate, then OCR the frames in order.
# The status strip is a translucent overlay, so a pixel hash or a text-diff
# threshold cannot separate a one-digit floor change from the moving canvas
# behind it. A full burst keeps every frame, so the short leg between two
# Links is always in the evidence.
capture_walk() {
    local tag=$1
    local dir="$out-frames-$tag"
    rm -rf "$dir"
    mkdir -p "$dir"
    local n=0
    local deadline=$((SECONDS + 15))
    while [ "$SECONDS" -lt "$deadline" ]; do
        n=$((n + 1))
        import -window "$win" "$dir/$n.png"
        sleep 0.15
    done
    printf '%s\n' "$n" >"$dir/count"
}
ocr_walk() {
    local tag=$1
    local dir="$out-frames-$tag"
    local count
    count=$(cat "$dir/count")
    : >"${out}-status.log"
    local last=""
    local kept=0
    local i
    for i in $(seq 1 "$count"); do
        local s
        s=$(status_text "$dir/$i.png")
        if [ "$s" != "$last" ]; then
            kept=$((kept + 1))
            cp "$dir/$i.png" "$out-$tag-$kept.png"
            printf '%s\n' "$s" >>"${out}-status.log"
            last=$s
        fi
        case "$s" in *"Target reached"*)
            rm -rf "$dir"
            return 0
            ;;
        esac
    done
    echo "FAIL the player never reported Target reached"
    cat "${out}-status.log"
    exit 1
}
collect_walk() {
    capture_walk "$1"
    ocr_walk "$1"
}
# The status lines must appear in this order as the walk progresses.
expect_walk_sequence() {
    local label=$1
    shift
    python3 - "${out}-status.log" "$label" "$@" <<'PYEOF'
import sys
path, label, *needles = sys.argv[1:]
lines = open(path).read().splitlines()
last = -1
for needle in needles:
    found = -1
    for i in range(last + 1, len(lines)):
        if needle in lines[i]:
            found = i
            break
    if found < 0:
        print(f"{label}: no status line '{needle}' after line {last}")
        print("\n".join(lines))
        raise SystemExit(1)
    last = found
print(f"{label}: " + " -> ".join(needles))
PYEOF
}
check_player() {
    python3 - "$root/levels" "$1" "$2" "$3" <<'PYEOF'
import sys, pathlib
root, floor, x, y = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
names = {"1F": "re2-library-1f.lvl", "2F": "re2-library-2f.lvl",
         "3F": "re2-library.lvl"}
def players(name):
    return [l.split() for l in open(pathlib.Path(root) / name)
            if l.startswith("player ")]
rows = players(names[floor])
if len(rows) != 1:
    print(f"{floor} owns {len(rows)} players, want 1"); raise SystemExit(1)
px, py = float(rows[0][1]), float(rows[0][2])
# The walk ends in the middle of the clicked cell, at most half a cell
# diagonal from the nominal world point.
if abs(px - float(x)) > 6.0 or abs(py - float(y)) > 6.0:
    print(f"{floor} player is {(px, py)}, not near {(float(x), float(y))}")
    raise SystemExit(1)
for other, name in names.items():
    if other == floor:
        continue
    if players(name):
        print(f"the player is still on {other}"); raise SystemExit(1)
print(f"the saved player is on {floor} at ({px:.1f}, {py:.1f})")
PYEOF
}

echo "== the 3F player walks to a 1F target through B reverse then A reverse =="
start_editor "$root"
key Down; key Down   # 3F -> 2F -> 1F, still in edit mode
key p
shot "$out-1f-play.png"
expect_status "$out-1f-play.png" "Player on 3F; click a cell here to set a target"
click 762 297        # 1F target cell at world (300, -100)
shot "$out-1f-target.png"
expect_status "$out-1f-target.png" "Target set on 1F; double-click to walk"
expect_amber "$out-1f-target.png" "48x48+738+273" 50 present
dclick 762 297
collect_walk down
expect_walk_sequence "3F to 1F" \
    "Walking to 1F through 2 Links" \
    "Stairs down to 2F" \
    "Stairs down to 1F" \
    "Target reached"
# The route starts on the player's own floor, so the target marker draws
# nowhere in the other-floor view. The fixed-size gold player sprite accounts
# for about 115 amber pixels; the threshold leaves room for it.
expect_amber "$out-down-2.png" "790x780+190+20" 180 absent
# The arrival keeps the marker on the target floor.
shot "$out-1f-arrived.png"
expect_status "$out-1f-arrived.png" "Target reached"
expect_amber "$out-1f-arrived.png" "36x36+567+391" 40 present
save_all
check_player 1F 300 -100
# The viewed floor followed to 1F: a click is now the waypoint branch.
key f
click 749 291
shot "$out-follows-1f.png"
expect_status "$out-follows-1f.png" "waypoint queued"
key Escape
echo "PASS the 3F player reached the 1F target through two Links"

echo "== the 1F player walks back to a 3F target through A forward then B forward =="
click 936 361        # 3F tab in play mode
shot "$out-3f-view.png"
expect_status "$out-3f-view.png" "Floor 3F"
click 762 297        # 3F target cell at world (300, -100)
shot "$out-3f-target.png"
expect_status "$out-3f-target.png" "Target set on 3F; double-click to walk"
expect_amber "$out-3f-target.png" "48x48+738+273" 50 present
dclick 762 297
collect_walk up
expect_walk_sequence "1F to 3F" \
    "Walking to 3F through 2 Links" \
    "Stairs up to 2F" \
    "Stairs up to 3F" \
    "Target reached"
# The 3F marker is not drawn in the 1F view at the start of the return.
expect_amber "$out-up-2.png" "790x780+190+20" 180 absent
shot "$out-3f-arrived.png"
expect_status "$out-3f-arrived.png" "Target reached"
expect_amber "$out-3f-arrived.png" "36x36+567+391" 40 present
save_all
check_player 3F 300 -100
echo "PASS the 1F player reached the 3F target through two Links"

echo "== switching the viewed floor does not stop a cross-floor walk =="
key f                # restore the fit camera after the return arrival
click 936 457        # 1F tab, player still on 3F
click 762 297
shot "$out-mid-target.png"
expect_status "$out-mid-target.png" "Target set on 1F; double-click to walk"
dclick 762 297
click 936 409        # 2F tab while the walk runs
collect_walk mid
expect_walk_sequence "view switch during the walk" \
    "Stairs down to 2F" \
    "Stairs down to 1F" \
    "Target reached"
save_all
check_player 1F 300 -100
echo "PASS a floor switch during the walk keeps the route running"

echo "== a floor set without Links reports the missing chain and keeps the marker =="
nolink="$root/nolink"
rm -rf "$nolink"
mkdir -p "$nolink/levels"
cp levels/*.lvl "$nolink/levels/"
python3 - "$nolink/levels" <<'PYEOF'
import sys, pathlib
for path in pathlib.Path(sys.argv[1]).glob("*.lvl"):
    lines = [l for l in open(path) if not l.startswith("stair_flight ")]
    path.write_text("".join(lines))
PYEOF
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
pid=""
sleep 0.5
start_editor "$nolink"
key Down; key Down
key p
click 762 297
shot "$out-1f-nolink-target.png"
expect_status "$out-1f-nolink-target.png" "Target set on 1F; double-click to walk"
expect_amber "$out-1f-nolink-target.png" "48x48+738+273" 50 present
dclick 762 297
sleep 0.6
shot "$out-1f-nolink-miss.png"
expect_status "$out-1f-nolink-miss.png" "No cross-floor route to that target"
expect_amber "$out-1f-nolink-miss.png" "48x48+738+273" 50 present
key Escape
shot "$out-1f-nolink-esc.png"
expect_amber "$out-1f-nolink-esc.png" "48x48+738+273" 0 absent
click 762 297
shot "$out-1f-nolink-again.png"
expect_amber "$out-1f-nolink-again.png" "48x48+738+273" 50 present
key p                # leave play mode
shot "$out-1f-nolink-edit.png"
expect_amber "$out-1f-nolink-edit.png" "48x48+738+273" 0 absent
echo "PASS a target with no Link chain keeps its marker, and Esc and edit mode clear it"

echo "== the route left no record and no leftover process =="
python3 - "$root/levels" <<'PYEOF'
import sys, pathlib
root = pathlib.Path(sys.argv[1])
for name in ("re2-library-1f.lvl", "re2-library-2f.lvl", "re2-library.lvl"):
    lines = open(root / name).read().splitlines()
    if lines[0] != "ink-level 4":
        print(f"{name} no longer starts with ink-level 4"); raise SystemExit(1)
    if any(l.startswith(("target ", "cross_", "route ")) for l in lines):
        print(f"{name} saved editor-only route state"); raise SystemExit(1)
print("no level record was added and the save version is unchanged")
PYEOF
kill -0 "$pid" 2>/dev/null || { echo "FAIL the editor died"; exit 1; }
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
pid=""
cleanup
overflow=$(test_leftovers)
[ -z "$overflow" ] || { echo "FAIL leftover:"; echo "$overflow"; exit 1; }
echo "PASS no leftover processes"
echo "ALL CROSS-FLOOR TARGET CHECKS PASSED"
