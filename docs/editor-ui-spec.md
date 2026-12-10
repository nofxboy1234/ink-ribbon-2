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

Walls are neutral `#8b9097`, 2 screen pixels wide, at alpha 70 normally. While the N nav-cell overlay is on, every wall switches to the image-pivot pink `#ff79c6` at alpha 140 and is drawn above the cyan cells; with N off it returns to neutral. There is no bright wall state, no fill, and no room colour. Doors are always white `#f2f2f2` 3 px bars. Labels are `#e6e6e6`. Stair treads are `#c8ccd2` with a fade that starts at one end of the run and no footprint fill. A 3D stairwell draws its flights with the neutral tread colour, crisp side rails, and (in edit or play-debug) climb chevrons, landing borders, `1.5F` / `2.5F` labels, and a `1F<->2F` badge. Selecting it outlines every flight and landing in the selection blue `#5aa0c8` with corner handles. Selection uses accent `#5aa0c8` with a 2 px outline or handles. Nothing in the editor paints a filled polygon.

Dark ImGui theme: window background `#101114`, panel `#16181c`, frame `#1d2025`, borders `#2a2e34`, text `#d9dadd`, accent `#4e7f9e`. Rounded corners 3 px. Sentence-case headings.

The embedded scalable ImGui default font at 15 px is fine. Do not depend on system font files.

## Snap indicator

While a drawing tool or Select is active in edit mode and either Snap or Snap objects is on, the tool previews the point it will use and draws a small filled Dracula-purple dot `#bd93f9` (3 px radius with a thin dark outline) there. Line uses the free-axis rule for a continuing chain; Rectangle, Stairs, Label, and Select use the full object-then-grid point; Door marks the projected wall centre. The dot is hidden in play mode, with image-transform mode active, and with both snap toggles off.

## Floors and onion skins

The canvas draws a vertical 3F / 2F / 1F selector at the right edge when more than one floor is loaded. In edit mode, each tab has an 18 px checkbox on its left, vertically centred on the tab. At most one box is checked. Checking a box stores that floor index and draws the floor's stairs, walls, doors, labels, and stairwells under the active level; clicking the checked box unchecks it. The Floor onion section in the left panel shows which floor is under the current one and an opacity slider from 0.05 to 1.00, default 0.25. The camera pan and zoom persist when tabs switch the active floor.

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

Exactly six tools, in this order and on these keys:

1. Select
2. Line
3. Rectangle
4. Door
5. Stairs
6. Label

Select is the default. The tool is the only owner of which gesture a press starts, so there is no second mode flag.

After one drawing action the editor switches to Select unless the Q lock is on when the action completes. A drawing action is one completed rectangle drag, one closed line chain, one placed door, one committed stairwell, or one placed label. An open line chain does not switch. A flight chain stays open until `Enter` or the Finish button commits it. The switch keeps the action's status message. A small `Q lock: tool stays` row in the left panel lights while the lock is on. The row is always present so the panel does not jump. Typing Q into a label field is not a lock.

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

The Stairs tool builds procedural 3D stairwells. The left panel has a **Preset** / **Chain** mode toggle, **From** and **To** floor combos (defaulting to the active floor and the next one up), a steps slider (4 to 32, default 13), a fade combo, and min/max opacity sliders. Preset mode adds layout buttons (`Straight`, `L-Turn`, `U-Switchback`), a North/East/South/West climb combo, a turn-side toggle for the turned layouts, and a landing depth slider (8 to 48). Chain mode uses one drag per flight.

- **Preset**: drag one box. Both corners use the drawing snap chain. The chosen layout generates every flight and intermediate landing; the release needs a box the layout can fit, or the status reports that it is too small. The stairwell is stored on the From floor's Level, selected, and `Stairwell added` commits. The tool returns to Select unless Q is locked.
- **Chain**: each drag becomes one flight. The climb direction is auto-detected from the drag vector (`|dx| > |dy|` gives East or West, otherwise North or South). Connecting landings and the elevation split are generated automatically and preview live, including `1.5F` / `2.5F` labels. `Enter` or the **Finish stairwell** button commits; `Backspace` removes the last flight; `Esc` or **Cancel draft** drops the draft. A committed chain is selected and committed on its low floor.
- Preset flight treads draw as 3 px neutral lines with the chosen falloff. A selected stairwell can be moved, locked, deleted, or resized from either connected floor by dragging any flight or landing edge. The inspector edits the floor pair, Flip Climb, Mirror Turn, each flight's direction/steps/elevation, each landing's elevation, and the fade/opacity controls.
- Legacy 2D `Stairs` objects still load, draw, select, and save; their inspector is unchanged.

