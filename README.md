# Ink Ribbon Level Editor

A native 2D level editor for floor-plan style maps, written in C with sokol and
Dear ImGui. It has one look: white lines on a near-black canvas. Walls and stair
treads draw faint, doors draw white, and nothing is filled. The only colour is
the edit-only stairwell accents: landing labels and a Dracula-green floor-pair
badge. The only tools are Select, Line, Rectangle, Door, Stairs, and Label.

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

- Press 1 to 6 for Select, Line, Rectangle, Door, Stairs, and Label. After a drawing action the editor returns to Select. Hold Q while the action completes to keep the tool.
- The Stairs tool (5) builds a procedural 3D stairwell. Preset mode chooses From/To floors, `Straight` / `L-Turn` / `U-Switchback`, a climb direction, and a clockwise/counterclockwise turn side; one box drag generates every flight and intermediate landing. Chain mode drags one flight at a time, auto-detects its climb direction from the drag, and generates the connecting landings and the elevation split live; Enter commits, Backspace removes the last flight, and Esc cancels. The stairwell is stored once on the low floor's Level.
- A 3D stairwell draws crisp treads, side rails, `1.5F` / `2.5F` landing labels, and a `1F<->2F` badge. Select moves, locks, deletes, or resizes it from any connected floor; the inspector edits the floor pair, Flip Climb, Mirror Turn, each flight's direction/steps/elevation, each landing's elevation, and the fade/opacity controls.
- Press `V` (or choose **View -> 3D View**) to inspect a hardware Z-buffered 3D world. The same scene renders both views: a top-down orthographic projection aligned with every 2D editing handle in 2D mode, and a perspective orbit camera in 3D mode. Walls extrude into solid corridors and rooms with real doorway cutouts, white doors swing open as the player approaches, and stairwells render as stepped 3D flights with sloped rails and floating `1.5F` / `2.5F` landings. The complete RPD 1F–3F Claire A layout is wired as one walkable component per floor with all 10 MapGenie stair connections: Main Hall west/east grand stairs, West lower/upper, East lower/upper, Fire Escape, Boiler/Roof, Library, and Roof/Balcony. The player is a human-scale Dracula purple capsule. Left/right-drag orbits, middle-drag pans, the wheel zooms, `F` fits all floors, `R` resets the camera angle, and `[` / `]` change floor spacing; the HUD also exposes plane opacity and wall height. In 3D Play mode, hover any floor, landing, or sloped flight for a 3D route preview, then click to queue a waypoint or double-click to walk there.
- In edit mode the Up and Down arrow keys move between 1F, 2F, and 3F without changing the camera zoom. The order wraps: Up from 3F goes to 1F, and Down from 1F goes to 3F. In play mode the player's continuous `z` drives a two-floor cross-fade: the floor below fades out while the floor above fades in as the player climbs a stairwell.
- Drag a rectangle with the Rectangle tool. A rectangle that overlaps or shares an edge with a shape joins it. The outline is rebuilt as one closed loop, so a plus or L shaped room built from several rectangles has no interior lines and no doubled walls. A rectangle that only touches a corner starts a new shape, and a rectangle drawn fully inside another stays as a separate nested outline.
- Hover a wall with the Door tool. A white ghost shows the door at the panel width, centred on the point projected onto the wall and snapped along it. Click to place the door. Drag either end with Select to change its length.
- Drag a box with the Stairs tool in Preset mode, or a flight at a time in Chain mode. The generated flights, landings, elevation split, falloff, and faint/bright opacities are saved with the level. Drag any flight or landing edge with Select to resize that component. Legacy 2D stair records in other rooms still load, draw, and edit unchanged.
- Draw walls click by click with the Line tool. Every segment is horizontal or vertical and continues from the last click. Click the first point or press Enter to close the loop; a chain whose last segment returns to the first point also closes automatically. Esc keeps the chain open; with the Q lock on, it also keeps the Line tool active instead of returning to Select.
- Add text labels with the Label tool. The new label is selected with its inspector text field focused, so typing renames it. The panel sets the size for the next label and the inspector resizes and moves any label.
- Press M (or tick "Marquee next drag" in the Select panel), then drag anywhere to start a marquee, including from inside a closed shape. A drag on empty canvas still starts one without arming. The Select panel's **Mode** combo defaults to **Full**, which selects every wall and object the box touches as a whole; **Partial** instead marks the crossed wall sections for cutting. A wall on the box edge counts as touched, so a box over the whole map takes every line.
- Press Ctrl+A (or Edit > Select All) to select every wall, door, label, stair, and stairwell visible on the active floor as whole objects.
- Select, edit, duplicate, and delete the placed objects. Deleting a shape removes its walls and the doors hosted by them. Ctrl+D duplicates the selection one grid cell diagonally and keeps every setting, including door width/position and each stair's direction, steps, flip, falloff, and opacities; doors on duplicated walls come along. Stairwells are not duplicated or copied yet, and a stairwell-only Ctrl+D or Ctrl+C reports that.
- Lock the selected objects with L or the inspector checkbox. Locking a wall also locks the doors it hosts. Locked objects stay put while you select and edit other objects. Selecting a locked object and pressing L (or unticking the checkbox) unlocks it. A selection that contains any locked object cannot be moved, reshaped, deleted, duplicated, or edited.
- Click to select, shift-click to add, Ctrl-click to remove. Full marquee mode, the default, selects whole labels, stairs, stairwells, and doors plus the walls the box touches. Partial mode instead marks the crossed part of every wall for cutting. Delete cuts all the marked sections in one step and still removes the selected objects. Dragging a wall edge reshapes its shape, dragging a wall corner resizes the lines that meet there, and dragging labels, stairs, or stairwells moves them together.
- Snap to the grid and to nearby object points while placing, drawing, dragging, and reshaping. Press S for grid snapping and Shift+S for object snapping. The drawn grid follows the selected Grid size, so every line is a position objects can land on. The grid sizes are 4, 8, 16, and 32 world units, and the Snap checkbox turns grid snapping off. The Grid display section sets the grid opacity and colour; every grid line uses the same dim colour.
- Snap to nearby wall lines and endpoints with the Snap objects checkbox. Object and grid snapping are independent, and an object target wins on the axis it lands on. Drawing tools use the same chain on their first point and preview, so Line, Rectangle, Door, Stairs, and Label place where the preview shows.
- While a drawing tool or Select is active and either Snap or Snap objects is on, a small Dracula-purple (`#bd93f9`) dot marks the snapped point the tool will use. With both toggles off there is no dot and the cursor stays free.
- In edit mode, press **Place player** in the Player section, then click a walkable nav cell. You can also press P for play mode and click the map. At most one player exists. Once placed, each play-mode click queues a waypoint at that cell. Every waypoint draws as a numbered square in its own random Dracula palette colour, and the route leg ending at that waypoint takes the same colour. The route comes from A* over the 8-unit grid, then line-of-sight filtering and validated corner smoothing; the joints between waypoint legs get a small arc that stays within about two units of the waypoint, and every segment keeps the player radius clear of walls, so the curves cannot cut a corner or push through geometry. Doorway crossings are routed through each door's centre. The player sprite is 5.5 world units at the new 100% zoom and keeps the screen size it has at the maximum zoom while zooming out. **double-click** executes it through the waypoints in order, removing each marker as it is reached and ending on the last waypoint. Esc clears the queue.
- In play mode, switch to a floor that does not hold the player and click a walkable cell. The click appends a numbered waypoint there, just like a click on the player's floor. A click on a stairwell flight or landing resolves to that exact 3D point, so a waypoint can sit at `1.5F`. Further clicks append more waypoints; a single click reports `Target set on 1F; double-click to walk`. A double-click plans one 3D route through the queued points, switches the view to the player's floor, and walks there. The route uses every loaded stairwell as a 3D edge and the flat NavGrids on each floor, so it can mix floors and mid-stair points. The numbered waypoint stays on the target floor while the view follows the player through each cross-fade. The player stops at the exact target (cell centre or mid-stair point) and reports `Target reached`. When no route reaches the target, the editor reports `No cross-floor route to that target` and keeps the queued waypoint. A click on the player's floor returns to plain queued waypoints. Esc, leaving play mode, New, and Open clear the target and the route. Switching the viewed floor does not stop a cross-floor walk. The target and the route are Editor-only state and are not saved.
- While walking, the camera follows the player at the current zoom. C recentres on the player without changing zoom. Middle-drag pans immediately, with no catch-up animation, and mouse-wheel zoom stays immediate.
- Press N in edit mode to overlay the open nav cells in 50% Dracula cyan with cyan borders.
- Pan, zoom, fit the level, undo and redo, save, and load.
- Duplicate with Ctrl+D, copy with Ctrl+C, paste with Ctrl+V, and lock a selection with L. Copy and paste work across floors, so a room can move from 3F to 2F at the same world coordinates. Stairwells are excluded from duplicate and copy, and they have no lock state.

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
one draws that floor's walls, doors, stairs, labels, and stairwells as an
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

