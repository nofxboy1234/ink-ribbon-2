# Editor UI and interaction spec

This is the contract for `src/editor.c`, `src/editor.h`, and the editor hook in `src/main.c`. The level document and all mutations come from `src/level.h`; do not add another writer.

## Window layout

One sokol window titled `Ink Ribbon Level Editor`, near-black clear color. It
opens maximized to the display; 1280 by 800 remains the fallback initial size
before the X11 maximize request.

The frame builds a full-viewport ImGui layout:

- A main menu bar at the top: File, Edit, View, Help.
- A left tool panel, 190 px wide, from below the menu bar to the bottom. It shows the seven tool buttons, the Q lock row, then Grid, Snap, Show grid, and Snap objects, then only the active tool's settings, a Grid display section with opacity and colour, an Image onion section and a Floor onion section in edit mode, and a Player section at the bottom with Play mode, Remove player, and a recenter hint.
- A right inspector panel, 300 px wide, same vertical span.
- A canvas filling the middle. The canvas rect is stored in the editor so the mouse can be converted between screen and world.
- A one-line status strip overlaid at the bottom of the canvas. It shows the active tool hint, cursor world coordinates, zoom, the current snap size or `snap off`, and the latest action or error.

Panels use `ImGuiWindowFlags_NoTitleBar | NoResize | NoMove | NoCollapse | NoScrollbar`. Positions and sizes come from `igGetIO()->DisplaySize` and the menu bar height each frame.

## Visual language

One look. Near-black canvas `#040404`. Grid lines at the selected Grid size all share one dim colour, default `#333b45` at opacity 0.18; all lines match, with no brighter every-4 or every-16 lines. The grid gets coarser only when the fine lines would be closer than 4 screen pixels. The Grid display controls set the opacity from 0 to 1 and the colour.

Walls are neutral `#8b9097`, 2 screen pixels wide, at alpha 70 normally. While the N nav-cell overlay is on, every wall switches to the image-pivot pink `#ff79c6` at alpha 140 and is drawn above the cyan cells; with N off it returns to neutral. There is no bright wall state, no fill, and no room colour. Doors are always white `#f2f2f2` 3 px bars. Labels are `#e6e6e6`. Stair treads are `#c8ccd2` with a fade that starts at one end of the run and no footprint fill. Placed Links draw as a single dimmed Dracula-green `#50fa7b` line across the gate, with arrows on the approach side that point in the record direction at the line, and a `1F->2F` label at each arrow tail. The Link tool's pending draft and hover stay cyan `#8be9fd` boxes with a diamond. Selecting a Link by its label draws its line, arrows, and label in the selection blue `#5aa0c8`; no box handles or landing square are drawn, and no arrival crosses are drawn. Selection uses accent `#5aa0c8` with a 2 px outline or handles. Nothing in the editor paints a filled polygon.

Dark ImGui theme: window background `#101114`, panel `#16181c`, frame `#1d2025`, borders `#2a2e34`, text `#d9dadd`, accent `#4e7f9e`. Rounded corners 3 px. Sentence-case headings.

The embedded scalable ImGui default font at 15 px is fine. Do not depend on system font files.

## Snap indicator

While a drawing tool or Select is active in edit mode and either Snap or Snap objects is on, the tool previews the point it will use and draws a small filled Dracula-purple dot `#bd93f9` (3 px radius with a thin dark outline) there. Line uses the free-axis rule for a continuing chain; Rectangle, Stairs, Label, and Select use the full object-then-grid point; Door marks the projected wall centre. The dot is hidden in play mode, with image-transform mode active, and with both snap toggles off. The Link tool is the exception. It ignores the grid, so its dot sits on the run end under the pointer instead of the raw cursor, and it shows even with both toggles off. When no run end answers the pointer, the Link tool draws no dot.

## Floors and onion skins

The canvas draws a vertical 3F / 2F / 1F selector at the right edge when more than one floor is loaded. In edit mode, each tab has an 18 px checkbox on its left, vertically centred on the tab. At most one box is checked. Checking a box stores that floor index and draws the floor's stairs, walls, doors, labels, and green Link gate lines under the active level; clicking the checked box unchecks it. The Floor onion section in the left panel shows which floor is under the current one and an opacity slider from 0.05 to 1.00, default 0.25. The camera pan and zoom persist when tabs switch the active floor.

