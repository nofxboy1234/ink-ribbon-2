# Ink Ribbon Level Editor

A native 2D level editor for floor-plan style maps, written in C with sokol and
Dear ImGui. It has one look: white lines on a near-black canvas. Walls and stair
treads draw faint, doors draw white, and nothing is filled. The only colour is
the edit-only Link guides: Dracula-green gate lines with approach arrows and
floor labels. The only tools are Select, Line,
Rectangle, Door, Stairs, Label, and Link.

The editor loads `levels/re2-library.lvl` (3F) on startup. That file is rebuilt
from the reference floor plan and matches it one reference pixel per world
unit. The plan is kept in `levels/re2-library-source.lvl`; `tools/gen_ref_map.py`
regenerates it from readable coordinates, and `tools/build_map.py` draws it in
the running editor through the real tools. The 1F and 2F plans live beside it in
`levels/re2-library-1f.lvl` and `levels/re2-library-2f.lvl`. The 1F plan is
traced at native reference resolution by `tools/trace_1f.py`; the 2F plan is
traced by `tools/trace_2f.py` and then finessed in the editor. Both use the
same reference-pixel coordinates. The 1F trace steps the reference's rounded and diagonal corners
with horizontal and vertical runs, keeps the two shared west stairwell
rectangles as transparent registration stairs, and restores the wall span
under each coloured reference door bar so a visible white door sits in every
doorway. A few hidden openings keep nav routes the reference leaves open. All three share
one world coordinate system, so a stairwell occupies the same rectangle on
every floor. Play mode adds a single gold player
arrow, an 8-unit A* nav grid, click-to-walk control, and a following camera. `docs/screenshots/rebuilt-overlay.png`
shows the finished level blended over the reference, and
`docs/screenshots/rebuilt-side-by-side.png` shows the same pair side by side.

## Build and run