There is no marquee stairs workflow.

## Label

Click places a label at the snapped point with the left panel's label size, selects it, and focuses the inspector text field so typing immediately renames it. `Enter` commits the text. The inspector also edits size and position. The tool returns to Select unless the Q lock is on, and the label stays selected.

## Select

Click hit-tests in this order: door, label, stairwell, legacy stair, wall, closed shape interior. Tolerance is 7 screen pixels for walls and doors. Labels use their measured text rect. Legacy stairs use `level_stairs_rect`; a stairwell answers when any of its flight or landing rects inflated by the tolerance contains the point.

A wall hit selects that edge. Clicking inside a closed shape selects all of its edges. Dragging a selected wall starts a reshape: a horizontal wall slides in y, a vertical one in x, the drag snaps to the grid, and `level_slide_edges` carries every coincident endpoint so connected lines stretch and opposite lines stay. The gesture commits one snapshot on release and restores the previous snapshot on Esc.

Selection is a bounded set per object kind plus a primary reference. Walls are selected as individual edges. The set is never serialized.

- A selection can be locked with `L` or the inspector's Lock selection checkbox. Locking a wall also locks the doors hosted by that wall. Locks live on the selected objects for the session, so other objects can still be selected and edited. Locked objects remain selectable so they can be unlocked. A selection containing any locked object refuses canvas drags, `Delete`, `Ctrl+D`, and inspector edits; the lock checkbox stays enabled. Locks are not saved with the level.
- Locked walls are skipped by partial marquee section marking and section cutting. A full marquee still selects them as whole objects, because locked objects remain selectable so they can be unlocked.
- Plain click on an unselected object replaces the selection. Plain click on a selected object inside a multi-selection keeps the group and makes that object primary.
- Shift-click adds the hit object and never removes one. Ctrl-click toggles it in or out.
- A plain press within 7 screen pixels of a wall endpoint starts a corner drag. The level moves the shared vertex and every vertex that must follow, so attached walls stay orthogonal and the outline stays connected. Snap puts the corner on the grid; Snap objects instead aligns it to nearby wall lines and endpoints within 8 screen pixels. Select draws hollow squares at wall endpoints as handles.
- Press `Ctrl+A` or choose Edit > Select All to select every wall, door, label, stair, and stairwell visible on the active floor as whole objects.
- Press `M` or tick **Marquee next drag** to arm one marquee. The next Select drag starts a marquee even when the press lands inside a closed shape, allowing a box over a nested inner room without moving the outer shape. The arm clears when the marquee starts. A drag on empty canvas still starts a marquee without arming.
- Plain press on empty canvas clears the selection and the marked sections, then starts a marquee. Shift-press on empty canvas starts an additive marquee. Travel under 4 screen pixels is a click.
- On marquee release, select whole non-wall objects inside the rectangle. Doors use segment intersection; labels, stairs, and stairwells use rect overlap. In **Full** mode (the default) every wall the box touches is selected as a whole object and no sections are marked; in **Partial** mode walls are never selected whole; the crossed part of every wall is marked as a section, clipped in wall parameters to the snapped box. A wall lying exactly on a box edge counts as inside, so a box drawn across the whole map picks up the outer walls too. The Select panel's **Mode** combo chooses Full or Partial.
- Dragging a selected edge slides that edge, and every other selected edge, along its own normal. A corner shared by two selected edges takes both axes.
- Dragging when the selection mixes kinds, or when the selected edges are exactly all the edges of one shape, moves everything rigidly: walls via `level_move_walls`, labels and stairs by their own move calls, stairwells by `level_move_stairwell`, and doors follow their host wall. Object snapping checks every moving wall endpoint and label or stair box edge on each axis, so the nearest side wins; grid snapping still measures the primary anchor.
- A release without movement collapses a multi-selection to the pressed object.
- There is no right-click menu. Right-click does nothing.
- `Ctrl+D` duplicates the selection one grid cell diagonally. Wall shapes keep their closed flag, labels keep text and size, stairs keep every setting (direction, steps, flip, falloff, and both opacities), and doors are re-hosted on the duplicated wall with the same position and width. Stairwells are not duplicated or copied yet; a stairwell-only selection with Ctrl+D or Ctrl+C reports that instead of copying nothing. A selected door whose wall was not duplicated gets a duplicated open wall to sit on.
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
- Stairwell: heading `Stairwell`, floor pair and owner note, layout name, From/To floor combos (changing them moves the record between owning Levels and rescales its elevations), **Flip Climb**, **Mirror Turn**, per-flight selector with a direction combo, steps slider, and `z_low -> z_high` readout, per-landing selector with an elevation slider shown as e.g. `1.5F`, falloff combo, min/max opacity sliders, **Switch to <other floor>**, and Delete. Stairwells support locking (`L` / Lock selection checkbox) like other objects. There is no Teleport inspector, because the editor no longer selects teleport records.