The Image onion section is independent of the floor tabs. It offers **Load image...** until an image is loaded, then **Show image**, an opacity slider from 0.05 to 1.00 default 0.35, **Transform**, **Reset**, a **Move** X/Y drag control, a **Scale** slider from 0.05 to 20.00, the file name and pixel size, **Replace image...**, and **Clear image**. The modal accepts a typed path and offers a native **Browse...** picker when zenity is available; dropping an image file on the window loads it too. PNG, JPEG, BMP, TGA, GIF, PSD, and HDR are accepted. The image is fitted inside the active floor's bounds with its aspect ratio preserved when it is loaded; that fitted rectangle is frozen for the session, so drawing or editing does not move the skin. The Move offset then shifts it and Scale scales it about its centre. Reset returns it to the frozen fit position at scale 1. With Transform checked, a canvas left-drag moves the image, dragging one of the four corner handles scales it uniformly around the pink pivot crosshair, and the wheel scales it around that pivot instead of moving the camera or using the active tool. The pivot defaults to the image centre and moves with the image while it is default; Ctrl-left-drag detaches it to any point on the canvas, after which it stays fixed in world space. The pivot is hidden when Transform is off. The image is drawn below the floor skin, so one image onion and one floor onion can show together. Both onion layers and their controls are hidden in play mode. The active floor's `Level.onion` stores the image path, show flag, opacity, offset, scale, frozen fit, checked floor index, and floor opacity. Saving writes the optional `onion_image` and `onion_floor` records; loading or switching back to the floor restores them.

## Frame rate

The current frame rate draws in green at the top right of the canvas, inset 10 px from the right edge and 6 px from the top, so it never collides with the status strip. It reads `ImGuiIO::Framerate` each frame.

## Canvas transform and navigation

The camera stores a world-space center and a zoom in screen pixels per world unit. World y grows down. `screen_to_world` and `world_to_screen` are the only transforms.

ImGui clears the pointer position to `-FLT_MAX` when the window loses focus. Never feed that value into `screen_to_world` or into a preview. Check `mouse_available` first, draw no preview without a pointer, and release any drag at its last applied position.

- Mouse wheel zooms around the cursor, clamped 0.15 to 6. Zoom is immediate, with no catch-up animation.
- In play mode the camera follows the player while walking, changing only the centre and never the zoom. When a path starts with the camera offset, the camera smoothly pans to the player at the current zoom. `C` pans to the player and smoothly zooms to 100% (the old 500%, zoom 5.0). The zoom display is `zoom * 20`, so the range 0.15..6.0 reads 3%..120%, and `Ctrl+0` resets to 100%. Middle-drag pans immediately, cancels the pan, sets follow off, and has no catch-up animation. Wheel zoom is immediate and does not start a pan.
- Middle-drag pans. Space plus left-drag pans.
- `F` or View > Fit frames the level bounds with margin. If the level is empty, center 0,0 at zoom 1.
- On startup, load `levels/re2-library.lvl` if it exists, then fit.

## Tools, keys, and auto-select

Exactly seven tools, in this order and on these keys:

1. Select
2. Line
3. Rectangle
4. Door
5. Stairs
6. Label
7. Link

Select is the default. The tool is the only owner of which gesture a press starts, so there is no second mode flag.

After one drawing action the editor switches to Select unless the Q lock is on when the action completes. A drawing action is one completed rectangle drag, one closed line chain, one placed door, one placed stair, one placed label, or one complete Link pair. An open line chain does not switch. The switch keeps the action's status message. A small `Q lock: tool stays` row in the left panel lights while the lock is on. The row is always present so the panel does not jump. Typing Q into a label field is not a lock.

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

Click hit-tests in this order: door, label, Link, stairs, wall, closed shape interior. Tolerance is 7 screen pixels for walls and doors. Labels use their measured text rect. Stairs use `level_stairs_rect`. Links use the entry box inflated by the tolerance and the exit point.

A wall hit selects that edge. Clicking inside a closed shape selects all of its edges. Dragging a selected wall starts a reshape: a horizontal wall slides in y, a vertical one in x, the drag snaps to the grid, and `level_slide_edges` carries every coincident endpoint so connected lines stretch and opposite lines stay. The gesture commits one snapshot on release and restores the previous snapshot on Esc.

Selection is a bounded set per object kind plus a primary reference. Walls are selected as individual edges. The set is never serialized.