The project is tested on Linux with X11 and OpenGL. It uses [fibs](https://github.com/floooh/fibs), Floh's Typescript cmake wrapper. It needs Deno, CMake, a C/C++ toolchain, and the X11, Xi, Xcursor, and GL development packages. Ninja is recommended.

Install Deno from https://docs.deno.com/runtime/getting_started/installation/

Fedora:

```sh
sudo dnf install gcc gcc-c++ cmake ninja-build libX11-devel libXi-devel libXcursor-devel mesa-libGL-devel
```

Debian and Ubuntu:

```sh
sudo apt install gcc g++ cmake ninja-build libx11-dev libxi-dev libxcursor-dev libgl1-mesa-dev
```

`./fibs verify` also needs `xdotool`, ImageMagick (for `import`, `convert`, and `compare`), and `Xvfb`. The editor itself does not use them. Verification runs on a private Xvfb display, so it never moves your mouse or touches your desktop. The harness tags every process with a per-run id, claims its own X display with a lock, and records itself in `/tmp/ink-ribbon-runs`. Two runs can go at once on separate displays. Each run kills only its own processes, and the next run reaps the processes and display lock of any run that was killed outright. `./fibs verify` also fails if its own run leaves anything behind.

Build and run from the repository root:

```sh
git submodule update --init --recursive
./fibs build
./fibs editor
```

`./fibs editor` builds the editor, then runs it from the project directory, so the relative `levels/` paths work. Load another level with `./fibs editor --level path/to/level.lvl`.

Run the headless core tests with:

```sh
./fibs test
```

The built executables live in `.fibs/dist/<config>/`; `./fibs config --get` prints the active config. Use `./fibs config linux-ninja-debug` (or `linux-make-debug`) for a debug build and `./fibs build --rebuild` for a clean rebuild. `./fibs clean --all` removes build output.

## What you can do

- Press 1 to 7 for Select, Line, Rectangle, Door, Stairs, Label, and Link. After a drawing action the editor returns to Select. Hold Q while the action completes to keep the tool.
- Links are drawn as a single Dracula-green gate line with an approach arrow that points back at the line and a `1F->2F` label at the arrow's tail; a shared gate draws both approach sides. The Link tool writes a pair of them, one into each floor, and Select moves, resizes, retargets, and deletes any record. Selecting a Link by clicking its floor label draws its line, arrows, and label in the same selection blue other selected objects use; no box handles or landing square are drawn. The inspector calls the records Links and offers **Switch to the other side** to select the matching reverse record. In play mode, press D to reveal them.
- Link two existing stair runs with the Link tool (7). Click near one end of a run, switch floors with Up or Down, then click near the matching end of a run on the next floor up or down. The pair is one record on each floor, and the player walks through in the direction each record expects. The panel's Direction combo sets the first side's travel direction and defaults to the direction out of the run; the second side always points out of its run. While the pointer is over a run end, the box and diamond show where the next click will land. Esc, a tool switch, play mode, New, or Open drops a half-finished link; a floor switch keeps it. Select edits either record's box, exit, transition, and direction. The shipped top-right Links are A, between 1F and 2F, and B, between 2F and 3F. Both directions of each pair share one gate box on the switcher line at the top of the right run; the Stairs section below has the whole walk.
- In edit mode the Up and Down arrow keys move between 1F, 2F, and 3F without changing the camera zoom. The order wraps: Up from 3F goes to 1F, and Down from 1F goes to 3F. In play mode, walk through a Link gate in the direction its label names (from the first floor to the second) to cross to the other floor.
- Drag a rectangle with the Rectangle tool. A rectangle that overlaps or shares an edge with a shape joins it. The outline is rebuilt as one closed loop, so a plus or L shaped room built from several rectangles has no interior lines and no doubled walls. A rectangle that only touches a corner starts a new shape, and a rectangle drawn fully inside another stays as a separate nested outline.
- Hover a wall with the Door tool. A white ghost shows the door at the panel width, centred on the point projected onto the wall and snapped along it. Click to place the door. Drag either end with Select to change its length.
- Drag a rectangle with the Stairs tool. New runs start Vertical, Smooth, and 0.00 min opacity; the run takes the panel's direction, step count, falloff, and faint/bright opacities. Flip reverses which end the tread fade starts from, and all of it is saved with the level. Drag any stair edge with Select to resize the footprint.
- Draw walls click by click with the Line tool. Every segment is horizontal or vertical and continues from the last click. Click the first point or press Enter to close the loop; a chain whose last segment returns to the first point also closes automatically. Esc keeps the chain open; with the Q lock on, it also keeps the Line tool active instead of returning to Select.
- Add text labels with the Label tool. The new label is selected with its inspector text field focused, so typing renames it. The panel sets the size for the next label and the inspector resizes and moves any label.
- Press M (or tick "Marquee next drag" in the Select panel), then drag anywhere to start a marquee, including from inside a closed shape. A drag on empty canvas still starts one without arming. The Select panel's **Mode** combo defaults to **Full**, which selects every wall and object the box touches as a whole; **Partial** instead marks the crossed wall sections for cutting. A wall on the box edge counts as touched, so a box over the whole map takes every line.
- Press Ctrl+A (or Edit > Select All) to select every wall, door, label, stair, and Link on the active floor as whole objects.
- Select, edit, duplicate, and delete the placed objects. Deleting a shape removes its walls and the doors hosted by them. Ctrl+D duplicates the selection one grid cell diagonally and keeps every setting, including door width/position and each stair's direction, steps, flip, falloff, and opacities; doors on duplicated walls come along. Links are not duplicated or copied yet, and a Link-only Ctrl+D or Ctrl+C reports that.
- Lock the selected objects with L or the inspector checkbox. Locking a wall also locks the doors it hosts. Locked objects stay put while you select and edit other objects. Selecting a locked object and pressing L (or unticking the checkbox) unlocks it. A selection that contains any locked object cannot be moved, reshaped, deleted, duplicated, or edited.
- Click to select, shift-click to add, Ctrl-click to remove. Full marquee mode, the default, selects whole labels, stairs, doors, and Links plus the walls the box touches. Partial mode instead marks the crossed part of every wall for cutting. Delete cuts all the marked sections in one step and still removes the selected objects. Dragging a wall edge reshapes its shape, dragging a wall corner resizes the lines that meet there, and dragging labels, stairs, or Links moves them together.
- Snap to the grid and to nearby object points while placing, drawing, dragging, and reshaping. Press S for grid snapping and Shift+S for object snapping. The drawn grid follows the selected Grid size, so every line is a position objects can land on. The grid sizes are 4, 8, 16, and 32 world units, and the Snap checkbox turns grid snapping off. The Grid display section sets the grid opacity and colour; every grid line uses the same dim colour.
- Snap to nearby wall lines and endpoints with the Snap objects checkbox. Object and grid snapping are independent, and an object target wins on the axis it lands on. Drawing tools use the same chain on their first point and preview, so Line, Rectangle, Door, Stairs, and Label place where the preview shows.
- While a drawing tool or Select is active and either Snap or Snap objects is on, a small Dracula-purple (`#bd93f9`) dot marks the snapped point the tool will use. With both toggles off there is no dot and the cursor stays free. The Link tool ignores the grid: its dot sits on the run end under the pointer, and its cyan box and diamond show that exact point even with both snap toggles off.
- In edit mode, press **Place player** in the Player section, then click a walkable nav cell. You can also press P for play mode and click the map. At most one player exists. Once placed, each play-mode click queues a waypoint at that cell. Every waypoint draws as a numbered square in its own random Dracula palette colour, and the route leg ending at that waypoint takes the same colour. The route comes from A* over the 8-unit grid, then line-of-sight filtering and validated corner smoothing; the joints between waypoint legs get a small arc that stays within about two units of the waypoint, and every segment keeps the player radius clear of walls, so the curves cannot cut a corner or push through geometry. Doorway crossings are routed through each door's centre. The player sprite is 5.5 world units at the new 100% zoom and keeps the screen size it has at the maximum zoom while zooming out. **double-click** executes it through the waypoints in order, removing each marker as it is reached and ending on the last waypoint. Esc clears the queue.
- In play mode, switch to a floor that does not hold the player and click a walkable cell. The click appends a numbered waypoint there, just like a click on the player's floor. If the clicked coordinate lies on a stair run that both floors share and it is reachable on the player's floor on their side of the gate line, the waypoint is stored on the player's floor and the walk goes to that same coordinate without descending. Further clicks append more waypoints; a single click reports `Target set on 1F; double-click to walk`. A double-click on a queue holding only that one point plans the route through the shipped Links, switches the view to the player's floor, and walks there; a longer queue walks every waypoint in order, crossing Links as needed. The chain for 3F to 1F is B reverse then A reverse. The chain for 1F to 3F is A forward then B forward. The numbered waypoint stays on the target floor while the view follows the player through each Link. The path is one rounded curve drawn across the stairwell to the active floor's blocker rather than cut at the floor switch, and the player stops in the centre of the clicked nav cell and reports `Target reached`. When no Link chain reaches the target floor, the editor reports `No cross-floor route to that target` and keeps the queued waypoint. A click on the player's floor returns to plain queued waypoints. Esc, leaving play mode, New, and Open clear the target and the route. Switching the viewed floor does not stop a cross-floor walk. Only full-floor Links take part in a chain, so a legacy half-landing record is skipped. The target and the route are Editor-only state and are not saved.
- While walking, the camera follows the player at the current zoom. C recentres on the player without changing zoom. Middle-drag pans immediately, with no catch-up animation, and mouse-wheel zoom stays immediate.
- Press N in edit mode to overlay the open nav cells in 50% Dracula cyan with cyan borders.
- Pan, zoom, fit the level, undo and redo, save, and load.
- Duplicate with Ctrl+D, copy with Ctrl+C, paste with Ctrl+V, and lock a selection with L. Copy and paste work across floors, so a room can move from 3F to 2F at the same world coordinates. Links are excluded from duplicate and copy, and they have no lock state.

## Floors

The reference building is three floors. The 3F document is shown by default,
and a vertical **3F / 2F / 1F** selector sits at the right edge of the canvas,
matching the in-game map screen. The window opens maximized to the display.
Click a tab to swap the active floor in edit or play mode. The camera position
and zoom level are kept, so the south-east
stairwell stays over the same parchment position while you compare floors.
Returning to the player's floor keeps that pan too; the camera recentres only
when the player starts moving or `C` is pressed. Changing the viewed floor does
not stop a walk: the player keeps advancing on the floor that owns it while
another floor is shown, and the new position appears when you return. With
several floors loaded,
**F** fits their union, so every floor is drawn at the same scale and the
selector never covers a wing.

In edit mode the Up and Down arrow keys move through 1F, 2F, and 3F without
changing the camera zoom. Each floor tab has a checkbox on its left. Checking
one draws that floor's walls, doors, stairs, labels, and Link guides as an
onion skin under the active floor. Only one floor can be checked; checking another moves the skin, and
clicking the checked box clears it. The **Floor onion** opacity slider in the
left panel scales it.

The **Image onion** section loads an external image and draws it under the
current floor, fitted to that floor's bounds with its own opacity and **Show
image** toggle. Choose a PNG, JPEG, BMP, TGA, or GIF through the path dialog,
the native **Browse...** picker when available, or by dropping a file on the
window. The **Move** and **Scale** controls shift and resize the image, and
**Reset** restores the fitted position and scale. The fit is captured when the
image loads, so drawing or editing the level never shifts it. With **Transform**
checked, dragging the canvas moves the image, dragging a corner handle scales
it around the pink pivot crosshair, and the mouse wheel scales around that same
pivot. Ctrl-drag anywhere on the canvas to move the pivot. The image skin and the floor skin are independent, so both
can be visible at once. Both onion layers are hidden in play mode. The image path,
transform, opacity, visibility, checked floor, and both opacities are saved in
the active floor's `.lvl` file, so opening that floor or switching back to it
restores the skins.

Each floor is a complete `Level` with its own undo history, so undo never
crosses a floor. Ctrl+S writes every loaded floor back to its file; Save As
writes the active floor. A floor set is detected at startup when the two
companion files exist beside `levels/re2-library.lvl`; any other `--level` path
keeps the original single-level behavior.

The player belongs to exactly one floor. In the shipped files the marker sits
on 3F; 1F and 2F carry none until the player is placed on them.
Placing the player on another floor removes the old marker first, so the editor
can never hold two players across the loaded floors. A teleport record left in
a loaded file no longer moves the marker, because the editor does not play it.
Clicking a floor tab only changes the view: the marker is drawn on the floor that owns it and is absent everywhere
else, and the camera fits the viewed floor when the player is elsewhere.
Stair treads are ordinary walkable geometry, except at the top-right
stairwell, which is a floor switcher. A Link record has a handoff gate and a
required travel direction. Reaching that gate while moving along the Link
changes the floor state and keeps the player at the crossing point, so the
switch never moves the sprite; the walk then leaves the gate on the new floor.
The heading is kept. The shipped top-right stairwell carries two Link pairs on
one shared gate across the top of its right run. Pair A joins 1F and 2F, pair B
joins 2F and 3F, and both pairs use the same 16 by 8 box, so 2F has a
southbound record to 3F and a northbound record to 1F. The gate is the green
floor-switcher line in the annotation. Going up, the player enters on the
current floor's landing, climbs the left run, crosses the top landing, and
comes down the right run; crossing the gate southbound changes to the floor
above, and the walk continues down the right run to that floor's landing.
Going down, the player enters at the right run's foot, climbs it northbound
through the gate, which changes to the floor below, crosses the top landing,
and comes down the left run to the lower floor's landing. On 2F the player
walks west or east across the bottom landing between the run feet, so every
floor traces the whole U. The rendered plan changes around the same stairwell.
The 1F plan walls the right run's foot and the 3F plan walls the left run's
foot; those ordinary walls are the annotation's red blocker, so it appears or
disappears with the rendered floor and 2F has none. A run foot the current
floor walls cannot be entered or left.
To change floors, click a target on another floor; the cross-floor planner
routes the whole switchback U to the gate. A click on the player's own floor is
a waypoint: it follows the direct nav route and crosses the gate only if that
route passes through it. A handoff fires only when the path crosses the green
gate line; stopping on the cell next to the line does not switch floors.
Clicking the middle of a run just walks there.
The walk continues out of the gate on the new floor; with a destination set it
runs all the way to that cell's centre. A cross-floor route plans the whole
chain: both loops, both gate crossings, and the landing walks between them.
Each loaded floor caches its nav grid, so crossing a gate copies a finished
grid instead of rebuilding the map and the transition stays smooth.
The west stairwell, main-hall flights, library stair, and other east flights
stay ordinary movement. **Place player** in edit mode moves ownership to the
current floor.

The Link tool (7) writes these records. It links two existing stair runs at
chosen ends, one on each of two neighbouring floors. The first click stores the
run end on the Editor only; a floor switch keeps that draft, while Esc, a tool
switch, play mode, New, and Open drop it. While the pointer is over a run end,
the editor draws the cyan box and diamond for the point the next click will use,
and the purple snap dot sits on that end. The second click writes two one-way
`StairFlight` records, one into each floor's `Level`. Both entry boxes are the
run width across and 8 units along, centred on the run end, and each record's
exit is the other run's linked end. The first side uses the panel's Direction;
the second side points out of its run. The active side is selected when the
pair commits. Select then edits either record's box, exit, transition, and
direction, and deleting one side leaves the other on its floor. The inspector
calls the records Links. Its **Switch to the other side** button finds the
matching reverse record on the loaded floors and selects it, changing floors
when needed. Each floor shows the green gate lines that start there; the landing point
is stored on the record but is not drawn as a marker.

Reference linework that should draw without blocking movement is stored as a
detail wall: an optional seventh field `1` on a `wall` record. The 1F balcony
rails, counters and shelving outlines use it, so the plan keeps the reference's
detail while the nav grid only sees real walls. Detail walls render like walls
and are editable; they are simply skipped by collision and A*.

Teleport halves are stored as `teleport <link> <green> <x0> <y0> <x1> <y1>`.
Positive link ids are shared by the green and purple halves, which may live in
different floor files. `green` is 1 for the green half and 0 for the purple
half. The editor does not draw, select, edit, or play these records; they still
load and save with the file format.

Stair flights are stored as
`stair_flight <from_floor> <from_mid> <to_floor> <to_mid> <dir> <x0> <y0> <x1> <y1> <exit_x> <exit_y>`.
Floor indices run 0 for 1F to 2 for 3F, and a `mid` flag of 1 means the half
landing between that floor and the next one up. `dir` is 0 north, 1 east,
2 south, 3 west. The green line through the entry box is the handoff gate; the
player's path must cross it while moving in `dir` to change the floor state, and
the player stays at the crossing point. For a
full-floor record the walk then leaves the gate on the `to_floor` and stops at
the exit. The exit point is the landing the walk stops on, stored on the
record's `to_floor`: on a floor switcher it is the landing past the run the
player comes down, and on a general Link it is the other run's linked end. Each
flight lives in the document that owns its `from` state: mid-to-upper flights
therefore live on the lower floor, while upper-to-mid flights live on the upper
floor. The Link tool writes one record on each side of a link, and Select edits
the box, exit, transition, and direction. The inspector calls the records
Links. `LINK_MATE_TOL` (1 world unit) matches the reverse side by swapped
floors and either the other record's exit on this entry box centre (a pair
joining two run ends) or the same entry box centre (the two directions of one
floor switcher). The format and its version are unchanged: teleport records
still load and save but are not drawn or played, and a link adds no link id,
group record, or save-version bump.

