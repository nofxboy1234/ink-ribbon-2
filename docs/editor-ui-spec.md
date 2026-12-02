# Editor UI and interaction spec

This is the contract for `src/editor.c`, `src/editor.h`, and the editor hook in `src/main.c`. The level document and all mutations come from `src/level.h`; do not add another writer.

## Window layout

One sokol window titled `Ink Ribbon Level Editor`, near-black clear color. It
opens maximized to the display; 1280 by 800 remains the fallback initial size
before the X11 maximize request.

The frame builds a full-viewport ImGui layout:

- A main menu bar at the top: File, Edit, View, Help.
- A left tool panel, 190 px wide, from below the menu bar to the bottom. It shows the eight tool buttons, the Q lock row, then Grid, Snap, Show grid, and Snap objects, then only the active tool's settings, a Grid display section with opacity and colour, an Image onion section and a Floor onion section in edit mode, and a Player section at the bottom with Play mode, Remove player, and a recenter hint.
- A right inspector panel, 300 px wide, same vertical span.
- A canvas filling the middle. The canvas rect is stored in the editor so the mouse can be converted between screen and world.
- A one-line status strip overlaid at the bottom of the canvas. It shows the active tool hint, cursor world coordinates, zoom, the current snap size or `snap off`, and the latest action or error.

Panels use `ImGuiWindowFlags_NoTitleBar | NoResize | NoMove | NoCollapse | NoScrollbar`. Positions and sizes come from `igGetIO()->DisplaySize` and the menu bar height each frame.

## Visual language

One look. Near-black canvas `#040404`. Grid lines at the selected Grid size all share one dim colour, default `#333b45` at opacity 0.18; all lines match, with no brighter every-4 or every-16 lines. The grid gets coarser only when the fine lines would be closer than 4 screen pixels. The Grid display controls set the opacity from 0 to 1 and the colour.

Walls are neutral `#8b9097`, 2 screen pixels wide, at alpha 70 normally. While the N nav-cell overlay is on, every wall switches to the image-pivot pink `#ff79c6` at alpha 140 and is drawn above the cyan cells; with N off it returns to neutral. There is no bright wall state, no fill, and no room colour. Doors are always white `#f2f2f2` 3 px bars. Labels are `#e6e6e6`. Stair treads are `#c8ccd2` with a fade that starts at one end of the run and no footprint fill. Selection uses accent `#5aa0c8` with a 2 px outline or handles. Nothing in the editor paints a filled polygon.

Dark ImGui theme: window background `#101114`, panel `#16181c`, frame `#1d2025`, borders `#2a2e34`, text `#d9dadd`, accent `#4e7f9e`. Rounded corners 3 px. Sentence-case headings.

The embedded scalable ImGui default font at 15 px is fine. Do not depend on system font files.

## Snap indicator

While a drawing tool or Select is active in edit mode and either Snap or Snap objects is on, the tool previews the point it will use and draws a small filled Dracula-purple dot `#bd93f9` (3 px radius with a thin dark outline) there. Line uses the free-axis rule for a continuing chain; Rectangle, Stairs, Label, Flight, and Select use the full object-then-grid point; Door marks the projected wall centre. The dot is hidden in play mode, with image-transform mode active, and with both snap toggles off.

## Floors and onion skins

The canvas draws a vertical 3F / 2F / 1F selector at the right edge when more than one floor is loaded. In edit mode, each tab has an 18 px checkbox on its left, vertically centred on the tab. At most one box is checked. Checking a box stores that floor index and draws the floor's stairs, walls, doors, and labels under the active level; clicking the checked box unchecks it. The Floor onion section in the left panel shows which floor is under the current one and an opacity slider from 0.05 to 1.00, default 0.25. The camera pan and zoom persist when tabs switch the active floor.