- A selection can be locked with `L` or the inspector's Lock selection checkbox. Locking a wall also locks the doors hosted by that wall. Locks live on the selected objects for the session, so other objects can still be selected and edited. Locked objects remain selectable so they can be unlocked. A selection containing any locked object refuses canvas drags, `Delete`, `Ctrl+D`, and inspector edits; the lock checkbox stays enabled. Locks are not saved with the level.
- Locked walls are skipped by partial marquee section marking and section cutting. A full marquee still selects them as whole objects, because locked objects remain selectable so they can be unlocked.
- Plain click on an unselected object replaces the selection. Plain click on a selected object inside a multi-selection keeps the group and makes that object primary.
- Shift-click adds the hit object and never removes one. Ctrl-click toggles it in or out.
- A plain press within 7 screen pixels of a wall endpoint starts a corner drag. The level moves the shared vertex and every vertex that must follow, so attached walls stay orthogonal and the outline stays connected. Snap puts the corner on the grid; Snap objects instead aligns it to nearby wall lines and endpoints within 8 screen pixels. Select draws hollow squares at wall endpoints as handles.
- Press `Ctrl+A` or choose Edit > Select All to select every wall, door, label, stair, and Link on the active floor as whole objects.
- Press `M` or tick **Marquee next drag** to arm one marquee. The next Select drag starts a marquee even when the press lands inside a closed shape, allowing a box over a nested inner room without moving the outer shape. The arm clears when the marquee starts. A drag on empty canvas still starts a marquee without arming.
- Plain press on empty canvas clears the selection and the marked sections, then starts a marquee. Shift-press on empty canvas starts an additive marquee. Travel under 4 screen pixels is a click.
- On marquee release, select whole non-wall objects inside the rectangle. Doors use segment intersection; labels, stairs, and Links use rect overlap. In **Full** mode (the default) every wall the box touches is selected as a whole object and no sections are marked; in **Partial** mode walls are never selected whole; the crossed part of every wall is marked as a section, clipped in wall parameters to the snapped box. A wall lying exactly on a box edge counts as inside, so a box drawn across the whole map picks up the outer walls too. The Select panel's **Mode** combo chooses Full or Partial.
- Dragging a selected edge slides that edge, and every other selected edge, along its own normal. A corner shared by two selected edges takes both axes.
- Dragging when the selection mixes kinds, or when the selected edges are exactly all the edges of one shape, moves everything rigidly: walls via `level_move_walls`, labels and stairs by their own move calls, Links by `level_move_stair_flight`, and doors follow their host wall. Object snapping checks every moving wall endpoint and label or stair box edge on each axis, so the nearest side wins; grid snapping still measures the primary anchor.
- A release without movement collapses a multi-selection to the pressed object.
- There is no right-click menu. Right-click does nothing.
- `Ctrl+D` duplicates the selection one grid cell diagonally. Wall shapes keep their closed flag, labels keep text and size, stairs keep every setting (direction, steps, flip, falloff, and both opacities), and doors are re-hosted on the duplicated wall with the same position and width. Links are not duplicated or copied yet; a Link-only selection with Ctrl+D or Ctrl+C reports that instead of copying nothing. A selected door whose wall was not duplicated gets a duplicated open wall to sit on.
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
- Link: record number, Transition combo, Direction combo, entry position and size, exit position, floor pair, **Switch to the other side** when the reverse record exists, a note that the player must cross the green line moving in the record's direction, and Delete. A record matching no preset shows `Custom`.
- The Link inspector heading is `Link` and the count reads `Link <n> of <count>`. The Level counts show `Links <count>`. A multi-selection shows `Links <count>`. **Switch to the other side** finds the reverse record across every loaded floor and selects it, switching the active floor first when the mate lives elsewhere. The mate rule is `from_floor` and `to_floor` swapped and either the mate's exit within `LINK_MATE_TOL` (1 world unit) of this entry box centre with this exit within the same tolerance of the mate's entry box centre, or the same entry box centre on both records (the two directions of one floor switcher). The button is absent when no mate answers. There is no Teleport inspector, because the editor no longer selects teleport records.

Above the object properties, show a Lock selection checkbox when anything is selected and no Link is selected. It is checked when every selected object is locked; ticking it locks all selected objects and unticking unlocks them. A Link has no locked field, so the checkbox is hidden whenever the selection contains a Link. If any selected object is locked, the properties and Delete are disabled; the checkbox stays enabled so the selection can be unlocked. When exactly one object is selected, show its properties. When more than one is selected, show the total, per-kind counts, a short hint, and Delete. When nothing is selected, show level counts and a short controls list. The Level counts list Walls, Shapes, Doors, Labels, Stairs, and Links. They no longer list Teleports.

## Player and play mode

At most one player record exists. The Player section at the bottom of the left panel has a Play mode checkbox (also `P`), a Place player button when no player exists, and a Remove player button once one does. On entering play mode the active nav grid is copied from the per-floor cache and the selection and marked sections are cleared.

