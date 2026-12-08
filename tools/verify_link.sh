#!/usr/bin/env bash
# End-to-end check for the Link tool on the shipped three-floor set and on
# temporary copies of it. The shipped levels are never edited: every session
# that writes runs in its own copy under /tmp.
set -euo pipefail
cd "$(dirname "$0")/.."
export XVFB_WIDTH=1280
export XVFB_HEIGHT=800
. tools/xvfb.sh

out=/tmp/ink-ribbon-link
root=/tmp/ink-ribbon-link-$$
rm -rf "$root"
rm -f "$out"-*.png
mkdir -p "$root"/create/levels "$root"/draft/levels "$root"/inspect/levels \
         "$root"/walk-1f/levels "$root"/walk-2f-a/levels \
         "$root"/walk-2f-b/levels "$root"/walk-3f/levels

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

echo "== the shipped levels hold the four fresh Links =="
python3 - <<'PYEOF'
import sys

def records(path):
    return [line.split() for line in open(path) if line.startswith("stair_flight ")]

def player(path):
    rows = [line.split() for line in open(path) if line.startswith("player ")]
    return rows

one = records("levels/re2-library-1f.lvl")
two = records("levels/re2-library-2f.lvl")
three = records("levels/re2-library.lvl")
want_one = [["stair_flight", "0", "0", "1", "0", "2",
             "328.000", "-133.500", "344.000", "-125.500",
             "336.000", "-82.000"]]
want_two = [["stair_flight", "1", "0", "0", "0", "0",
             "328.000", "-133.500", "344.000", "-125.500",
             "320.000", "-82.000"],
            ["stair_flight", "1", "0", "2", "0", "2",
             "328.000", "-133.500", "344.000", "-125.500",
             "336.000", "-82.000"]]
want_three = [["stair_flight", "2", "0", "1", "0", "0",
               "328.000", "-133.500", "344.000", "-125.500",
               "320.000", "-82.000"]]
for name, got, want in (("1F", one, want_one), ("2F", two, want_two),
                        ("3F", three, want_three)):
    if got != want:
        print(f"{name} Link records are {got}, want {want}")
        raise SystemExit(1)
if not player("levels/re2-library.lvl"):
    print("the shipped player is missing from 3F")
    raise SystemExit(1)
if player("levels/re2-library-1f.lvl") or player("levels/re2-library-2f.lvl"):
    print("a player record sits on 1F or 2F")
    raise SystemExit(1)
# The two sides of a pair never share a floor. Both 2F records share the one
# switcher gate: the northbound one goes down to 1F and the southbound one up
# to 3F, and their exits are the two different landings.
for rows, floor in ((one, 0), (two, 1), (three, 2)):
    for row in rows:
        if int(row[1]) != floor or int(row[3]) == floor:
            print("a Link side is stored on the wrong floor:", row)
            raise SystemExit(1)
gate = ["328.000", "-133.500", "344.000", "-125.500"]
down = [row for row in two if row[5] == "0" and row[6:10] == gate]
up = [row for row in two if row[5] == "2" and row[6:10] == gate]
if len(down) != 1 or len(up) != 1:
    print("the 2F floor switcher does not hold one gate in each direction")
    raise SystemExit(1)
if down[0][10] != "320.000" or up[0][10] != "336.000":
    print("the 2F switcher exits are not the left and right landings")
    raise SystemExit(1)
print("two pairs, four one-way records, 3F player kept")
print("the 2F records share one gate and differ in direction and exit")
PYEOF
echo "PASS the shipped levels hold the four fresh Links"

echo "== the teleport editor surface is gone =="
if grep -qE "SEL_TELEPORT|HIT_TELEPORT|inspector_teleport|draw_teleports_level|teleport_hold" src/editor.c; then
    echo "FAIL the teleport editor surface is still in src/editor.c"
    exit 1