The player belongs to exactly one floor, and its continuous `z` picks the owner
(nearest whole floor). In the shipped files the marker sits on 3F; 1F and 2F
carry none until the player is placed on them. Placing the player on another
floor removes the old marker first, so the editor can never hold two players
across the loaded floors. Clicking a floor tab only changes the view: the marker
is drawn on the floor that owns it and is absent everywhere else. In play mode a
manual floor tab shows that floor cleanly for target placement; double-clicking
to walk or pressing `C` resumes the player's continuous cross-fade.

Legacy 2D stair treads stay ordinary walkable geometry. Floor-to-floor travel is
authored with procedural 3D stairwells, stored once on the low floor's `Level`.
Each stairwell holds 1 to 4 flights (a rect, climb direction, step count, and
`z_low -> z_high`) and one fewer intermediate landing (a rect and `z`). Floors
are whole numbers (`1F = 0.0`, `2F = 1.0`, `3F = 2.0`) and landings sit at the
halves between them, so the shipped top-right switchback lands at `1.5F` and
`2.5F`. The two shipped records are a `1F <-> 2F` U-switchback on
`re2-library-1f.lvl` and a `2F <-> 3F` U-switchback on `re2-library-2f.lvl`,
with flights at `x 312..328` and `x 328..344` and a landing at
`(312, -152)..(344, -128)`.