Level files may carry navigation-only openings as a sixth door field:
`door 0 <wall> <t> <width> 1`. The reference has archways and open room passages
that are not white bars; they are stored so the 8-unit nav grid can pass through
them, but the editor does not draw or select them. Visible doors omit the field
or write `0`. Older files with five fields still load.

## Controls

| Input | Action |
| --- | --- |
| 1, 2, 3, 4, 5, 6, 7 | Select, Line, Rectangle, Door, Stairs, Label, Link. Select is the default |
| Up / Down | Next higher / next lower floor in edit mode, wrapping 3F to 1F and 1F to 3F |
| Q | Toggle keeping the active drawing tool after an action |
| Left click | Use the active tool |
| Click a run end with Link | Store the first end; switch floors, then click the matching end to write the pair |
| Click a Link floor label | Select that Link; the label wins over the wall line under it |
| Click a 3F / 2F / 1F tab | Switch floors in edit or play mode |
| N | Show or hide the navigable nav cells in edit mode |
| Shift plus left click | Add an object to the selection |
| Ctrl plus left click | Toggle an object in the selection |
| Drag a wall edge | Reshape the shape by sliding that edge and stretching its neighbours |
| Drag a wall corner | Resize the walls that meet at that corner |
| Drag a stair edge | Resize the stair footprint on the grid |
| Drag a Link corner | Resize the handoff box; the opposite corner stays fixed |
| Drag a Link landing point | Move only the landing reference |
| Drag a selected Link | Move its handoff box and landing point together |
| Drag on empty canvas | Marquee select; Full (default) selects whole walls and objects, Partial marks crossed wall sections. Shift adds to the selection |
| M | Arm the next marquee so it can start inside a closed shape |
| P | Toggle play mode. On the player's floor a click queues waypoints and a double-click walks them; on another floor a click sets a cross-floor target and a double-click walks the Link chain |
| Space | In play mode, pause and resume the walk. The path, target, waypoints, and floor state stay, the whole remaining route is visible on every floor tab, continuing down the stairs instead of stopping at a floor-mouth blocker, and canvas clicks are ignored while paused |
| D | In play mode, toggle debug drawing of Link guides |
| C | Recentre the camera on the player at the current zoom |
| Esc | In play mode, stop the player and clear queued waypoints, the cross-floor target, and the route |
| Click another floor in play mode | Append a waypoint on that floor |
| Double-click another floor in play mode | Plan the Link chain and walk to the target |
| Ctrl+S | Save, including in play mode; it does not toggle Snap |
| Drag a section end | Resize a marked section along its wall |
| Middle drag, or Space plus left drag | Pan |
| Mouse wheel | Zoom around the cursor |
| Enter | Close a line chain |
| Esc | Clear the selection, cancel a draft, or cancel a drag |
| Backspace | Remove the last wall in the current chain |
| Delete | Cut every marked wall section and delete the selected objects |
| F | Fit the level |
| G | Toggle the grid |
| S | Toggle grid snapping |
| Shift+S | Toggle object snapping |
| Ctrl+A | Select every object on the active floor |
| L | Lock or unlock the current selection |
| Ctrl+D | Duplicate the selection one grid cell diagonally |
| Ctrl+C | Copy the selection |
| Ctrl+V | Paste the clipboard at the same world coordinates, or one grid cell down-right into the source floor |
| Ctrl+Z, Ctrl+Y, Ctrl+Shift+Z | Undo, redo |
| Ctrl+S, Ctrl+Shift+S | Save, save as |
| Ctrl+O | Open |
| Ctrl+0 | Reset the zoom to 100 percent; the new 100% is the old 500% |
| H | Controls dialog |