fi
echo "PASS the teleport selection, hit test, draw, and inspector are absent"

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
    ( cd "$1" && export INK_TRACE_PLAYER=1
      exec -a "$EDITOR_TAG" "$editor_bin" ) \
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
# Plain mousemove: --sync can hang when the pointer already sits on the target.
click() { xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.15; xdotool click 1; sleep 0.6; }
hover() { xdotool mousemove $((WX + $1)) $((WY + $2)); sleep 0.6; }
dclick() {
    xdotool mousemove $((WX + $1)) $((WY + $2))
    xdotool click --repeat 2 --delay 120 1
    # A switcher walk crosses the gate and then walks out to the landing on the
    # new floor, so it is longer than the old run-foot handoff.
    sleep 6.0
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
# OCR the right inspector panel.
inspector_text() {
    convert "$1" -crop 300x560+980+23 +repage -resize 250% \
        -colorspace gray -auto-level "$1.panel.png" 2>/dev/null
    tesseract "$1.panel.png" stdout --psm 6 2>/dev/null | tr -d '\r'
}
expect_inspector() {
    local file=$1
    local text=$2
    local got
    got=$(inspector_text "$file")
    if ! printf '%s' "$got" | grep -qF "$text"; then
        echo "FAIL the inspector in $file does not show '$text'"
        printf '%s\n' "$got"
        exit 1
    fi
}
expect_no_inspector() {
    local file=$1
    local text=$2
    local got
    got=$(inspector_text "$file")
    if printf '%s' "$got" | grep -qiF "$text"; then
        echo "FAIL the inspector in $file still shows '$text'"
        printf '%s\n' "$got"
        exit 1
    fi
}

echo "== the Link tool writes one one-way record into each floor =="
cp levels/*.lvl "$root/create/levels/"
base1=$(grep -c '^stair_flight ' "$root/create/levels/re2-library-1f.lvl")
base2=$(grep -c '^stair_flight ' "$root/create/levels/re2-library-2f.lvl")
start_editor "$root/create"
key Down; key Down   # 3F -> 2F -> 1F
key 7
click 778 276        # 1F left run top end
shot "$out-create-draft.png"
expect_draft "$out-create-draft.png" set
key Up
shot "$out-create-second.png"
expect_draft "$out-create-second.png" set
click 778 306        # 2F left run bottom end
shot "$out-create-linked.png"
save_all
stop_editor
python3 - "$root/create/levels/re2-library-1f.lvl" \
         "$root/create/levels/re2-library-2f.lvl" "$base1" "$base2" <<'PYEOF'
import sys
f1, f2, base1, base2 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
one = [l.split() for l in open(f1) if l.startswith("stair_flight ")]
two = [l.split() for l in open(f2) if l.startswith("stair_flight ")]
if len(one) != base1 + 1 or len(two) != base2 + 1:
    print(f"flight counts are {len(one)} and {len(two)}, want {base1 + 1} and {base2 + 1}")
    raise SystemExit(1)
want1 = ["stair_flight", "0", "0", "1", "0", "0",
         "312.000", "-132.000", "328.000", "-124.000", "320.000", "-92.000"]
want2 = ["stair_flight", "1", "0", "0", "0", "2",
         "312.000", "-96.000", "328.000", "-88.000", "320.000", "-128.000"]
if one[-1] != want1:
    print("the new 1F side is wrong:", " ".join(one[-1])); raise SystemExit(1)
if two[-1] != want2:
    print("the new 2F side is wrong:", " ".join(two[-1])); raise SystemExit(1)
print("one one-way record on each floor, opposite floor pairs and directions")
PYEOF
echo "PASS the Link tool writes the two one-way records"

echo "== the Link hover shows the exact run end, and the inspector reads Link =="
cp levels/*.lvl "$root/inspect/levels/"
start_editor "$root/inspect"
key Down; key Down   # 1F
key 7
hover 778 276
shot "$out-hover.png"
hover 600 400
shot "$out-hover-away.png"
python3 - "$out-hover.png" "$out-hover-away.png" <<'PYEOF'
import subprocess, sys
def count(path, crop, mode):
    out = subprocess.check_output(["convert", path, "-crop", crop, "+repage", "txt:"],
                                  stderr=subprocess.DEVNULL).decode()
    n = 0
    for line in out.splitlines():
        if line.startswith("#") or "srgb" not in line:
            continue
        rgb = line.split("(")[-1].split(")")[0].split(",")
        r, g, b = (int(v) for v in rgb[:3])
        if mode == "cyan" and b - r > 60 and g - r > 60 and b > 120:
            n += 1
        if mode == "purple" and 160 < r < 220 and 120 < g < 180 and b > 220:
            n += 1
    return n
p1 = count(sys.argv[1], "44x40+756+256", "purple")
p2 = count(sys.argv[2], "44x40+756+256", "purple")
if p1 < 4:
    print(f"the snap dot is missing from the run end ({p1} purple pixels)")
    raise SystemExit(1)
if p2 != 0:
    print(f"the snap dot followed the raw cursor ({p2} purple pixels)")
    raise SystemExit(1)
print(f"the purple snap dot sits on the run end ({p1} pixels)")
PYEOF
key s
key shift+s
hover 818 448
shot "$out-hover-nosnap.png"
hover 600 400
shot "$out-hover-nosnap-away.png"
python3 - "$out-hover-nosnap.png" "$out-hover-nosnap-away.png" <<'PYEOF'
import subprocess, sys
def count(path, crop):
    out = subprocess.check_output(["convert", path, "-crop", crop, "+repage", "txt:"],
                                  stderr=subprocess.DEVNULL).decode()
    n = 0
    for line in out.splitlines():
        if line.startswith("#") or "srgb" not in line:
            continue
        rgb = line.split("(")[-1].split(")")[0].split(",")
        r, g, b = (int(v) for v in rgb[:3])
        if b - r > 60 and g - r > 60 and b > 120:
            n += 1
    return n
near = count(sys.argv[1], "44x40+796+428")
away = count(sys.argv[2], "44x40+796+428")
if near < 10:
    print(f"the hover box is missing with both snap toggles off ({near} cyan pixels)")
    raise SystemExit(1)
if away != 0:
    print(f"the hover box followed the raw cursor ({away} cyan pixels)")
    raise SystemExit(1)
print(f"the hover box shows with both snap toggles off ({near} cyan pixels)")
PYEOF
key 1
click 794 275        # select the 1F A forward record at the switcher gate
shot "$out-inspector-a.png"
expect_inspector "$out-inspector-a.png" "Link"
expect_inspector "$out-inspector-a.png" "Link 1 of 1"
expect_inspector "$out-inspector-a.png" "Entry 328.0, -133.5"
expect_inspector "$out-inspector-a.png" "Exit 336.0, -82.0"
expect_inspector "$out-inspector-a.png" "Switch to the other side"
expect_no_inspector "$out-inspector-a.png" "Teleport"
click 1060 277      # Switch to the other side
shot "$out-inspector-b.png"
expect_inspector "$out-inspector-b.png" "Link 1 of 2"
expect_inspector "$out-inspector-b.png" "Entry 328.0, -133.5"
expect_inspector "$out-inspector-b.png" "Exit 320.0, -82.0"
expect_inspector "$out-inspector-b.png" "Floors 2F to 1F"
echo "PASS the Link hover indicator and the Link inspector"

echo "== landing points draw no orange arrival marks =="
key Escape
key Down   # 2F -> 1F
hover 600 400
shot "$out-1f-arrivals.png"
python3 - "$out-1f-arrivals.png" <<'PYEOF'
import subprocess, sys
def orange(path, crop):
    out = subprocess.check_output(["convert", path, "-crop", crop, "+repage", "txt:"],
                                  stderr=subprocess.DEVNULL).decode()
    n = 0
    for line in out.splitlines():
        if line.startswith("#") or "srgb" not in line:
            continue
        rgb = line.split("(")[-1].split(")")[0].split(",")
        r, g, b = (int(v) for v in rgb[:3])
        if r > 200 and g > 130 and b < 180 and r - b > 60 and g - b > 30:
            n += 1
    return n
left = orange(sys.argv[1], "8x8+775+307")    # 1F left landing
right = orange(sys.argv[1], "8x8+787+307")   # 1F right landing
if left != 0 or right != 0:
    print(f"orange arrival marks still draw at the landings ({left}, {right})")
    raise SystemExit(1)
print("the landing points carry no orange cross")
PYEOF
key Escape
shot "$out-level-counts.png"
expect_inspector "$out-level-counts.png" "Links 1"
expect_no_inspector "$out-level-counts.png" "Teleports"
stop_editor
echo "PASS the landing points draw no orange crosses"

write_player() { printf 'player %s %s 0.0000\n' "$2" "$3" >>"$1"; }
check_walk() {
    local old=$1 new=$2 label=$3
    python3 - "$old" "$new" "$label" /tmp/ink-ribbon-link.log <<'PYEOF'
import re, sys
old, new, label, log = sys.argv[1:]
def players(path):
    return [l.split() for l in open(path) if l.startswith("player ")]
if players(old):
    print(f"{label}: the player stayed on the source floor"); raise SystemExit(1)
rows = players(new)
if len(rows) != 1:
    print(f"{label}: the destination floor does not own exactly one player"); raise SystemExit(1)
goals = []
for line in open(log, errors="replace"):
    m = re.match(r"GOAL floor=-?\d+ pos=\(([-0-9.]+),([-0-9.]+)\)", line)
    if m:
        goals.append((float(m.group(1)), float(m.group(2))))
if not goals:
    print(f"{label}: the trace has no final goal"); raise SystemExit(1)
nx, ny = goals[-1]
x, y = float(rows[0][1]), float(rows[0][2])
if abs(x - nx) > 0.01 or abs(y - ny) > 0.01:
    print(f"{label}: the player landed at {(x, y)}, not the exact target {(nx, ny)}")
    raise SystemExit(1)
print(f"{label}: stopped in the final cell centre")
PYEOF
}

echo "== a temp 1F player walks the A side to 2F =="
cp levels/*.lvl "$root/walk-1f/levels/"
write_player "$root/walk-1f/levels/re2-library-1f.lvl" 320.000 -96.000
start_editor "$root/walk-1f"
key Down; key Down
key p
shot "$out-walk-a-before.png"
dclick 791 290
shot "$out-walk-a-after.png"
save_all
stop_editor
check_walk "$root/walk-1f/levels/re2-library-1f.lvl" \
           "$root/walk-1f/levels/re2-library-2f.lvl" "A 1F to 2F"
echo "PASS the A side hands the player from 1F to 2F"

echo "== a temp 2F player walks the A reverse side to 1F =="
cp levels/*.lvl "$root/walk-2f-a/levels/"
write_player "$root/walk-2f-a/levels/re2-library-2f.lvl" 336.000 -91.000
start_editor "$root/walk-2f-a"
key Down   # 3F -> 2F
key p
shot "$out-walk-ar-before.png"
dclick 791 265
shot "$out-walk-ar-after.png"
save_all
stop_editor
check_walk "$root/walk-2f-a/levels/re2-library-2f.lvl" \
           "$root/walk-2f-a/levels/re2-library-1f.lvl" "A reverse 2F to 1F"
echo "PASS the A reverse side hands the player from 2F to 1F"

echo "== a temp 2F player walks the B side to 3F =="
cp levels/*.lvl "$root/walk-2f-b/levels/"
# Stand on the 2F top landing so the direct path crosses the shared gate
# southbound; a left-run start can reach the right run around the foot.
write_player "$root/walk-2f-b/levels/re2-library-2f.lvl" 336.000 -140.000
start_editor "$root/walk-2f-b"
key Down   # 3F -> 2F
key p
shot "$out-walk-b-before.png"
dclick 791 290
shot "$out-walk-b-after.png"
save_all
stop_editor
check_walk "$root/walk-2f-b/levels/re2-library-2f.lvl" \
           "$root/walk-2f-b/levels/re2-library.lvl" "B 2F to 3F"
echo "PASS the B side hands the player from 2F to 3F"

echo "== a temp 3F player walks the B reverse side to 2F =="
cp levels/*.lvl "$root/walk-3f/levels/"
write_player "$root/walk-3f/levels/re2-library.lvl" 336.000 -91.000
start_editor "$root/walk-3f"
key p
shot "$out-walk-br-before.png"
dclick 791 265
shot "$out-walk-br-after.png"
save_all
stop_editor
check_walk "$root/walk-3f/levels/re2-library.lvl" \
           "$root/walk-3f/levels/re2-library-2f.lvl" "B reverse 3F to 2F"
echo "PASS the B reverse side hands the player from 3F to 2F"

echo "== the Link draft drops on Esc, a tool switch, and play mode =="
cp levels/*.lvl "$root/draft/levels/"
draft1=$(grep -c '^stair_flight ' "$root/draft/levels/re2-library-1f.lvl")
draft2=$(grep -c '^stair_flight ' "$root/draft/levels/re2-library-2f.lvl")
start_editor "$root/draft"
key Down; key Down   # 1F
key 7
click 778 276
shot "$out-draft-first.png"
expect_draft "$out-draft-first.png" set
key Escape
shot "$out-esc.png"
expect_draft "$out-esc.png" clear
key Up
click 778 276
shot "$out-esc-second.png"
expect_draft "$out-esc-second.png" set
key Escape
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
python3 - "$root/draft/levels/re2-library-1f.lvl" \
         "$root/draft/levels/re2-library-2f.lvl" "$draft1" "$draft2" <<'PYEOF'
import sys
f1, f2, base1, base2 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
one = sum(1 for l in open(f1) if l.startswith("stair_flight "))
two = sum(1 for l in open(f2) if l.startswith("stair_flight "))
if one != base1 or two != base2:
    print(f"a dropped draft still wrote a pair ({one}, {two})"); raise SystemExit(1)
print("no cancelled draft added a stair flight")
PYEOF
echo "PASS Esc, a tool switch, and play mode drop the Link draft"

echo "== the Link draft drops on New and Open =="
start_editor "$root/draft"
key Down; key Down
key 7
click 778 276
shot "$out-new-before.png"
expect_draft "$out-new-before.png" set
click 35 11
click 30 35
sleep 0.5
shot "$out-new-after.png"
expect_draft "$out-new-after.png" clear
open_level "$root/draft/levels/re2-library-1f.lvl"
key 7
click 825 265
shot "$out-open-draft.png"
expect_draft "$out-open-draft.png" set
open_level "$root/draft/levels/re2-library.lvl"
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