The player walks the 3D centerline of each flight and landing. Flat nav edges
connect the stairwell mouth points on each floor, and the unified Dijkstra
planner treats every loaded stairwell as a 3D edge between its low and high
mouths (or any mid-stair sub-range). The runtime advances by scaled 3D arc
length (`STAIRWELL_STORY_HEIGHT = 24`), so a sloped flight feels physically
weighted, and interpolates position and `z` together. Whenever the nearest
whole floor changes, the single player marker moves into the arriving floor's
document at the exact position and elevation: there is no tripwire gate, hold
flag, or position snap. Whole-floor milestones read `Stairs up to 2F` /
`Stairs down to 1F`; real half-landing crossings read `Mid-landing 1.5F` /
`Mid-landing 2.5F` (a single-flight straight stair reports `Climbing to 2F` /
`Descending to 1F`), and the final point reports `Target reached`.

Stairwells are stored as
`stairwell <low_floor> <high_floor> <preset> <fade> <min_a> <max_a> <flight_count>`
followed by eight fields per flight (`x0 y0 x1 y1 dir steps z0 z1`) and five per
landing (`x0 y0 x1 y1 z`). `preset` is 0 Straight, 1 L-Turn, 2 U-Switchback, and
3 Custom (chains). Legacy `stair_flight` and `teleport` records still load and
save in `ink-level 4` for backward compatibility. Legacy `stair_connector`
lines are accepted and skipped, so an old file opens cleanly.

Level files may carry navigation-only openings as a sixth door field:
`door 0 <wall> <t> <width> 1`. The reference has archways and open room passages
that are not white bars; they are stored so the 8-unit nav grid can pass through
them, but the editor does not draw or select them. Visible doors omit the field
or write `0`. Older files with five fields still load.

## Controls