The Image onion section is independent of the floor tabs. It offers **Load image...** until an image is loaded, then **Show image**, an opacity slider from 0.05 to 1.00 default 0.35, **Transform**, **Reset**, a **Move** X/Y drag control, a **Scale** slider from 0.05 to 20.00, the file name and pixel size, **Replace image...**, and **Clear image**. The modal accepts a typed path and offers a native **Browse...** picker when zenity is available; dropping an image file on the window loads it too. PNG, JPEG, BMP, TGA, GIF, PSD, and HDR are accepted. The image is fitted inside the active floor's bounds with its aspect ratio preserved when it is loaded; that fitted rectangle is frozen for the session, so drawing or editing does not move the skin. The Move offset then shifts it and Scale scales it about its centre. Reset returns it to the frozen fit position at scale 1. With Transform checked, a canvas left-drag moves the image, dragging one of the four corner handles scales it uniformly around the pink pivot crosshair, and the wheel scales it around that pivot instead of moving the camera or using the active tool. The pivot defaults to the image centre and moves with the image while it is default; Ctrl-left-drag detaches it to any point on the canvas, after which it stays fixed in world space. The pivot is hidden when Transform is off. The image is drawn below the floor skin, so one image onion and one floor onion can show together. Both onion layers and their controls are hidden in play mode. The active floor's `Level.onion` stores the image path, show flag, opacity, offset, scale, frozen fit, checked floor index, and floor opacity. Saving writes the optional `onion_image` and `onion_floor` records; loading or switching back to the floor restores them.

## Frame rate

The current frame rate draws in green at the top right of the canvas, inset 10 px from the right edge and 6 px from the top, so it never collides with the status strip. It reads `ImGuiIO::Framerate` each frame.

## Canvas transform and navigation

The camera stores a world-space center and a zoom in screen pixels per world unit. World y grows down. `screen_to_world` and `world_to_screen` are the only transforms.

ImGui clears the pointer position to `-FLT_MAX` when the window loses focus. Never feed that value into `screen_to_world` or into a preview. Check `mouse_available` first, draw no preview without a pointer, and release any drag at its last applied position.

- Mouse wheel zooms around the cursor, clamped 0.15 to 6. Zoom is immediate, with no catch-up animation.
- In play mode the camera follows the player while walking, changing only the centre and never the zoom. When a path starts with the camera offset, or when `C` is pressed, the camera smoothly pans to the player at the current zoom. Middle-drag pans immediately, cancels the pan, sets follow off, and has no catch-up animation. Wheel zoom is immediate and does not start a pan.
- Middle-drag pans. Space plus left-drag pans.
- `F` or View > Fit frames the level bounds with margin. If the level is empty, center 0,0 at zoom 1.
- On startup, load `levels/re2-library.lvl` if it exists, then fit.

## Tools, keys, and auto-select

Exactly eight tools, in this order and on these keys:

1. Select
2. Line
3. Rectangle
4. Door
5. Stairs
6. Label
7. Teleport
8. Flight

Select is the default. The tool is the only owner of which gesture a press starts, so there is no second mode flag.

After one drawing action the editor switches to Select unless the Q lock is on when the action completes. A drawing action is one completed rectangle drag, one closed line chain, one placed door, one placed stair, one placed label, one complete teleport pair, or one completed stair flight. The Flight box drag is not an action; the landing cross click is. A green teleport half is a committed change that keeps the Teleport tool ready for its purple match. An open line chain does not switch. The switch keeps the action's status message. A small `Q lock: tool stays` row in the left panel lights while the lock is on. The row is always present so the panel does not jump. Typing Q into a label field is not a lock.

Switching tools ends any open chain without committing it. A drag that was live restores the last committed snapshot.

## Line

Click sets points. Each click appends an orthogonal segment that continues from the last click.

- The first click starts a chain at the grid-snapped point.
- Each later click uses `snap_ortho(chain_last, cursor_world, grid)` so a segment is horizontal when `|dx| > |dy|`, vertical otherwise, and the free coordinate snaps to the grid.
- The first click creates a shape with `level_add_shape`. Every later click calls `level_add_wall_to_shape`. If the new wall completes one connected loop back to the start, the shape is closed and the chain ends automatically.
- Clicking within 12 screen pixels of the first point closes the chain: add the final wall back to the first point, call `level_close_shape`, end the chain, and hand the tool back to Select. A close needs at least four walls; report that when it fails.
- `Enter` also closes the chain when it has at least three points. `Esc` ends it open, keeping only the walls already added. With the Q lock on, `Esc` also keeps the Line tool active instead of handing back to Select.
- `Backspace` removes the last wall added in the current chain and moves the chain tip back. That is a live document mutation; commit history after it.
- A plain drag does nothing. There is no Shift marquee.
- Show a preview segment from the last point to the constrained cursor, the first-point marker with a `close` highlight when near, and small vertex dots.
- Chain points are bounded by the wall pool and the shape pool; a failed add reports why in the status strip.