- In edit mode, Place player arms a click on a walkable nav cell and places the player at that cell's centre, without entering play mode. Esc cancels the armed placement. The same placement happens on the first play-mode click when no player exists.
- `Space` pauses and resumes play mode. A pause freezes the player, the cross-floor route, and any camera pan; the path, path index, target, waypoints, and floor state stay intact, so the same step resumes. Switching floor tabs, paused or not, shows only the remaining route points that belong to the viewed floor, so a 3F-to-2F walk stops at the gate on 3F, shows its 2F piece on 2F, and draws nothing on 1F. Canvas clicks are ignored while paused (`Paused; press Space to resume`). `P` leaves play mode and clears the pause.
- With a player, a play-mode click appends a waypoint at that cell, on the player's floor or on any other loaded floor. Up to 32 waypoints can be queued; duplicate consecutive cells are ignored and an unreachable waypoint on the player's floor is rejected. A queue may contain waypoints on several floors; the builder routes each leg on its own floor and plans a Link chain whenever the next waypoint is on another floor, so the walk visits them in order. A click on a coordinate shared by a stair run between the two floors is kept on the player's floor when that same coordinate is reachable there on the player's side of the gate line, so the walk stops on the shared tread instead of descending to the same coordinate. Each waypoint is a numbered square in a random Dracula palette colour (#bd93f9, #8be9fd, #50fa7b, #ffb86c, #ff79c6, #f1fa8c, #ff5555, or #6272a4). The planned route leg ending at that waypoint is drawn in the same colour; the hover-target tail after the last waypoint stays green. The joints between waypoint legs are rounded with a small clearance-checked arc that stays within about two units of the waypoint, so consecutive waypoints flow instead of making a sharp angle. An unplanned Link crossing keeps the remaining queue. If the rest of the already-planned route still clears the new floor it is kept, so the walk continues exactly as drawn and cannot pick a rebuilt route that crosses the line straight back; otherwise the walk is rebuilt through the remaining queue.
- A double-click on a walkable cell appends that cell if needed and executes the queued route through all waypoints in order, ending in the centre of the final cell. On a floor that does not own the player, a queue holding only that single point keeps the cross-floor target flow (`Walking to <floor> through N Links`); a longer queue walks every waypoint. The walk starts from the player's floor view. The queue stays visible during the walk and each marker is removed once the player passes within 2.0 units of it. Changing the viewed floor does not interrupt the walk; the player keeps moving on the floor that owns it. Esc clears the queue and stops the player.
- When the player exists and the viewed floor is not the player's floor, a play-mode click on a walkable cell sets a cross-floor target. The click reports `Target set on 1F; double-click to walk`; the target is the numbered waypoint itself, with no extra diamond marker. A double-click on the same cell plans the route and starts the walk. A click on a walkable cell while the player is moving stops the current walk and clears the old target first. A click on a cell that is not walkable reports `Click a walkable nav cell` and leaves the old target alone.
- The route uses every full-floor Link record, meaning `!from_mid && !to_mid`, as a directed edge from its `from_floor` to its `to_floor`. A breadth-first search from the player's floor to the target floor chooses the chain. Each leg walks from the player or the previous exit through the Link's approach points, then through its handoff gate. The gate run's descent and the far-end approach stay on the east lane of the right run, following the line marked on the plan, and a reverse record whose exit lands on the sibling run keeps that run. A south-facing entry at either end of a vertical run walks the sibling run foot, both top landings, then the gate, so the player climbs one run and comes back down the other. After the crossing the planner appends a gate walk point just past the gate and routes the exit from there; a northbound switchback crossing goes through the sibling top landing before the exit so it never cuts back through the divider. The appended exit is snapped to the nearest open cell and a clear straight leg is preferred when nothing blocks it. The final leg ends in the centre of the target nav cell. When the target is on the stairwell itself (a tread or the mid landing), the last Link skips the exit walk and routes straight from the gate to the target. Each contiguous same-floor piece is rounded with `nav_smooth_polyline` after planning, and the joints between pieces are then rounded too, so the route is one smooth curve and the loop corners at the gates are not sharp. A missing chain reports `No cross-floor route to that target` and keeps the queued waypoint. The shipped set walks 3F to 1F with B reverse then A reverse, and 1F to 3F with A forward then B forward. The forward loops turn clockwise and the return loops turn counterclockwise.
- Starting a route switches the view to the player's floor so the sprite is visible. The numbered target waypoint stays on the target floor and draws only while that floor is viewed. The view follows the player, and each planned Link switches the view to its destination floor after the handoff. Switching the viewed floor during the walk does not stop it.
- In `try_stair_transition` an active planned route accepts only its current planned Link. The handoff keeps the player at the crossing point, keeps the path, waypoints, path index, and `player_moving`, advances the planned-link cursor, and walks the appended gate point and exit on the new floor. An unplanned crossing fires whenever the player's path crosses the green gate line while moving in the record direction, whatever the walk goal is; it keeps the player on the new floor and continues to the existing destination when reachable, otherwise it walks out to the record exit. A legacy standalone record still moves the player to its exit. The floor switch never moves the sprite, so the camera does not pan. When the final point is reached the player stops, the route clears, and the status reads `Target reached`. `Esc`, leaving play mode, New, and Open clear the target and the route. A click on the player's floor returns to plain waypoint behavior.
- The path drawing is split by the per-point floor tags: each viewed floor draws only its own contiguous piece, with no line bridging a floor change. Each numbered waypoint draws on its own floor only, and a waypoint pops from the queue only while the player stands on that floor. There is no separate target marker: the queued waypoint is the target.
- The nav grid is 8 world units per cell. In edit mode, N toggles an overlay of every open cell filled with 50% Dracula cyan (#8be9fd) and bordered in cyan. Editing invalidates and rebuilds that preview. A cell clears the walls by the player radius, then walking space is decided from connectivity. When a player exists, `nav_build` floods from the player's cell through clear, connected cells, so a hybrid room assembled from several open Line and Rectangle shapes is walkable without any one shape being closed. When no player exists, cells inside a closed shape or geometric wall loop are open, and so are clear cells the exterior flood cannot reach; that enclosed-region pass lets the first placement go inside a hybrid room assembled from several open shapes. Door openings are removed from every collinear wall record, so doors are passable. Stair treads are not walls; the two long side rails remain solid while the short ends stay open for climbing.
- Hovering in play mode draws the nav cell as a green-bordered square when walkable, and a muted red border when blocked. It also draws the planned route from the player through any queued waypoints to that cell. After executing, the remaining route is drawn in green while the player walks. The same green hover cell appears while `Place player` is armed in edit mode.
- A* uses 8-way movement and forbids diagonal corner cutting; each grid link must also keep the player radius clear of the wall spans. Every floor is built on the same world-aligned 8-unit grid, so the same stairwell has the same cell centres on 1F, 2F, and 3F and a cross-floor route keeps its lane instead of jogging between per-floor grids. Gate and landing route points snap to those shared cell centres. The raw cell chain is line-of-sight filtered (a diagonal shortcut whose midpoint lies in a stair run is rejected so the run is climbed along its axis), then each corner is rounded with its own adaptive quadratic arc, trying the widest arc that keeps every sampled segment clear. Door crossings are centred by warping a window of the filtered route toward the door axis, then inserting the exact centre point; this spreads the lane change over many segments instead of making a local S-bend. A perpendicular approach/exit fallback is used only if the crossing is still far off centre. Every final segment must clear every solid wall by the player radius. Preview and execution use the same smoothed route.
- The player turns toward each next waypoint as it moves. There is no turning-circle arc.
- `C` recentres on the player at the current zoom. `Esc` stops the player. `P` returns to editing. The player position and heading are saved in the level.

## Link

The Link tool joins two existing stair runs at chosen ends, one on each of two neighbouring floors. Key 7 selects it. It creates no new record type: one action writes two one-way `StairFlight` records, one into each floor's `Level`.

### Run ends

A run end is the centre of the run rectangle's end edge. For a `STAIRS_V` run the min end is `min.y` (top) and the max end is `max.y` (bottom); for a `STAIRS_H` run the min end is `min.x` (left) and the max end is `max.x` (right). `link_run_end_at` searches the active floor's runs from newest to oldest. The click must lie inside the run rectangle inflated by `LINK_END_TOL` (16 world units) and within the same tolerance of the nearer end point. The outward direction is north or south for a vertical run and west or east for a horizontal one.

### Two-step flow

The first click stores an Editor-owned draft with the floor, run rectangle, linked end point, and outward direction. Nothing enters a level. The panel's Direction combo sets the first side's travel direction and defaults to the outward direction at the clicked end. The status reads `First end set; switch floors and click the other end`.

Before the first click, and again after a floor switch with a draft pending, the editor draws the cyan entry box and diamond for the run end under the pointer. This is the exact point the next click will use. The marker tracks the pointer through `link_run_end_at`, so it never shows the raw cursor. While the draft is active on its own floor, the first end keeps its marker and no second-end marker draws.

The draft survives a floor switch. `Esc`, a tool switch, entering play mode, New, and Open drop it. A second click on the same floor reports `The second end must be on another floor`; a non-adjacent floor reports `Link joins neighbouring floors only`. Both keep the draft. A second miss outside every run end keeps it as well.

The second click finds a run end on the now active floor and adds both records:

- On the first floor: `from_floor` A, `from_mid` false, `to_floor` B, `to_mid` false, `dir` from the panel, `entry` at A's end, and `exit` at B's linked end point.
- On the active floor: the reverse, with `dir` set to B's outward direction, `entry` at B's end, and `exit` at A's linked end point.

Both entry boxes are the run width across and `LINK_ENTRY_DEPTH` (8 world units) along, centred on the end so the box centre sits on the run boundary. `level_add_stair_flight` validates each record. The editor commits both floor histories, selects the active side, clears the draft, and reports `Links added`. Select still edits either record; the two records are one-way and deleting one leaves the other in place.

The Link inspector calls the records Links. Its **Switch to the other side** button finds the reverse record across the loaded floors and selects it, calling `enter_floor` first when the mate lives on another floor. The mate rule is `from_floor` and `to_floor` swapped, the mate's exit within `LINK_MATE_TOL` (1 world unit) of this entry box centre, and this exit within the same tolerance of the mate's entry box centre. The button is absent when no mate answers. Clicking it on the selected reverse record returns to the forward side the same way.

### Draw layers

A record's green gate line, approach arrows, and floor label belong to its `from_floor`, so `draw_stair_flights_level` draws them only when the drawn floor equals `from_floor`. The exit is the landing the walk stops on; it is not drawn as an arrival marker. A selected Link draws no box handles or landing square. The active floor and the onion floor both use the rule.

### Presets

The Link inspector offers six transitions, the four half-landing presets kept for old files plus `Floor to next floor` `(F,0) -> (F+1,0)` and `Floor to previous floor` `(F,0) -> (F-1,0)`. Each side of a fresh Link pair matches one of the two full-floor presets, so a new record never shows `Custom`. A floor that does not allow a preset filters it out with `level_stair_flight_valid`.

## Link records

A Link is two one-way `StairFlight` records, one per floor. The shipped levels carry two pairs on the top-right stairwell, all on one shared switcher gate at `(328, -133.5)` to `(344, -125.5)` across the top of the right run. Pair A joins 1F and 2F, pair B joins 2F and 3F. The upward records point south and the downward records point north. The 1F record, the two 2F records, and the 3F record all share the gate box, so 2F carries a southbound record up to 3F and a northbound record down to 1F. The upward records exit at the right landing `(336, -82)` on the floor above; the downward records exit at the left landing `(320, -82)` on the floor below. The 3F player record stays in the shipped level; 1F and 2F carry none.

The gate is the green floor-switcher line in the annotation. The chain is 1F to 2F on A, then 2F to 3F on B. Going up, the player enters on the current floor's landing, climbs the left run, crosses the top landing, and comes down the right run; crossing the gate southbound changes the floor, and the walk continues down the right run to the landing. Going down, the player enters at the right run foot, climbs it northbound through the gate, crosses the top landing, and comes down the left run to the lower landing. On 2F the player walks west or east across the bottom landing between the two run feet, so every floor traces the whole U. The rendered plan changes around the same stairwell. The 1F plan walls the right run foot and the 3F plan walls the left run foot; those ordinary walls are the annotation's red blocker, so it appears or disappears with the rendered floor and 2F has none.

A record hands off whenever the player's `player_floor` and half-landing flag match its `from` state and the player's path crosses the green gate line while moving in the record's direction; standing in the box next to the line does not switch. On the shared 2F gate the direction decides: a southbound step picks the record up to 3F and a northbound step picks the record down to 1F. A target on another floor asks the cross-floor planner to take the switchback U to the gate; a click on the player's floor is a direct waypoint and never adds the approach. The cross-floor approach cells are internal path points, not numbered waypoints, so the hover preview and the executed walk match and end in the final cell centre. When two gates are close, the nearest green line wins. Clicking the middle of a run only walks onto the treads. An unplanned crossing keeps the player at the crossing point on the new floor and continues straight to the walk's existing destination when it is reachable, otherwise it walks out to the record exit; a legacy standalone record still moves the player to its exit. The planned source leg ends at the route's natural crossing of the gate line, and the new-floor gate point keeps that lateral position, so a straight path stays straight through the handoff. The heading is kept, and a handoff that moves the player starts the same smooth camera pan as `C`. The first movement step after a handoff is locked out, so the step that starts on the gate line cannot fire the opposite record straight back; every later step can cross normally in either direction.

Legacy records that start or end on a half landing still load, draw, and play. The four half-landing presets describe them. The shipped levels no longer use a half landing. Teleport records load and save with the format, but the editor does not draw, select, edit, or play them.

## Tool options in the left panel

Below the seven tool buttons and the Q lock row:

- Grid size: combo 4, 8, 16, 32; default 8. A Snap toggle, default on. A Show grid toggle, default on. A Snap objects toggle, default on. The Grid display section has an opacity slider (0 to 1, default 0.18) and a colour picker (default `#333b45`).
- Select: a **Marquee next drag** checkbox (same as pressing M), a **Mode** combo with Full (default) and Partial, and a hint that a wall corner drags to resize.
- Line: a hint.
- Rectangle: a hint that overlapping rectangles union, while a rectangle fully inside another stays separate.
- Door: a hint and a door width slider from `DOOR_MIN_WIDTH` to 200, default 10. New doors are 3 px thick.
- Stairs: direction buttons, a steps slider, a Flip checkbox, a falloff combo (Linear, Ease in, Ease out, Smooth), faint and bright opacity sliders, and a hint. New runs default to Vertical, 10 steps, Smooth falloff, 0.00 min opacity, 0.68 max opacity, and Flip off.
- Label: a size slider from 8 to 48.
- Link: a Direction combo with North, East, South, and West that defaults to the outward direction at the first end, the first-end floor while a draft waits, a hint for the two steps, and a note that a link needs the floor set when only one floor is open. The canvas draws the live run-end box, diamond, and purple dot under the pointer.

There is no Fill palette.

## File menu and persistence

- New: `level_init`, `history_reset`, clear selection, fit, path `levels/untitled.lvl`.
- Open: modal with a path input plus a small clickable list of `levels/*.lvl`. On load success, history_reset, clear selection, fit. On failure, show the error in the status strip and keep the current level.
- The save format is `ink-level 4`. A level may carry one `player x y heading` record and any number of `stair_flight` records. Teleport records still load and save with the format, but the editor does not draw, select, edit, or play them. The shape record keeps its fill column but writes 0, and the door record keeps its colour column but writes 0. A loaded fill or door colour is ignored. Room records from version 1 to 3 are read and skipped. Stair records keep the optional trailing fade-end flag, falloff, and faint/bright opacities; omitted values load with the linear 0.18/0.68 defaults. Version 3 files still load; `stair_flight` records require version 4.
- Save writes to the current path. Save As opens a path modal with the current path prefilled and lists `levels/*.lvl`. Report success or the error in the status strip.
- `Ctrl+S` saves, including in play mode, and never toggles Snap. `Ctrl+Shift+S` opens Save As, `Ctrl+O` opens the Open modal.
- `Ctrl+Z` undo, `Ctrl+Shift+Z` or `Ctrl+Y` redo, disabled while a drag is active.

Use `igInputText` with a stable `char` buffer in the editor. Do not use native file dialogs.

## Undo

`History` stores whole-level snapshots. The UI commits after each completed mutation: add wall, close chain, add or join a rectangle, place a door, add a label, add stairs, link a stair pair (both floors), delete, and a finished drag or inspector edit. Do not commit every mouse move. Undo/redo records the seven pool counts. If any count changed, the selection clears. If counts are equal, it prunes invalid references.

## Keyboard summary

1 to 7 tools, Up/Down changes floors in edit mode and wraps 3F to 1F and 1F to 3F, `Q` toggles the lock that keeps the drawing tool (and keeps the Line tool through `Esc`), `L` lock/unlock the selection, `M` arm the next marquee, `P` play mode, `D` toggle Link guide debug drawing in play mode, `C` recentre the player, `N` toggle the nav-cell overlay in edit mode, `Ctrl+A` select all, `Ctrl+D` duplicate, `Delete` cut the marked sections and delete selected objects, `Shift` plus click add to selection, `Ctrl` plus click toggle, drag a box on empty canvas to marquee (Full selects whole walls and objects; Partial marks sections), drag a wall corner or edge to resize, `Esc` cancel/deselect, `Enter` close, `Backspace` undo last chain wall, `F` fit, `G` toggle grid, `S` toggle grid snapping, `Shift+S` toggle object snapping, `Ctrl+Z/Y` undo/redo, `Ctrl+S/O` save/open, `H` help.

## Acceptance checks

The UI owner must verify these on the real X11 window and report the commands and screenshots:

1. `./fibs build` builds with no warnings from `src/`.
2. Load a legacy level with fills, a room polygon, and a coloured door. Screenshot shows faint walls, a white door, and a black interior. Save it and confirm fill 0, door colour 0, and no room record.
3. Press 1 to 7 and confirm one tool button lights per key and key 8 changes nothing.
4. Draw two overlapping rectangles. The saved level has one shape with exactly the boundary walls, no interior lines, and the union area.
5. Reload that saved level and compare every wall record.
6. Hover a wall with the Door tool and confirm the ghost. Click and confirm a white door at the panel width and projected point. Confirm the next click does not add a door.
7. Hold Q while placing a door and confirm the tool stays for the next click.
8. Drag a stair with Flip set and confirm the saved flag. Toggle Flip in the inspector and confirm the saved flag changes.
9. Lose focus during a line draft and confirm the editor redraws afterwards.
10. Drag a box from above the top wall of a rectangle to below it and confirm the accent highlight on the crossed part. Press Delete and save. The level has five walls with a gap where the box crossed. A door inside the gap is gone and a door outside keeps its saved world centre. Drag a rectangle corner and confirm both walls at that corner share the new endpoint and every saved wall is still horizontal or vertical.
11. On 1F press 7 and hover a run end. Confirm the cyan box and diamond and the purple dot sit on the end with both Snap toggles off. Click near the end. Confirm `First end set; switch floors and click the other end`. Switch to 2F and confirm the draft and its panel line survive, and that the second run end under the pointer gets its own box and diamond. Click it and confirm `Links added`. Save and confirm one new `stair_flight` record on each floor, with opposite floor pairs and the outward direction at each clicked end, and that the selected record shows `Floor to next floor` or `Floor to previous floor` rather than `Custom`. Delete one side and confirm the other stays on its floor.
12. Select the 1F A forward Link at the switcher gate. Confirm the inspector heading is `Link`, the count reads `Link 1 of 1`, the fields match entry `328.0, -133.5` and exit `336.0, -82.0`, and the Level counts show `Links 1` and no `Teleports`. Click **Switch to the other side** and confirm the active floor becomes 2F, the selection is the reverse record, and the inspector reads `Link 1 of 2` with entry `328.0, -133.5` and exit `320.0, -82.0`.
13. On 1F, confirm no orange arrival crosses draw at either landing. Click the 1F A forward Link's floor label and confirm the inspector reads the Link; no box handles or landing square are drawn. On 2F, confirm the B forward and A reverse records share the gate box and differ in direction and exit.
14. Walk the fresh Links with a temporary player. From 1F at the foot of the left run, walk the U north through A and confirm the player lands on 2F at `(336, -82)`. From 2F at the foot of the right run, walk the reverse U south through the A reverse and confirm the player lands on 1F at `(320, -82)`. Repeat from 2F through B and from 3F through the B reverse. Confirm the player can stop on the middle treads without changing floors, and that the floor plan around the stairwell changes as the gate is crossed.
15. On the 2F floor, choose Full mode and drag a box across every object. The inspector reports every wall, door, label, stair, and Link selected. Press Ctrl+A and confirm the same total. A Partial box drawn from the level bounds marks every wall and selects every non-wall object. Press Shift+S and confirm the Snap objects checkbox toggles with the status line.
16. With a Link draft pending, confirm Esc, a tool switch, play mode, New, and Open each drop it, and that a second click on the same floor or a non-adjacent floor keeps it. Walk the player through a saved pair and confirm the floor changes and the player lands on the other record's exit. Change the inspector Transition and Direction and confirm the saved record changes.
17. From the 3F player, view 1F in play mode and click world `(300, -100)`. Confirm `Target set on 1F; double-click to walk` and the numbered waypoint on 1F. Double-click the cell and confirm the status sequence `Walking to 1F through 2 Links`, `Stairs down to 2F`, `Stairs down to 1F`, and `Target reached`. Confirm the view moves to 3F at the start and follows to 2F and 1F. Save and confirm the only `player` record is on 1F at `(300, -100)` and the save is still `ink-level 4`. Click a walkable 1F cell and confirm `1 waypoint queued; double-click to walk`, which proves the viewed floor is the player's floor. Then click the 3F tab, set the same target, double-click, and confirm `Walking to 3F through 2 Links`, `Stairs up to 2F`, `Stairs up to 3F`, `Target reached`, and the saved player back on 3F. Confirm `Esc` and leaving play mode clear the waypoint and the route. On a copy with no Link from the player's floor, confirm a target double-click reports `No cross-floor route to that target` and keeps the queued waypoint.

`tools/verify_cross.sh` runs the cross-floor target on a temporary copy of the shipped levels. It sets a 1F target from the 3F player, checks the two Link status messages, the arrival, the saved 1F player, the followed view, and then the 3F return chain. Its evidence goes to `/tmp/ink-ribbon-cross-*.png`.

`tools/verify_link.sh` checks the four fresh records in the shipped files, creates another pair with the real Link tool on a temporary copy, and checks the saved record shape. It checks the hover box with both snap toggles off, the purple dot on the run end, the Link inspector text and the **Switch to the other side** button, and that the landing points draw no orange crosses. It walks all four shipped sides with a temporary source-floor player and the real play loop, and checks the floor change and that the player stops in the final cell centre. It also checks the draft lifecycle on the real window. Evidence goes to `/tmp/ink-ribbon-link-*.png`. `tools/verify_stair_path.sh` walks the annotated orange and East Storage nodes and checks the clockwise and counterclockwise loops, the node order, and the two Link crossings per direction. `tools/record_stair_path.sh` records the same walks to `docs/videos/stair-clockwise-1f-3f-back.mp4`. The inspector Transition and Direction edits and the one-side delete are not scripted. `tools/verify.sh` screenshots go to `/tmp/ink-ribbon-six-*.png`. Do not commit them.