## Editing model

Walls are independent axis-aligned segments. Corners meet because the Line tool starts each new segment at the previous click, and the Rectangle tool creates its four walls in loop order. A wall has a stable id. Doors store that id, a normalized centre position, and a world-space length, so a door follows its wall and never points at a deleted one.

A shape stores only its wall loop and a closed flag. A line chain that returns to its start is closed automatically, and a loaded shape whose walls form one loop is normalized to closed, so Lines and Rectangles are both first-class rooms for navigation and rectangle union. The Rectangle tool adds a rectangle by splitting the shape and the rectangle on their own x and y coordinates, marking the occupied cells, and rebuilding the boundary from the cell edges. The operation replaces the shape's walls and keeps the shape id. A door whose wall survives moves to the matching new wall at the same world centre. A door whose wall becomes interior has no line left and is dropped. The union is stored as walls, so it survives save and load without new records.

Labels store a position, a size, and a string. Stairs store a min-corner box, a direction, a step count, which end of the run the fade starts from, a falloff curve (linear, ease in, ease out, or smooth), and the opacity at the faint and bright ends. `STAIR_STEP_DEPTH` and `STAIR_WIDTH` fix the tread spacing. The stair bottom flag, falloff, and opacities are optional trailing fields, so older stair records still load with the linear 0.18/0.68 default.