## Rectangle

Drag an axis-aligned rectangle. Both corners use the drawing snap chain on press, during the drag, and on release: Snap objects can land them on nearby wall lines and endpoints, and Snap puts the free axes on the grid. With neither toggle on the corners stay free. With Snap on a drag under one grid cell on either axis is rejected; with Snap off the minimum is `RECT_MIN_SIZE`.

On release the rectangle tries to join a closed shape. Candidate shapes are examined from newest to oldest, and only shapes whose bounds overlap the rectangle are tried. `level_union_rect` returns:

- `LEVEL_UNION_OK` when the rectangle shares an edge or an area with the shape. The shape's walls are replaced by the union loop, the shape id stays, and the action commits as `Rectangle joined`. Doors on walls that survive are re-hosted at the same world centre. Doors on walls that become interior are dropped and the count is reported.
- `LEVEL_UNION_DISJOINT` when the rectangle only touches a corner or does not touch the shape. The editor tries the next shape, then creates a new closed four-wall shape with `level_add_rect_shape` and commits `Rectangle added`.

The union is the shape's own geometry, not a stored rectangle list. It survives save and load as ordinary walls.

The rectangle preview and the stair preview draw an accent outline. The empty look never fills them.

## Door

The Door tool uses the wall under the pointer. The search radius is 22 screen pixels converted to world units. The projected point gives the centre parameter. With Snap on, the parameter snaps along the wall only, so the ghost stays on the wall line.

A ghost bar draws at the panel door width, centred on the snapped point and clamped so it stays on the wall. It shows the door a click will place. Click places a white door with `level_add_door`, selects it, and commits `Door added`. The tool then returns to Select unless the Q lock is on. Clicking away from every wall reports `Hover a wall to place a door` and does not complete an action.

There is no marquee door workflow and no door colour menu. The inspector slides the door along its wall and changes its width. Dragging either end with Select resizes it.

## Stairs

Drag a rectangle. Both corners use the same drawing snap chain as the Rectangle tool, including Snap objects. The release needs at least one grid cell on each axis, or `STAIR_MIN_SIZE` when Snap is off. The panel's falloff and faint/bright opacity sliders are copied to the new stair.

The stair takes the panel's direction and step count and the panel's Flip flag. Flip sets which end of the run the tread fade starts from. The stair is selected, the action commits `Stairs added`, and the tool returns to Select unless the Q lock is on.

Treads draw as 3 px neutral lines. The falloff shapes the way opacity travels from the faint end to the bright end, and the two opacity sliders set those end values. Flip chooses which end of the run is the faint one. There is no footprint fill. Dragging a stair edge with Select resizes the footprint. The inspector changes direction, steps, Flip, falloff, and both opacities for the selected stair, and each change commits.

There is no marquee stairs workflow.

## Label

Click places a label at the snapped point with the left panel's label size, selects it, and focuses the inspector text field so typing immediately renames it. `Enter` commits the text. The inspector also edits size and position. The tool returns to Select unless the Q lock is on, and the label stays selected.

## Select

Click hit-tests in this order: door, label, teleport, flight, stairs, wall, closed shape interior. Tolerance is 7 screen pixels for walls and doors. Labels use their measured text rect. Stairs use `level_stairs_rect`. Flights use the entry box inflated by the tolerance and the exit cross.

A wall hit selects that edge. Clicking inside a closed shape selects all of its edges. Dragging a selected wall starts a reshape: a horizontal wall slides in y, a vertical one in x, the drag snaps to the grid, and `level_slide_edges` carries every coincident endpoint so connected lines stretch and opposite lines stay. The gesture commits one snapshot on release and restores the previous snapshot on Esc.