Above the object properties, show a Lock selection checkbox when anything is selected. It is checked when every selected object is locked; ticking it locks all selected objects and unticking unlocks them. If any selected object is locked, the properties and Delete are disabled; the checkbox stays enabled so the selection can be unlocked. When exactly one object is selected, show its properties. When more than one is selected, show the total, per-kind counts, a short hint, and Delete. When nothing is selected, show level counts and a short controls list. The Level counts list Walls, Shapes, Doors, Labels, Stairs, and Stairwells (visible on the active floor). They no longer list Teleports.

## Player and play mode

At most one player record exists. The Player section at the bottom of the left panel has a Play mode checkbox (also `P`), a Place player button when no player exists, and a Remove player button once one does. On entering play mode the active nav grid is copied from the per-floor cache and the selection and marked sections are cleared.

The player has a continuous 3D position: `(x, y)` in world units plus `player_z` in floors (`1F = 0.0`, `2F = 1.0`, `3F = 2.0`). The owning floor is always `floor_of_z(player_z)` (the nearest whole floor). A legacy three-field `player` record derives `z` from its file's floor; the optional fourth field restores a mid-stair elevation such as `0.5`.

- In edit mode, Place player arms a click on a walkable nav cell or stairwell. Esc cancels the armed placement. A click on a stairwell places the player at that exact 3D point; a flat click places it at the cell centre. The same placement happens on the first play-mode click when no player exists.
- `view_manual_floor` is false while the view follows the player. Clicking a floor tab in play mode sets it true, so that floor draws cleanly at full opacity for target placement. Double-clicking to walk, executing a waypoint queue, or pressing `C` clears it and resumes the player's cross-fade.
- `Space` pauses and resumes play mode. A pause freezes the player, the route, and any camera pan; the path, path index, target, waypoints, and floor state stay intact. Canvas clicks are ignored while paused (`Paused; press Space to resume`). `P` leaves play mode and clears the pause.
- With a player, a play-mode click appends a waypoint at the resolved 3D point, on the player's floor or on any other loaded floor. Up to 32 waypoints can be queued; duplicate consecutive cells are ignored. A click on a stairwell flight or landing resolves mid-stair and keeps that exact elevation. Each waypoint is a numbered square in a random Dracula palette colour (#bd93f9, #8be9fd, #50fa7b, #ffb86c, #ff79c6, #f1fa8c, #ff5555, or #6272a4). The planned route leg ending at that waypoint is drawn in the same colour; the hover-target tail after the last waypoint stays green. The joints between waypoint legs are rounded with a small clearance-checked arc that stays within about two units of the waypoint.
- A double-click resolves the clicked point (flat cell centre or exact mid-stair point), appends it if needed, and executes the queued route through all waypoints in order. The route builder routes every leg with the unified planner, so a queue may mix floors and stairwells. The queue stays visible during the walk and each marker is removed once the player passes within 2.0 units of it. Changing the viewed floor does not interrupt the walk.
- A single click on a floor that does not own the player sets a cross-floor target there. The status reports `Target set on 1F; double-click to walk`; the numbered waypoint is the target. A double-click plans the route and starts the walk with `Walking to <floor> through N stairwells`. An unreachable target reports `No cross-floor route to that target` and keeps the queued waypoint.
- `resolve_endpoint_3d` classifies an endpoint as mid-stair when a loaded stairwell contains the 2D point and its elevation is within `0.55` of the viewed `z`, with the arc parameter strictly inside `(0.02, 0.98)`; otherwise it resolves a flat nav cell. The planner's nodes are `START`, `GOAL`, and `LOW` / `HIGH` mouth nodes for every loaded stairwell, with mouth points `4` units outside each end snapped to open nav cells. Flat-floor edges use `nav_cells_connected` plus `nav_path_length`; stairwell edges are costed by their 3D centerline length plus an `8`-unit hop penalty, including partial ranges for mid-stair starts and goals.
- `stairwell_sample_range_3d` emits exact 3D points carrying their continuous `z`; flat nav pieces are rounded once by `nav_round_polyline_ex` with mouth vertices pinned, and the stairwell arcs stay verbatim. Runtime playback advances by `v3_dist_scaled(cur, next, STAIRWELL_STORY_HEIGHT)` and interpolates position and `z` together, so a sloped flight feels physically weighted but never exceeds `PLAYER_SPEED * step_dt` in 2D.
- Whenever `floor_of_z(player_z)` changes, `sync_player_floor_owner` moves the single marker into the arriving floor's Level at the exact position, heading, and `z`; the view switches with it unless a manual floor view is active. Whole-floor milestones read `Stairs up to 2F` / `Stairs down to 1F`; a crossing at a real half landing reads `Mid-landing 1.5F` / `Mid-landing 2.5F` instead, so a stop on `1.5F` never claims to have reached 2F. A single-flight straight stair has no landing, so it reports `Climbing to 2F` / `Descending to 1F` at the half height. The final point reports `Target reached`. There is no tripwire gate, hold flag, or position snap.
- Between floors the canvas cross-fades: floor `f_lo = floor(view_z)` draws at `1 - frac` and floor `f_hi` at `frac`. The active stairwell draws on top at full opacity so the steps never wash out at `1.5F`; other stacked stairwells fade by their vertical distance. The route and waypoints fade by `|point_z - view_z|`, and the floor selector blends both tab highlights and shows a `%.1fF` elevation pill (`1.5F`, `2.5F`).
- The nav grid is 8 world units per cell. In edit mode, N toggles an overlay of every open cell filled with 50% Dracula cyan (#8be9fd) and bordered in cyan. Editing invalidates and rebuilds that preview. A cell clears the walls by the player radius, then walking space is decided from connectivity. When a player exists, `nav_build` floods from the player's cell through clear, connected cells, so a hybrid room assembled from several open Line and Rectangle shapes is walkable without any one shape being closed. When no player exists, cells inside a closed shape or geometric wall loop are open, and so are clear cells the exterior flood cannot reach. Door openings are removed from every collinear wall record, so doors are passable. Legacy stair treads are not walls; the two long side rails remain solid while the short ends stay open. A stairwell contributes side rails for every flight that crosses the floor, including flights of a stairwell stored on another floor's Level, so a flat-floor route cannot cut sideways across an open-plan upper flight.
- Hovering in play mode draws the nav cell as a green-bordered square when walkable, and a muted red border when blocked. It also draws the planned 3D route from the player through any queued waypoints to that cell. After executing, the remaining route fades by elevation while the player walks.
- A* uses 8-way movement and forbids diagonal corner cutting; each grid link must also keep the player radius clear of the wall spans. Every floor is built on the same world-aligned 8-unit grid, so cross-floor points line up. The raw cell chain is line-of-sight filtered, then each corner is rounded with its own adaptive quadratic arc, trying the widest arc that keeps every sampled segment clear. Door crossings are centred by warping a window of the filtered route toward the door axis, then inserting the exact centre point. Preview and execution use the same smoothed route.
- The player turns toward each next waypoint as it moves. There is no turning-circle arc.
- `C` recentres on the player's current floor at 100% zoom and clears the manual floor view. `Esc` stops the player. `P` returns to editing. The player position, heading, and non-integer `z` are saved in the level.

## Stairwells

A `Stairwell` is one procedural 3D volume from `low_floor` to `high_floor`, stored once on `low_floor`'s `Level`. It holds 1 to 4 flights and `flight_count - 1` intermediate landings. A flight is a rect, a climb direction, a step count, and `z_low -> z_high`; a landing is a rect and a `z`. Floors are whole numbers and landings sit at the fractions between them, so a two-flight switchback lands at `1.5F`. `level_stairwell_valid` enforces the minimum run/width, monotonic elevations, matching landing elevations, and the odd `landing_count` invariant.

- Preset authoring: the Stairs panel chooses From/To floors, `Straight` / `L-Turn` / `U-Switchback`, North/East/South/West, and a clockwise/counterclockwise turn side. One box drag generates the whole layout. The L-Turn places its corner landing at the high end of the climb, on the side opposite the turn; the U-Switchback splits the remaining run into two parallel half-width flights around a full-width half landing.
- Chain authoring: each drag becomes a flight. `stairwell_build_chain` creates the minimal enclosing landing between consecutive flights, expands it outward along the exit direction when the flight edges are collinear (a split straight flight or parallel U-switchback), and splits elevation evenly (`z_k = low + (high - low) * k / flight_count`).
- Editing: Select can pick, move, lock, or delete a stairwell from any connected floor. Dragging any flight or landing edge resizes that component in place with snap support and commits the owning floor. The inspector's From/To changes rescale the elevations and move the record between owning Levels. **Flip Climb** reverses the same volume; **Mirror Turn** mirrors every rect across the stairwell's cross-axis centerline.
- Rendering: `draw_stairwell` maps each climb direction to the existing tread helper (`North` = vertical, faint at `max.y`; `South` = vertical, faint at `min.y`; `East` = horizontal, faint at `min.x`; `West` = horizontal, faint at `max.x`), draws the two closed side rails, and in edit or play-debug adds the climb chevron, landing border, elevation label, and floor-pair badge. Selected components get corner handles.
- The shipped RE2 library levels carry two stairwells on the top-right switchback: `1F <-> 2F` on `re2-library-1f.lvl` and `2F <-> 3F` on `re2-library-2f.lvl`. Each is a two-flight U-switchback with flights at `x 312..328` and `x 328..344` and a landing at `(312, -152)..(344, -128)`, at `z 0.5` and `z 1.5` respectively.
- Legacy `stair_flight` and `teleport` records still load and save in `ink-level 4` for backward compatibility. Legacy `stair_connector` lines are accepted and skipped, so an old file opens cleanly, but the editor does not author, render, select, or route over them.

## 3D map view

`V` (or **View -> 3D View**) toggles between a top-down orthographic projection and a perspective orbit view of the same world. The same toggle is available as a `2D | 3D` pill in the canvas's top-left corner. `src/view3d.c` owns the camera basis, perspective/orthographic matrices, near-plane clipping, and ray picking; `src/render3d.c` owns the sokol_gfx shader, depth-tested opaque pipeline, alpha pipeline, and dynamic vertex upload. ImGui keeps drawing the editing overlays, labels, handles, routes, reticles, and HUD on top.

- **Camera:** the target stores `(x, y, floor_z)`; rendering multiplies `z` by a floor spacing (default `64`, adjustable `24..160`). Left/right-drag orbits, middle-drag pans, Shift+middle-drag raises/lowers the target floor, and the wheel zooms. `F` fits every loaded floor, `R` resets the default yaw/pitch, and `[` / `]` change spacing. In Play mode, `C` centers on the player and the camera follows the live walk unless the user is orbiting or panning.
- **Rendering:** the world is rebuilt every frame into one vertex buffer. Floors use the nav grid's open cells as solid decks (so atriums are natural cutouts), normal walls extrude to the cutaway wall height with doorway cutouts and lintels, detail walls become low balustrades, white door panels swing toward the player, and stairwell flights/landings/rails are solid 3D geometry. A single key/fill/hemisphere shader lights everything; the opaque pass writes depth and the alpha pass handles floor cross-fades, onion skins, and the route ribbon. The player is a lit purple capsule with a white heading visor.
- **Overlays:** the active 3D route draws at full glow on its floor or stair band with a faint x-ray under-pass, numbered waypoints keep their Dracula colours with vertical stems, and the player is an oriented 3D chevron with an elevation ring. A green nav-cell reticle or cyan stair diamond previews the pick.
- **Complete RPD map:** all three floors form exactly one walkable component. The 10 MapGenie Claire A connections are procedural stairwells stored on 1F (Main Hall west/east, West lower, East lower, Fire Escape, Boiler/Roof) and 2F (West upper, Library, East upper, Roof/Balcony). Every room label is reachable from 1F Main Hall; legacy 2D stair records are gone.
- **Input:** a hidden floor's plane and its route/waypoints are omitted; the floor-tab checkboxes toggle visibility in 3D. Drawing tools are view-only in 3D (`1..6` report `Switch to 2D view (V) to edit`). In Play mode, a ray is cast from the cursor; the closest valid hit among landings, exact sloped flights, and flat floor planes is passed through `resolve_endpoint_3d`, so a click can queue a waypoint at any elevation and a double-click walks the 3D route. `F`, `G`, `P`, `Space`, `Esc`, `D`, `H`, and `Ctrl+S` keep their usual meaning.

## Tool options in the left panel

Below the six tool buttons and the Q lock row:

- Grid size: combo 4, 8, 16, 32; default 8. A Snap toggle, default on. A Show grid toggle, default on. A Snap objects toggle, default on. The Grid display section has an opacity slider (0 to 1, default 0.18) and a colour picker (default `#333b45`).
- Select: a **Marquee next drag** checkbox (same as pressing M), a **Mode** combo with Full (default) and Partial, and a hint that a wall corner drags to resize.
- Line: a hint.
- Rectangle: a hint that overlapping rectangles union, while a rectangle fully inside another stays separate.
- Door: a hint and a door width slider from `DOOR_MIN_WIDTH` to 200, default 10. New doors are 3 px thick.
- Stairs: **Preset** / **Chain** mode buttons, From/To floor combos, layout buttons, a North/East/South/West climb combo, a turn-side button for the turned layouts, a steps slider (4 to 32, default 13), a landing depth slider (8 to 48, default 16, Preset only), a falloff combo, and min/max opacity sliders (default 0.00 / 0.68). Chain mode shows the draft flight count, **Finish stairwell**, and **Cancel draft**. New stairwells default to Straight, North, clockwise, 13 steps, landing 16, Smooth falloff.
- Label: a size slider from 8 to 48.

There is no Fill palette.

## File menu and persistence

- New: `level_init`, `history_reset`, clear selection, fit, path `levels/untitled.lvl`.
- Open: modal with a path input plus a small clickable list of `levels/*.lvl`. On load success, history_reset, clear selection, fit. On failure, show the error in the status strip and keep the current level.
- The save format is `ink-level 4`. A level may carry one `player x y heading [z]` record (the fourth field is written only when `z` is non-integer), any number of `stairwell` records, and the legacy `stairs`, `stair_flight`, and `teleport` records. Teleport records still load and save with the format, but the editor does not draw, select, edit, or play them. The shape record keeps its fill column but writes 0, and the door record keeps its colour column but writes 0. A loaded fill or door colour is ignored. Room records from version 1 to 3 are read and skipped. Legacy stair records keep the optional trailing fade-end flag, falloff, and faint/bright opacities; omitted values load with the linear 0.18/0.68 defaults. A `stairwell` line writes `low high preset fade min max flight_count` followed by eight fields per flight (`x0 y0 x1 y1 dir steps z0 z1`) and five per landing (`x0 y0 x1 y1 z`). Legacy `stair_connector` lines are skipped. Version 3 files still load; `stair_flight` and `stairwell` records require version 4.
- Save writes to the current path. Save As opens a path modal with the current path prefilled and lists `levels/*.lvl`. Report success or the error in the status strip.
- `Ctrl+S` saves, including in play mode, and never toggles Snap. `Ctrl+Shift+S` opens Save As, `Ctrl+O` opens the Open modal.
- `Ctrl+Z` undo, `Ctrl+Shift+Z` or `Ctrl+Y` redo, disabled while a drag is active.

Use `igInputText` with a stable `char` buffer in the editor. Do not use native file dialogs.

## Undo

`History` stores whole-level snapshots. The UI commits after each completed mutation: add wall, close chain, add or join a rectangle, place a door, add a label, commit a stairwell (on its owning floor), delete, and a finished drag or inspector edit. Do not commit every mouse move. Undo/redo records the eight pool counts. If any count changed, the selection clears. If counts are equal, it prunes invalid references.

## Keyboard summary

1 to 6 tools, Up/Down changes floors in edit mode and wraps 3F to 1F and 1F to 3F, `Q` toggles the lock that keeps the drawing tool (and keeps the Line tool through `Esc`), `L` lock/unlock the selection, `M` arm the next marquee, `P` play mode, `D` toggle stairwell guide debug drawing in play mode, `C` recentre the player, `N` toggle the nav-cell overlay in edit mode, `Ctrl+A` select all, `Ctrl+D` duplicate, `Delete` cut the marked sections and delete selected objects, `Shift` plus click add to selection, `Ctrl` plus click toggle, drag a box on empty canvas to marquee (Full selects whole walls and objects; Partial marks sections), drag a wall corner or edge to resize, `Esc` cancel/deselect/drop a stairwell draft, `Enter` close a chain or finish a stairwell draft, `Backspace` undo last chain wall or last draft flight, `F` fit, `G` toggle grid, `S` toggle grid snapping, `Shift+S` toggle object snapping, `Ctrl+Z/Y` undo/redo, `Ctrl+S/O` save/open, `H` help.

## Acceptance checks

The UI owner must verify these on the real X11 window and report the commands and screenshots:

1. `./fibs build` builds with no warnings from `src/`.
2. Load a legacy level with fills, a room polygon, and a coloured door. Screenshot shows faint walls, a white door, and a black interior. Save it and confirm fill 0, door colour 0, and no room record.
3. Press 1 to 6 and confirm one tool button lights per key and key 7 changes nothing. Confirm there is no Link tool.
4. Draw two overlapping rectangles. The saved level has one shape with exactly the boundary walls, no interior lines, and the union area.
5. Reload that saved level and compare every wall record.
6. Hover a wall with the Door tool and confirm the ghost. Click and confirm a white door at the panel width and projected point. Confirm the next click does not add a door.
7. Hold Q while placing a door and confirm the tool stays for the next click.
8. Select Stairs, choose U-Switchback with the shipped East Storage box, and drag it. Confirm the preview shows two flights, a landing with a `1.5F` label, and a `1F<->2F` badge; confirm the saved `stairwell` line is valid and reloads identically.
9. Repeat with L-Turn and Straight, and with East/South/West climb directions. Confirm each turns the expected way.
10. Switch to Chain mode and drag two flights at 90 and 180 degrees. Confirm the connecting landing is generated and the elevation splits `0.0 -> 0.5 -> 1.0`; press Enter and confirm the inspector opens on the new stairwell.
11. Select the East Storage stairwell on 1F, 2F, and 3F. Confirm it draws crisp treads, side rails, `1.5F` / `2.5F` labels, and `1F<->2F` / `2F<->3F` badges; drag a flight edge and confirm only that flight resizes. Try **Flip Climb** and **Mirror Turn**, then undo.
12. Enter play mode and cross-fade 1F to 3F. Confirm 1F fades `1.0 -> 0.5 -> 0.0` while 2F fades in, then 2F fades out while 3F reaches `1.0`; the floor HUD shows `1.5F` / `2.5F`; the active stairwell stays fully visible.
13. Click the `1.5F` mid-landing and double-click. Confirm the player stops at `z = 0.5` with both floors at `0.5`, then walk up to 3F or back down to 1F. Repeat from `2.5F` down to 1F.
14. Save (`Ctrl+S`), reopen, and confirm all 3D stairwells, the player `z` (when mid-stair), and every legacy record round-trip.

`tools/verify_stair_smooth.sh` builds without warnings, then runs six walks on a temporary copy of the shipped levels: `1F -> 3F`, `3F -> 1F`, `1F -> 1.5F` stop, `1.5F -> 3F`, `1.5F -> 1F`, and `2.5F -> 1F`. It checks zero 2D position jumps, zero elevation jumps, zero heading snaps, and exact `(x, y, z)` target arrival. `tools/trace_stair_path.py` additionally checks continuous monotonic `z`, cross-fade weights that sum to one (both `0.5` at the mid-landings), and clockwise U-loops forward / counterclockwise reverse with no opposite-direction kink. `tools/verify.sh` screenshots go to `/tmp/ink-ribbon-six-*.png`. Do not commit them.