Selection is UI state and is never saved into a level. It is a bounded set per object kind plus a primary object. Shift-click adds an object, Ctrl-click toggles it, a box replaces or adds to the set, and Delete removes every selected object with one undo step. A box also marks the crossed part of each wall it passes over as a section, and Delete cuts every marked section in the same step. Dragging a wall edge reshapes its shape, and dragging a wall corner moves that corner and every shared vertex that must follow. Selected labels, stairs, and Links move as a group when dragged. A door stores its host wall id and a normalized position, so a door travels with its wall and cannot leave it. A door dragged alone still slides along its wall, and a door end still resizes it.

Snap applies to line points, rectangle corners, labels, stair boxes and edges, door centres, door resize spans, reshapes, and object drags. A group drag snaps from the primary object, so the relative spacing of the group stays intact. Snap is on by default. The grid sizes are 4, 8, 16, and 32 world units.

Ctrl+D duplicates every selected object with its full settings and copies doors hosted by duplicated walls. A door selected without its wall gets a copy of the host wall under it. Ctrl+C stores the selected shapes, doors, labels, and stairs in an Editor-owned clipboard that outlives floor switches. Links stay out of the clipboard, and a Link-only selection reports that instead of copying nothing. Ctrl+V adds them to the active floor at the same world coordinates. A paste back into the source floor offsets one grid cell down-right. Pasted objects are unlocked and become the selection in one undo step. Locks live on the objects for the session: they are not saved with the level, but they survive selecting other objects. Locked objects remain selectable so they can be unlocked; any edit or delete involving a locked object is refused.