Selection is a bounded set per object kind plus a primary reference. Walls are selected as individual edges. The set is never serialized.

- A selection can be locked with `L` or the inspector's Lock selection checkbox. Locking a wall also locks the doors hosted by that wall. Locks live on the selected objects for the session, so other objects can still be selected and edited. Locked objects remain selectable so they can be unlocked. A selection containing any locked object refuses canvas drags, `Delete`, `Ctrl+D`, and inspector edits; the lock checkbox stays enabled. Locks are not saved with the level.
- Locked walls are skipped by partial marquee section marking and section cutting. A full marquee still selects them as whole objects, because locked objects remain selectable so they can be unlocked.
- Plain click on an unselected object replaces the selection. Plain click on a selected object inside a multi-selection keeps the group and makes that object primary.
- Shift-click adds the hit object and never removes one. Ctrl-click toggles it in or out.
- A plain press within 7 screen pixels of a wall endpoint starts a corner drag. The level moves the shared vertex and every vertex that must follow, so attached walls stay orthogonal and the outline stays connected. Snap puts the corner on the grid; Snap objects instead aligns it to nearby wall lines and endpoints within 8 screen pixels. Select draws hollow squares at wall endpoints as handles.
- Press `Ctrl+A` or choose Edit > Select All to select every wall, door, label, stair, and teleport on the active floor as whole objects.
- Press `M` or tick **Marquee next drag** to arm one marquee. The next Select drag starts a marquee even when the press lands inside a closed shape, allowing a box over a nested inner room without moving the outer shape. The arm clears when the marquee starts. A drag on empty canvas still starts a marquee without arming.
- Plain press on empty canvas clears the selection and the marked sections, then starts a marquee. Shift-press on empty canvas starts an additive marquee. Travel under 4 screen pixels is a click.
- On marquee release, select whole non-wall objects inside the rectangle. Doors use segment intersection; labels, stairs, teleports, and flights use rect overlap. In **Full** mode (the default) every wall the box touches is selected as a whole object and no sections are marked; in **Partial** mode walls are never selected whole; the crossed part of every wall is marked as a section, clipped in wall parameters to the snapped box. A wall lying exactly on a box edge counts as inside, so a box drawn across the whole map picks up the outer walls too. The Select panel's **Mode** combo chooses Full or Partial.
- Dragging a selected edge slides that edge, and every other selected edge, along its own normal. A corner shared by two selected edges takes both axes.
- Dragging when the selection mixes kinds, or when the selected edges are exactly all the edges of one shape, moves everything rigidly: walls via `level_move_walls`, labels and stairs by their own move calls, teleports by `level_set_teleport_rect`, flights by `level_move_stair_flight`, and doors follow their host wall. Object snapping checks every moving wall endpoint and label or stair box edge on each axis, so the nearest side wins; grid snapping still measures the primary anchor.
- A release without movement collapses a multi-selection to the pressed object.
- There is no right-click menu. Right-click does nothing.
- `Ctrl+D` duplicates the selection one grid cell diagonally. Wall shapes keep their closed flag, labels keep text and size, stairs keep every setting (direction, steps, flip, falloff, and both opacities), teleport halves keep their role and a shared fresh link, and doors are re-hosted on the duplicated wall with the same position and width. Flights are not duplicated or copied yet; a flight-only selection with Ctrl+D or Ctrl+C reports that instead of copying nothing. A selected door whose wall was not duplicated gets a duplicated open wall to sit on.
- `Delete` or Edit > Delete removes every selected object in one history snapshot. Deleting a wall cascades its doors.
- The marked sections are a `Span` list of wall id plus two ordered parameters, canonical per wall: intervals merge when they overlap and are cut from the far end back. Each section draws over its wall at double width in the accent colour with a square at each end.
- `Delete` cuts every marked section through `level_cut_wall_span` in one history snapshot and reports the section and door counts. A selected door, label, or stair still deletes in the same press. Whole selected walls delete only when no section is marked.
- A press elsewhere or a tool switch clears the marked sections. `Esc` clears them first, then the selection, cancels a draft, or restores a live drag.