| Input | Action |
| --- | --- |
| 1, 2, 3, 4, 5, 6 | Select, Line, Rectangle, Door, Stairs, Label. Select is the default |
| Up / Down | Next higher / next lower floor in edit mode, wrapping 3F to 1F and 1F to 3F |
| Q | Toggle keeping the active drawing tool after an action |
| Left click | Use the active tool |
| Drag a stairwell box | Preset mode: generate the chosen layout across the From/To floors |
| Drag a stairwell flight | Chain mode: append one flight; Enter commits, Backspace removes the last |
| Click a 3F / 2F / 1F tab | Switch floors in edit or play mode |
| N | Show or hide the navigable nav cells in edit mode |
| Shift plus left click | Add an object to the selection |
| Ctrl plus left click | Toggle an object in the selection |
| Drag a wall edge | Reshape the shape by sliding that edge and stretching its neighbours |
| Drag a wall corner | Resize the walls that meet at that corner |
| Drag a stair edge | Resize the legacy 2D stair footprint on the grid |
| Drag a stairwell flight or landing edge | Resize that component; the opposite edge stays fixed |
| Drag a selected stairwell | Move every flight and landing together |
| Drag on empty canvas | Marquee select; Full (default) selects whole walls and objects, Partial marks crossed wall sections. Shift adds to the selection |
| M | Arm the next marquee so it can start inside a closed shape |
| V | Toggle the 2D / 3D map view (Ctrl+V still pastes) |
| Drag in 3D view | Orbit the 3D camera; middle-drag pans, Shift+middle raises/lowers the focus floor |
| F / R in 3D view | Fit every floor / reset the 3D camera angle |
| [ / ] in 3D view | Decrease / increase the floor-plane spacing |
| P | Toggle play mode. On the player's floor a click queues waypoints and a double-click walks them; on another floor a click sets a cross-floor target and a double-click walks the 3D stairwell route |
| Space | In play mode, pause and resume the walk. The path, target, waypoints, and floor state stay, the whole remaining route is visible on every floor tab, continuing down the stairs instead of stopping at a floor-mouth blocker, and canvas clicks are ignored while paused |
| D | In play mode, toggle debug drawing of stairwell guides |
| C | Recentre the camera on the player at the current zoom |
| Esc | In play mode, stop the player and clear queued waypoints, the cross-floor target, and the route |
| Click another floor in play mode | Append a waypoint on that floor |
| Double-click another floor in play mode | Plan the 3D stairwell route and walk to the target |
| Ctrl+S | Save, including in play mode; it does not toggle Snap |
| Drag a section end | Resize a marked section along its wall |
| Middle drag, or Space plus left drag | Pan |
| Mouse wheel | Zoom around the cursor |
| Enter | Close a line chain, or finish a stairwell flight chain |
| Esc | Clear the selection, cancel a draft, or cancel a drag; drops a stairwell draft |
| Backspace | Remove the last wall in the current chain, or the last stairwell flight |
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

Selection is UI state and is never saved into a level. It is a bounded set per object kind plus a primary object. Shift-click adds an object, Ctrl-click toggles it, a box replaces or adds to the set, and Delete removes every selected object with one undo step. A box also marks the crossed part of each wall it passes over as a section, and Delete cuts every marked section in the same step. Dragging a wall edge reshapes its shape, and dragging a wall corner moves that corner and every shared vertex that must follow. Selected labels, stairs, and stairwells move as a group when dragged. A door stores its host wall id and a normalized position, so a door travels with its wall and cannot leave it. A door dragged alone still slides along its wall, and a door end still resizes it.

Snap applies to line points, rectangle corners, labels, stair boxes and edges, door centres, door resize spans, reshapes, and object drags. A group drag snaps from the primary object, so the relative spacing of the group stays intact. Snap is on by default. The grid sizes are 4, 8, 16, and 32 world units.

Ctrl+D duplicates every selected object with its full settings and copies doors hosted by duplicated walls. A door selected without its wall gets a copy of the host wall under it. Ctrl+C stores the selected shapes, doors, labels, and stairs in an Editor-owned clipboard that outlives floor switches. Stairwells stay out of the clipboard, and a stairwell-only selection reports that instead of copying nothing. Ctrl+V adds them to the active floor at the same world coordinates. A paste back into the source floor offsets one grid cell down-right. Pasted objects are unlocked and become the selection in one undo step. Locks live on the objects for the session: they are not saved with the level, but they survive selecting other objects. Locked objects remain selectable so they can be unlocked; any edit or delete involving a locked object is refused.