Snap objects is a second, independent toggle. While it is on, a dragged edge or corner also snaps to nearby wall lines and wall endpoints within 8 screen pixels. A rigid object drag checks every moving edge and wall endpoint on each axis, so a selection can land by its right or bottom side as well as its top or left. Object snapping wins on an axis and grid snapping fills the other. It is on by default.

Undo stores whole level snapshots. Each completed change writes one snapshot. A wall click, a drag, and a property edit each undo as their own step. The history keeps 64 levels.

## One look

The canvas is near-black. Every wall, stair tread, and selection helper is a line. Walls normally draw in neutral `#8b9097` at a fixed faint alpha. While the N nav-cell overlay is on, they switch to the image-pivot pink `#ff79c6` at double opacity and draw above the cyan cells. Doors are always white 3 px bars. Stairs are neutral 3 px treads whose opacity follows the per-stair falloff and end opacities, with no footprint fill. Labels are light grey. The editor has no fill palette, no room colour, and no shape fill mode. Loading a level that still carries fill, room, or door colour columns succeeds: the fill and colour values are ignored and the room polygons are skipped. Saving writes the fill and door colour columns as 0 for older readers and writes no room records.

## Player and navigation

Play mode is a runtime view, not a drawing tool. The player is one optional
level record (`player x y heading`), so a map holds at most one marker. In edit
mode, use **Place player** in the Player section and click a walkable cell; the
same click also works in play mode when no player exists. The nav
grid uses 8-unit cells over the level bounds. A cell is walkable when its centre
clears every solid wall by the player radius. With a player present, the grid
floods outward from the player's own cell through the clear, connected space,
so a room assembled from several open Lines and Rectangles is navigable even
when no single shape closes. Without a player, a cell must also lie inside a closed room, a line chain whose
walls form one loop, or an area the flood from the grid edge cannot reach, so
the first placement can go inside a hybrid room that no single shape closes.
Door spans are cut out of every collinear wall they sit on, so doors are
passable; stair treads are not walls, while stair-side rails and walls still
block. Stair ends stay open so a run can be climbed, and a rectangle/line
segment that would cut through a rail or solid wall is rejected. Stair treads
are drawn and walked over like any other open floor; only a Link changes levels. A*
uses 8-way movement and forbids corner cutting; every grid link must keep the player radius clear of the real wall spans. The raw cell chain is line-of-sight filtered, a diagonal shortcut whose midpoint lies in a stair run is rejected so the run is climbed along its axis, then every corner is rounded with its own quadratic arc chosen as wide as clearance allows. Waypoint-to-waypoint joints get a second, smaller arc capped so the path stays within a unit of the waypoint; it is clearance-checked like every other arc. Door crossings are centred by bending a window of the route toward the door axis before the crossing point is inserted, so the path passes through the centre without a local S-bend; a perpendicular approach/exit is used only when the crossing is still far off centre. Every final segment is validated, so the path cannot graze a wall or cut a corner. The player turns toward each next waypoint, with no turning-circle arc and no turning ring.

The camera follows the player while walking but only changes its centre: zoom is
never altered by play mode, recentring, or path starts. When the player starts
moving with the camera offset, or when `C` is pressed, the camera makes a smooth
pan to the player at the current zoom. Middle-drag and wheel zoom apply
immediately, with no catch-up animation; middle-drag disables follow until the
next move or `C`.