## Inspector

Show properties for the selected object, all edits through `level.*` and committed once on `igIsItemDeactivatedAfterEdit`:

- Wall: shape id, closed state, wall count, edge index, Delete.
- Door: wall id, position slider over the host t range, width slider from `DOOR_MIN_WIDTH` to host length, Delete.
- Label: single-line text input, size slider 8 to 48, position, Delete.
- Stairs: direction buttons, step count slider `STAIR_MIN_STEPS` to `STAIR_MAX_STEPS`, Flip checkbox, falloff combo, faint and bright opacity sliders, size, position, Delete.
- Stair flight: record number, Transition combo, Direction combo, entry position and size, exit position, floor pair, a note that the player must reach the cyan box moving in the arrow direction, and Delete. A record matching no preset shows `Custom`.

Above the object properties, show a Lock selection checkbox when anything is selected and no flight is selected. It is checked when every selected object is locked; ticking it locks all selected objects and unticking unlocks them. A flight has no locked field, so the checkbox is hidden whenever the selection contains a flight. If any selected object is locked, the properties and Delete are disabled; the checkbox stays enabled so the selection can be unlocked. When exactly one object is selected, show its properties. When more than one is selected, show the total, per-kind counts, a short hint, and Delete. When nothing is selected, show level counts and a short controls list.

## Player and play mode

At most one player record exists. The Player section at the bottom of the left panel has a Play mode checkbox (also `P`), a Place player button when no player exists, and a Remove player button once one does. On entering play mode the nav grid is rebuilt and the selection and marked sections are cleared.