Snap objects is a second, independent toggle. While it is on, a dragged edge or corner also snaps to nearby wall lines and wall endpoints within 8 screen pixels. A rigid object drag checks every moving edge and wall endpoint on each axis, so a selection can land by its right or bottom side as well as its top or left. Object snapping wins on an axis and grid snapping fills the other. It is on by default.

Undo stores whole level snapshots. Each completed change writes one snapshot. A wall click, a drag, and a property edit each undo as their own step. The history keeps 64 levels.

## One look

The canvas is near-black. Every wall, stair tread, and selection helper is a line. Walls normally draw in neutral `#8b9097` at a fixed faint alpha. While the N nav-cell overlay is on, they switch to the image-pivot pink `#ff79c6` at double opacity and draw above the cyan cells. Doors are always white 3 px bars. Legacy stairs and 3D stairwell flights are neutral 3 px treads whose opacity follows the falloff and end opacities, with no footprint fill; stairwells add side rails, landing labels, and a floor-pair badge. Labels are light grey. The editor has no fill palette, no room colour, and no shape fill mode. Loading a level that still carries fill, room, or door colour columns succeeds: the fill and colour values are ignored and the room polygons are skipped. Saving writes the fill and door colour columns as 0 for older readers and writes no room records.

## Player and navigation

Play mode is a runtime view, not a drawing tool. The player is one optional
level record (`player x y heading [z]`), so a map holds at most one marker. `z` is the continuous elevation in floors. In edit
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
are drawn and walked over like any other open floor; a procedural stairwell changes the player's neighbour floor as it climbs. A*
uses 8-way movement and forbids corner cutting; every grid link must keep the player radius clear of the real wall spans. The raw cell chain is line-of-sight filtered, a diagonal shortcut whose midpoint lies in a stair run is rejected so the run is climbed along its axis, then every corner is rounded with its own quadratic arc chosen as wide as clearance allows. Waypoint-to-waypoint joints get a second, smaller arc capped so the path stays within a unit of the waypoint; it is clearance-checked like every other arc. Door crossings are centred by bending a window of the route toward the door axis before the crossing point is inserted, so the path passes through the centre without a local S-bend; a perpendicular approach/exit is used only when the crossing is still far off centre. Every final segment is validated, so the path cannot graze a wall or cut a corner. The player turns toward each next waypoint, with no turning-circle arc and no turning ring.

The camera follows the player while walking but only changes its centre: zoom is
never altered by play mode, recentring, or path starts. When the player starts
moving with the camera offset, or when `C` is pressed, the camera makes a smooth
pan to the player at the current zoom. Middle-drag and wheel zoom apply
immediately, with no catch-up animation; middle-drag disables follow until the
next move or `C`.

A cross-floor route is a separate plan held on the `Editor`: `cross_target`
stores the destination floor, position, and `z`, and `cross_route` tracks
whether a walk is active. The planner builds a nav grid for each loaded floor
and a unified 3D Dijkstra graph over `START`, `GOAL`, and every stairwell's low
and high mouth nodes. Flat-floor edges use `nav_cells_connected` plus
`nav_path_length`; stairwell edges follow the 3D centerline in either direction
(or any mid-stair sub-range) at cost `3D length + 8`. The path carries a
continuous `z` and a stairwell reference per point, so preview and runtime
interpolate elevation smoothly. When the nearest whole floor changes,
`sync_player_floor_owner` moves the marker into the arriving document at the
exact position and `z`; there is no gate crossing, hold flag, or position snap.

Between floors the canvas cross-fades the lower floor at `1 - frac` and the
upper floor at `frac`, with the active stairwell at full opacity on top. The
floor selector blends both tab highlights and shows a `1.5F` / `2.5F` elevation
pill. Route segments fade by `|segment_z - view_z|`, and a manual floor-tab click
in play mode shows that floor cleanly until the next walk or `C`.

The player graphic is authored in `assets/player.svg`, rasterised with Krita to
`assets/player.png`, and packed by `tools/gen_player_sprite.py` into
`src/player_sprite.h` so the editor needs no image decoder at runtime.

## Verification

```sh
./fibs test
tools/verify_stair_smooth.sh
tools/trace_stair_path.py <trace-log> forward
```