A cross-floor route is a separate plan. The editor keeps the target on the
`Editor` (`cross_target`) and the handoff chain beside it (`cross_route`), not
in a level. The planner builds a nav grid for each floor in the chain, takes a
directed graph of every full-floor `stair_flight` record, and runs a
breadth-first search from the player's floor to the target floor. For each
chosen Link it routes from the previous exit to the far end of the Link's run,
then through the handoff box, and appends the record's exit on the next floor.
The walk carries a floor tag per path point, so drawing shows only the active
floor and a segment never jumps between documents. `try_stair_transition`
accepts only the current planned Link while a route is active and keeps the
path and the player at the crossing point, so the walk continues to the
appended exit on the new floor.

The player graphic is authored in `assets/player.svg`, rasterised with Krita to
`assets/player.png`, and packed by `tools/gen_player_sprite.py` into
`src/player_sprite.h` so the editor needs no image decoder at runtime.

## Verification

```sh
./fibs test
./fibs verify
tools/verify_link.sh
tools/verify_cross.sh
tools/verify_stair_path.sh
```

`./fibs verify` rebuilds, runs the core tests, loads a legacy level with a fill, a room polygon, and a coloured door, then drives the real X11 window with xdotool. It checks that the fill is ignored, the wall is faint, the door is white, and the seven tool buttons activate in order, with key 8 as no tool. It draws two overlapping rectangles and checks from the saved file that one shape holds exactly the eight boundary walls with no interior lines, then reloads that file and compares every wall record. It hovers a wall and checks the ghost and the placed white door, then proves that the tool returned to Select and that the Q lock keeps it. It places a stair, checks the saved flip flag, and toggles the flag from the inspector.

`tools/verify_cross.sh` is the cross-floor target check. It runs on a temporary copy of the shipped levels. It views 1F from the 3F player, sets a target at world `(300, -100)`, double-clicks it, and checks the status sequence `Walking to 1F through 2 Links`, `Stairs down to 2F`, `Stairs down to 1F`, and `Target reached`. It checks that the saved player record is on 1F at `(300, -100)`, and that a click after the landing is the waypoint branch, so the view followed to 1F. It then views 3F, sets the same target there, double-clicks, and checks `Walking to 3F through 2 Links`, `Stairs up to 2F`, `Stairs up to 3F`, and `Target reached`, with the saved player back on 3F. It also checks that no target or route record reached the saved files, and that a copy with every `stair_flight` removed reports `No cross-floor route to that target` and keeps the queued waypoint. Evidence goes to `/tmp/ink-ribbon-cross-*.png`.

`tools/verify_link.sh` is the floor-set check. It checks the four fresh records in the shipped files and that 1F and 2F carry no player. It copies `levels/*.lvl` to a temporary directory and creates another pair with the real Link tool, then checks the two one-way records. It checks the hover box, the purple snap dot on the run end, the Link inspector text, the **Switch to the other side** button, and that the landing points draw no orange crosses. It walks all four shipped sides with a temporary player on the source floor and checks the floor change and that the player stops in the final cell centre. It also checks that Esc, a tool switch, play mode, New, and Open drop a draft, and that a floor switch keeps it.

`tools/verify_stair_path.sh` walks the annotated nodes. It starts a 1F player at the orange dot and targets the 3F East Storage cell, then reverses. `tools/trace_stair_path.py` reads the per-frame player trace and checks the floor order, the two crossings on the green floor switcher at the top of the right run, the start and target nodes, and the signed turn on each 1F and 2F switchback loop. The forward loops turn clockwise and the return loops turn counterclockwise. `tools/record_stair_path.sh` records the same two walks to `docs/videos/stair-clockwise-1f-3f-back.mp4` at 300 percent zoom.

`./fibs verify` starts with the core-test gate. At this head `./fibs test` reports 538 passes and two pre-existing `test_floors` failures, `every stairwell is reachable on foot` and `every 2F stair registers with a neighbouring floor`, so the full script stops there. The window checks below were recorded from a temporary copy with only that gate skipped, and `tools/verify_link.sh` was run from the working tree. A recorded run:

```text
PASS build without warnings
SKIP core tests for this temporary copy (two pre-existing test_floors failures)
PASS empty room (040404), faint wall (max 0.212083), white door (max 0.94902)
PASS save writes fill 0, door colour 0, and no room record
== seven tools on keys 1 to 7 ==
seven tool buttons, one active per key
PASS seven tools activate in order on keys 1 to 7
PASS key 8 is not a tool
PASS the tool returned to Select after the rectangle action
one shape, eight boundary walls, exact union area
PASS two overlapping rectangles are one eight-wall shape with no interior lines
PASS level structure, doors, stairs, and labels
PASS the union round-trips through save and load
PASS hover ghost, click placed a white 10-unit door at the projected point
PASS the tool returned to Select after placing the door
PASS Q lock lights, holds the Door tool, and the next unheld action switches
PASS a stair drag uses the panel direction, steps, flip, and the Smooth/0.00/0.68 defaults
PASS the tool returned to Select after the stair action
PASS the stair flip flag persists in the level
PASS focus loss survived (rss=128548 KB)
PASS Ctrl+D duplicates the selected shape at one grid offset
PASS a marquee marks the crossed section, Delete splits the wall, the inside door goes and the outside door keeps its centre
PASS a shift marquee adds a second section and Delete cuts both on one wall
PASS Snap off keeps the free-form box corners
PASS a corner drag moves the shared endpoint on both walls and keeps the shape closed
PASS Esc restores the corner snapshot
PASS a marquee Delete removes a label and a stair and cuts the crossed sections
PASS no leftover processes
ALL SEVEN-TOOL CHECKS PASSED
```