- In edit mode, Place player arms a click on a walkable nav cell and places the player at that cell's centre, without entering play mode. Esc cancels the armed placement. The same placement happens on the first play-mode click when no player exists.
- With a player, a play-mode click appends a waypoint at that cell. Up to 32 waypoints can be queued; duplicate consecutive cells are ignored and an unreachable waypoint is rejected. Each waypoint is a numbered square in a random Dracula palette colour (#bd93f9, #8be9fd, #50fa7b, #ffb86c, #ff79c6, #f1fa8c, #ff5555, or #6272a4). The planned route leg ending at that waypoint is drawn in the same colour; the hover-target tail after the last waypoint stays green.
- A double-click on a walkable cell appends that cell if needed and executes the queued route through all waypoints in order, ending at the final cell centre. The queue stays visible during the walk and each marker is removed once the player passes within 1.2 units of it. Changing the viewed floor does not interrupt the walk; the player keeps moving on the floor that owns it. Esc clears the queue and stops the player.
- The nav grid is 8 world units per cell. In edit mode, N toggles an overlay of every open cell filled with 50% Dracula cyan (#8be9fd) and bordered in cyan. Editing invalidates and rebuilds that preview. A cell clears the walls by the player radius, then walking space is decided from connectivity. When a player exists, `nav_build` floods from the player's cell through clear, connected cells, so a hybrid room assembled from several open Line and Rectangle shapes is walkable without any one shape being closed. When no player exists, cells inside a closed shape or geometric wall loop are open, and so are clear cells the exterior flood cannot reach; that enclosed-region pass lets the first placement go inside a hybrid room assembled from several open shapes. Door openings are removed from every collinear wall record, so doors are passable. Stair treads are not walls; the two long side rails remain solid while the short ends stay open for climbing.
- Hovering in play mode draws the nav cell as a green-bordered square when walkable, and a muted red border when blocked. It also draws the planned route from the player through any queued waypoints to that cell. After executing, the remaining route is drawn in green while the player walks. The same green hover cell appears while `Place player` is armed in edit mode.
- A* uses 8-way movement and forbids diagonal corner cutting; each grid link must also keep the player radius clear of the wall spans. The raw cell chain is line-of-sight filtered, then each corner is rounded with its own adaptive quadratic arc, trying the widest arc that keeps every sampled segment clear. Door crossings are centred by warping a window of the filtered route toward the door axis, then inserting the exact centre point; this spreads the lane change over many segments instead of making a local S-bend. A perpendicular approach/exit fallback is used only if the crossing is still far off centre. Every final segment must clear every solid wall by the player radius. Preview and execution use the same smoothed route.
- The player turns toward each next waypoint as it moves. There is no turning-circle arc.
- `C` recentres on the player at the current zoom. `Esc` stops the player. `P` returns to editing. The player position and heading are saved in the level.

## Teleport

The Teleport tool draws linked travel rectangles. The first drag places a green half (`#50fa7b`) and sets a pending link, then keeps the tool active. A ghost of the same width and height follows the pointer; click on the same or another floor to place the purple half (`#bd93f9`) with the same link and size. The pair completes and the tool returns to Select unless Q is locked. `Esc` or the panel's Cancel pair button drops a pending green half. A full marquee, Delete, drag, Ctrl+D, copy, and paste all understand teleport halves.

Teleport rectangles draw only in edit mode, including their colour on the floor onion. They never draw in play mode unless D toggles debug drawing. Entering either half transfers the player’s offset and heading from the source centre to the target centre, so the remaining walk continues. Offset halves start the same smooth camera pan as C; overlaid halves produce a zero delta and leave the camera still. Each half shows its shared pair number in its border colour at its centre. If the halves are on different floors, the single player marker moves to the destination floor and the floor selector follows. A hold flag ignores teleports until the player leaves the destination rectangle, so overlapping halves cannot ping-pong.

## Flight

The Flight tool authors one `StairFlight` record on the active floor. The floor owns the record's start state, so the panel offers only the transitions that floor allows:

1. Floor to upper half landing: `(F,0) -> (F,1)`.
2. Upper half landing to next floor: `(F,1) -> (F+1,0)`.
3. Floor to lower half landing: `(F,0) -> (F-1,1)`.
4. Upper half landing to this floor: `(F,1) -> (F,0)`.

On 1F the third transition is not offered. On 3F only the third is offered, because the upper half landing above 3F does not exist. The Direction combo chooses the required travel direction through the handoff box, north, east, south, or west, independent of the run orientation.

Placement is two steps. Drag the handoff box with the same snap chain as the other shape tools. With Snap on the minimum is `max(STAIR_FLIGHT_MIN_SIZE, grid_size)`; with Snap off it is `STAIR_FLIGHT_MIN_SIZE`. Turn both snap toggles off to match a handoff box that is not on the grid or on a wall point. The box drag does not change the level and does not commit. On release the box stays as a draft and the status reads `Handoff box set; click the landing cross`. The next canvas click sets the exit with the snap chain and calls `level_add_stair_flight` once with the chosen floor pair, direction, box, and exit. It selects the new record, commits `Stair flight added`, and returns to Select unless the Q lock is on.

The draft drops on `Esc`, a tool switch, a floor switch, entering play mode, or opening another level. While the draft is active the panel shows `Handoff box set; click the landing cross`. The draft entry box draws in cyan `#8be9fd` and the exit cross follows the snapped pointer in orange `#ffb86c`. Saved records keep drawing through the stair-flight guide renderer.

The panel's Transition combo lists only the valid transitions for the active floor and defaults to the first valid one. A floor change clamps a stored choice that the new floor does not allow. The panel notes that the flight is saved on the floor that owns its start state. With one floor open the tool still writes a record; play mode needs the full floor set.

Select hit-tests flights before stairs. A press inside the entry box, inflated by the hit tolerance, or within the hit tolerance of the landing cross selects the flight. A drag moves entry and exit by the same step through `level_move_stair_flight`; entry box edges join the move snap candidates. Dragging an entry corner handle resizes both axes with the opposite corner fixed and the creation minimum, then commits `Stair flight resized`. Dragging the landing cross moves only the exit through the snap chain and commits `Landing cross moved`.

The inspector shows the record number, a Transition combo, a Direction combo, the entry position and size, the exit position, the floor pair, and Delete. Each combo change calls `level_set_stair_flight` and commits. A record whose floor states match none of the four presets shows `Custom` and does not crash; choosing a preset converts it. The selected flight draws an accent outline around the entry box and an accent cross at the exit over the cyan guide. Delete, Ctrl+A, a full marquee, and group moves include flights.

A `StairFlight` stores no locked field, so the lock checkbox is hidden while a flight is selected and `L` reports that flights have no lock state. Duplicate, copy, paste, and the clipboard ignore flights. A flight-only selection with Ctrl+D or Ctrl+C reports that flights are not duplicated or copied yet instead of copying nothing.

## Stair flights

A stair flight is an authored directed segment of a switchback stairwell, written by the Flight tool and stored in the level file. The editor draws each flight's handoff box at the landing end in cyan (`#8be9fd`) with a travel arrow, a `2F>M` style from/to label, where `M` is the half landing, and an orange (`#ffb86c`) cross at the landing reference. The guides draw in edit mode, on the floor onion, and in play mode while D debug drawing is on.

The top-right stairwell uses two flights per floor gap. A flight hands off only while the player's `player_floor` and half-landing flag match its `from` state; the player must also reach the landing-end handoff box while moving along the flight's arrow. Click the cyan box or the landing just beyond it to queue that handoff. Click-to-walk first routes to the far end of the same run, so it cannot loop around the shared south end and take the other flight; when landing windows overlap, the nearest run wins. Clicking the middle of a run only walks onto the treads. The player can walk onto, stop on, or walk back along any tread before that; the handoff keeps their exact world position, so nothing is pushed across the run. Crossing the first flight reaches the half landing, where the second flight continues to the next floor. The return trip uses the opposite flights. An arrival lock remains set until the player steps clear of every handoff box, so a landing trigger cannot fire the opposite flight immediately. Other stair runs remain ordinary walkable geometry.

## Tool options in the left panel

Below the eight tool buttons and the Q lock row:

- Grid size: combo 4, 8, 16, 32; default 8. A Snap toggle, default on. A Show grid toggle, default on. A Snap objects toggle, default on. The Grid display section has an opacity slider (0 to 1, default 0.18) and a colour picker (default `#333b45`).
- Select: a **Marquee next drag** checkbox (same as pressing M), a **Mode** combo with Full (default) and Partial, and a hint that a wall corner drags to resize.
- Line: a hint.
- Rectangle: a hint that overlapping rectangles union, while a rectangle fully inside another stays separate.
- Door: a hint and a door width slider from `DOOR_MIN_WIDTH` to 200, default 10. New doors are 3 px thick.
- Stairs: direction buttons, a steps slider, a Flip checkbox, a falloff combo (Linear, Ease in, Ease out, Smooth), faint and bright opacity sliders, and a hint. New runs default to Vertical, 10 steps, Smooth falloff, 0.00 min opacity, 0.68 max opacity, and Flip off.
- Label: a size slider from 8 to 48.
- Teleport: the pending pair number and a Cancel pair button while a green half waits for its match; otherwise a note that the next drag places green.
- Flight: a Transition combo with only the valid transitions for the active floor, a Direction combo with North, East, South, and West, the draft status while a box waits, a hint for the two steps, and a note that the flight is saved on the floor that owns its start state.

There is no Fill palette.

## File menu and persistence

- New: `level_init`, `history_reset`, clear selection, fit, path `levels/untitled.lvl`.
- Open: modal with a path input plus a small clickable list of `levels/*.lvl`. On load success, history_reset, clear selection, fit. On failure, show the error in the status strip and keep the current level.
- The save format is `ink-level 4`. A level may carry one `player x y heading` record and any number of `stair_flight` records. The shape record keeps its fill column but writes 0, and the door record keeps its colour column but writes 0. A loaded fill or door colour is ignored. Room records from version 1 to 3 are read and skipped. Stair records keep the optional trailing fade-end flag, falloff, and faint/bright opacities; omitted values load with the linear 0.18/0.68 defaults. Version 3 files still load; `stair_flight` records require version 4.
- Save writes to the current path. Save As opens a path modal with the current path prefilled and lists `levels/*.lvl`. Report success or the error in the status strip.
- `Ctrl+S` saves, including in play mode, and never toggles Snap. `Ctrl+Shift+S` opens Save As, `Ctrl+O` opens the Open modal.
- `Ctrl+Z` undo, `Ctrl+Shift+Z` or `Ctrl+Y` redo, disabled while a drag is active.

Use `igInputText` with a stable `char` buffer in the editor. Do not use native file dialogs.

## Undo

`History` stores whole-level snapshots. The UI commits after each completed mutation: add wall, close chain, add or join a rectangle, place a door, add a label, add stairs, place a teleport half, delete, and a finished drag or inspector edit. Do not commit every mouse move. Undo/redo records the seven pool counts. If any count changed, the selection clears. If counts are equal, it prunes invalid references.

## Keyboard summary

1 to 8 tools, Up/Down changes floors in edit mode and wraps 3F to 1F and 1F to 3F, `Q` toggles the lock that keeps the drawing tool (and keeps the Line tool through `Esc`), `L` lock/unlock the selection, `M` arm the next marquee, `P` play mode, `D` toggle teleport and stair-flight debug drawing in play mode, `C` recentre the player, `N` toggle the nav-cell overlay in edit mode, `Ctrl+A` select all, `Ctrl+D` duplicate, `Delete` cut the marked sections and delete selected objects, `Shift` plus click add to selection, `Ctrl` plus click toggle, drag a box on empty canvas to marquee (Full selects whole walls and objects; Partial marks sections), drag a wall corner or edge to resize, `Esc` cancel/deselect, `Enter` close, `Backspace` undo last chain wall, `F` fit, `G` toggle grid, `S` toggle grid snapping, `Shift+S` toggle object snapping, `Ctrl+Z/Y` undo/redo, `Ctrl+S/O` save/open, `H` help.

## Acceptance checks

The UI owner must verify these on the real X11 window and report the commands and screenshots:

1. `./fibs build` builds with no warnings from `src/`.
2. Load a legacy level with fills, a room polygon, and a coloured door. Screenshot shows faint walls, a white door, and a black interior. Save it and confirm fill 0, door colour 0, and no room record.
3. Press 1 to 8 and confirm one tool button lights per key and key 9 changes nothing.
4. Draw two overlapping rectangles. The saved level has one shape with exactly the boundary walls, no interior lines, and the union area.
5. Reload that saved level and compare every wall record.
6. Hover a wall with the Door tool and confirm the ghost. Click and confirm a white door at the panel width and projected point. Confirm the next click does not add a door.
7. Hold Q while placing a door and confirm the tool stays for the next click.
8. Drag a stair with Flip set and confirm the saved flag. Toggle Flip in the inspector and confirm the saved flag changes.
9. Lose focus during a line draft and confirm the editor redraws afterwards.
10. Drag a box from above the top wall of a rectangle to below it and confirm the accent highlight on the crossed part. Press Delete and save. The level has five walls with a gap where the box crossed. A door inside the gap is gone and a door outside keeps its saved world centre. Drag a rectangle corner and confirm both walls at that corner share the new endpoint and every saved wall is still horizontal or vertical.
11. Draw a green teleport on one floor, switch floors with the Up/Down keys, and draw the purple match. Save and confirm both files carry the same link with opposite roles. Enter play mode inside one half and confirm the player and the single player marker move to the other half.
12. Walk up the top-right stairwell's northbound flight on 1F. Confirm the player can stop on the middle treads without changing floors, then continue to the landing-end handoff and reach the half landing. Walk south down the adjoining flight to the next landing-end box and confirm the player arrives on 2F at the same position. Repeat on 2F to reach 3F, then walk the reverse flights back to 1F.
13. On the 2F floor, choose Full mode and drag a box across every object. The inspector reports every wall, door, label, stair, and stair flight selected. Press Ctrl+A and confirm the same total. A Partial box drawn from the level bounds marks every wall and selects every non-wall object. Press Shift+S and confirm the Snap objects checkbox toggles with the status line.
14. Press 8, drag a handoff box, and click the landing cross. Save, reload, and confirm one `stair_flight` record with the chosen floor pair, direction, box, and exit. Change the inspector Transition and Direction and confirm the saved record changes.

Screenshots go to `/tmp/ink-ribbon-six-*.png`. Do not commit them.