`./fibs test` builds `ink-core` and runs the headless checks, including the new
stairwell suite: preset and chain builders across all four climb directions and
both turn sides, flip/mirror, mid-stair point queries, stacked `1.5F` / `2.5F`
records, forward/reverse 3D sampling, and `ink-level 4` round-trips.

`tools/verify_stair_smooth.sh` builds the editor with zero warnings, then runs
seven walks on a temporary copy of the shipped levels: `1F -> 3F`, `3F -> 1F`,
`1F -> 1.5F` stop, mid-flight stop at `z = 0.25`, `1.5F -> 3F`, `1.5F -> 1F`,
and `2.5F -> 1F`. It checks zero 2D position jumps, zero elevation jumps, zero
heading snaps, and exact `(x, y, z)` target arrival. `tools/trace_stair_path.py`
reads a trace and additionally checks continuous monotonic `z`, cross-fade
weights that sum to one (both `0.5` at the mid-landings), and clockwise
U-loops forward / counterclockwise reverse with no opposite-direction kink.
`tools/verify_stair_path.sh` runs the two annotated loop walks through that
checker.

For a headless 3D-view smoke test, run the editor with `INK_START_3D=1 INK_REPRO_CROSS=forward INK_TRACE_PLAYER=1` on a temporary level copy: the whole walk renders through the stacked 3D planes and reaches `Target reached`.

Both scripts assume a 1280x800 window and the default panel widths, and each
uses its own Xvfb display. `tools/verify.sh` screenshots land in
`/tmp/ink-ribbon-six-*.png`. Do not commit them.

## Project layout

| Path | Owns |
| --- | --- |
| `fibs`, `fibs.ts` | fibs launcher and build graph |
| `src/nav.c`, `nav.h` | 8-unit nav grid, door-aware wall clearance, A* |
| `src/view3d.c`, `view3d.h` | pure 3D camera basis, projection, near-plane clipping, ray picking |
| `src/render3d.c`, `render3d.h` | sokol_gfx Z-buffered world renderer: walls, decks, doors, stairs, capsule |
| `src/player_sprite.h` | RGBA player sprite embedded from the Krita export |
| `assets/player.svg`, `assets/player.png` | player design and Krita raster export |
| `src/main.c` | sokol app lifecycle, font, frame order |
| `src/editor.c` | ImGui theme, panels, canvas, gestures, camera, modals |
| `src/level.c` | level document, shapes, rectangle union, edits, save, load, undo ring |
| `src/geom.c` | vectors, snapping, segment and polygon math |
| `tests/test_level.c` | headless checks for the core |
| `tools/verify.sh` | end-to-end X11 check with pixel and coordinate evidence |
| `tools/verify_stair_smooth.sh` | per-frame trace check for 3D stairwell walks: no 2D jump, no elevation jump, no heading snap |
| `tools/verify_stair_path.sh`, `tools/trace_stair_path.py` | per-frame check of the switchback loops, turn direction, continuous `z`, and cross-fade weights |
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
- Fixed capacities are 512 shapes, 512 walls, 256 doors, 128 labels, 64 legacy stair runs, 64 teleport halves, 64 stair flights, and 32 procedural stairwells. A capacity failure is reported in the status strip.
- One floor set is open at a time. New and Open collapse back to a single level and do not ask before discarding unsaved changes. The clipboard is in memory only and is not saved with a level. There is no native file dialog.
- Group drag moves walls, labels, stairs, and stairwells. Doors follow their host walls, so a selected door whose wall is not selected stays put. A single selected door slides along its wall instead.
- Locks are session-only. They are not written to the level file and are cleared by opening or creating a level.
- Stairwells are not duplicated, copied, or pasted. A stairwell-only Ctrl+D or Ctrl+C reports that. A stairwell stores a session-only locked flag like other objects.
- Teleport and legacy stair-flight records still load and save, but the editor does not draw, select, edit, or play them. Legacy `stair_connector` lines are skipped on load. Procedural stairwells are the only cross-floor authoring surface.
- A stairwell stores its flight and landing rects. Moving or resizing a flight later does not move the other flights or the landings; drag each component with Select or use the inspector.
- The editor was tested on Linux and X11 only.

## Third party

- [sokol](https://github.com/floooh/sokol), zlib/libpng license.
- [dcimgui](https://github.com/floooh/dcimgui), Dear ImGui under the MIT license.