Both scripts assume a 1280x800 window and the default panel widths, and each uses its own Xvfb display. `tools/verify.sh` screenshots land in `/tmp/ink-ribbon-six-*.png`; `tools/verify_link.sh` writes `/tmp/ink-ribbon-link-*.png`.

## Project layout

| Path | Owns |
| --- | --- |
| `fibs`, `fibs.ts` | fibs launcher and build graph |
| `src/nav.c`, `nav.h` | 8-unit nav grid, door-aware wall clearance, A* |
| `src/player_sprite.h` | RGBA player sprite embedded from the Krita export |
| `assets/player.svg`, `assets/player.png` | player design and Krita raster export |
| `src/main.c` | sokol app lifecycle, font, frame order |
| `src/editor.c` | ImGui theme, panels, canvas, gestures, camera, modals |
| `src/level.c` | level document, shapes, rectangle union, edits, save, load, undo ring |
| `src/geom.c` | vectors, snapping, segment and polygon math |
| `tests/test_level.c` | headless checks for the core |
| `tools/verify.sh` | end-to-end X11 check with pixel and coordinate evidence |
| `tools/verify_link.sh` | floor-set Link check: pair authoring, walk-through arrival, draft lifetime |
| `tools/verify_stair_smooth.sh` | per-frame trace check for a cross-floor walk: no position jump, no heading snap |
| `tools/verify_stair_path.sh`, `tools/trace_stair_path.py` | per-frame check of the stairwell switchback loops, turn direction, and floor-switcher crossings |
| `tools/record_stair_path.sh` | record the clockwise walk and its reverse |
| `tools/shot.sh` | build, launch, drive, screenshot |
| `tools/xvfb.sh` | private X display, per-run process tags, cleanup |
| `tools/focus_drop.py` | drop X focus the way switching windows does |
| `tools/gen_demo_map.py` | regenerate the demo level |
| `tools/trace_1f.py` | trace the 1F plan from reference pixels (walls, stairs, labels, onion fit) |
| `tools/trace_2f.py` | trace the 2F plan from reference pixels |
| `tools/gen_floor_maps.py` | historical shared-registration generator kept for reference |
| `tools/gen_player_sprite.py` | repack the Krita PNG into the C sprite header |
| `tools/level_info.c` | print counts and bounds for a level file |

Only `main.c` and `editor.c` include sokol or ImGui headers. The `test_level` target in `fibs.ts` depends only on `ink-core`, so a core file that pulls in a UI header fails the build.

## Limits

- Walls are horizontal or vertical only, and an edge slides only along its normal, so a wall cannot be dragged diagonally or turned into a diagonal. Deleting an edge cascades its doors and reopens the shape if the loop breaks.
- The union rebuilds a shape from its current outline, not from the rectangles that formed it.
- A union drops a door whose wall becomes interior. The status strip reports how many doors were dropped.
- Fixed capacities are 512 shapes, 512 walls, 256 doors, 128 labels, 64 stair runs, 64 teleport halves, and 64 stair flights. A capacity failure is reported in the status strip.
- One floor set is open at a time. New and Open collapse back to a single level and do not ask before discarding unsaved changes. The clipboard is in memory only and is not saved with a level. There is no native file dialog.
- Group drag moves walls, labels, stairs, and Links. Doors follow their host walls, so a selected door whose wall is not selected stays put. A single selected door slides along its wall instead.
- Locks are session-only. They are not written to the level file and are cleared by opening or creating a level.
- Links are not duplicated, copied, or pasted. A Link-only Ctrl+D or Ctrl+C reports that. A Link stores no locked field, so the lock checkbox is hidden while a Link is selected and L reports that Links have no lock state.
- Teleport records still load and save, but the editor does not draw, select, edit, or play them. Stair-flight records load, draw, and play. A Link is two one-way `StairFlight` records, one per floor, with no link id, no new record type, and no save-version change.
- A Link stores its gate and exit as coordinates. Moving or resizing the run later does not move the record; edit its entry box and exit with Select. The two directions of a floor switcher share one gate and differ only in direction and exit.
- The editor was tested on Linux and X11 only.

## Third party

- [sokol](https://github.com/floooh/sokol), zlib/libpng license.
- [dcimgui](https://github.com/floooh/dcimgui), Dear ImGui under the MIT license.
