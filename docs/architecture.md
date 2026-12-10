# Level editor architecture

## Problem

The editor must draw floor-plan style maps as white lines on a black canvas. The
map is built from orthogonal wall outlines, rectangles that union into one
outline, white doors that live on a wall and slide along it, text labels, and
stairs with an adjustable direction, step count, and fade end. Everything is
editable and deletable, and nothing is filled or coloured. The implementation is
C with sokol for the window and Dear ImGui for the UI. An earlier design had a
welded wall graph with vertex pools, generational handles, cycle walking, and
wall sliding. That is a CAD kernel for problems the request does not have. The
editor needs to create, edit, and delete objects, not to maintain a topological
graph under arbitrary wall edits.

## Shape

One pointer-free `Level` document of eight typed pools: shapes, walls, doors,
labels, legacy 2D stairs, teleports, legacy stair flights, and procedural 3D
stairwells (`Stairwell`). Every pool has a fixed capacity and a live count. A
whole document copy is a struct assignment, which makes snapshot undo and
load-after-validate trivial.

A shape is one drawn wall loop: a `Shape` record with a closed flag, plus the
walls that belong to it. Walls stay independent axis-aligned segments with a
monotonic `WallId` and a `ShapeId`. Wall order inside a shape is the order the
walls were added, so the loop polygon is a traversal, not a second geometry
copy. The Rectangle tool adds its four walls in loop order. A Line chain that
returns to its start closes automatically, and `level_load` promotes any saved
shape whose walls form one loop to closed, so line rooms behave like rectangle
rooms for hover, union, and navigation. A rectangle fully inside an
existing room is kept as a new nested shape rather than unioned; the union writes
its loop in traversal order. There is no vertex pool: corners meet because the
Line tool starts each segment at the previous endpoint, and a reshape carries
every endpoint that coincides with the moved line. A corner drag groups the
coincident endpoints by coordinate in `level_move_vertex`, moves the grabbed
group, and carries each vertex that must follow along its wall's axis so every
wall stays orthogonal and the outline stays connected. `level_add_wall` rejects a
zero-length or non-orthogonal segment, so every stored wall is drawable and
every door host has a well-defined axis.

Doors store `{ WallId wall, float t, float width }`. `t` is the centre parameter
from 0 to 1. The thickness is the `DOOR_THICKNESS` constant for every door, and
the colour is always white. `level_set_door_span` clamps the span to the host
wall. Deleting a wall deletes its doors in the same operation, so a door never
points at a dead host.

Labels and stairs are independent placed objects. The stair footprint is an
explicit min-corner box, so its edges can be dragged, and `dir`, `steps`, the
fade-end flag, the falloff curve, and the faint/bright end opacities are stored
fields rather than derived UI state.

A teleport half is a rectangle, a positive shared `link`, and a `green` role.
Both floors of a pair carry the same link but opposite roles. The editor keeps
the records for the file format, so they load and save unchanged. It does not
draw, select, edit, or play them: there is no teleport trigger in play mode and
no inspector row. Each floor stores its own halves, so a link may span floor
files. Every object also carries a session-only
`locked` flag; it is not serialized, but it rides along with the object through
array shifts and undo snapshots. Older stair records omit the last three,
so they load with the linear 0.18/0.68 default.

Undo is a ring of `Level` snapshots in `History`. The UI commits one snapshot
per completed gesture. Command deltas would need a correct inverse for every
mutation, and cascade deletes are exactly where inverses are hard. Snapshot undo
needs none.

The core (`geom.*`, `level.*`) includes no sokol or ImGui header, so it is
tested headlessly. `main.c` owns the sokol lifecycle. `editor.*` owns UI state,
gestures, and drawing. The split is enforced by `fibs.ts`: `test_level` depends
only on the `ink-core` library.

## Rectangle union

A shape stores its outline, not the rectangles that formed it. Adding a
rectangle finds the newest overlapping closed shape and calls
`level_union_rect`. The union collects every x and y coordinate in the shape
polygon and the rectangle, which cuts the plane into cells. A cell is wholly
inside or outside the union, so one point-in-polygon test per cell is exact.
The boundary is every cell side whose neighbour is empty, merged into maximal
runs and chained into one loop. Interior lines cannot survive, because an
interior shared side has occupied cells on both sides. A rectangle that only
shares a corner leaves two 4-disconnected cell sets, so it is rejected as
disjoint and starts a new shape.

The union replaces the shape's walls and keeps the shape id. Doors are captured
by world centre, width, and axis before the walls go, then re-hosted onto the
matching new wall. A door on a wall that survives keeps its exact centre. A door
on a wall that becomes interior is dropped and counted. The union is ordinary
walls when saved, so the level format did not change.

## Floors

The reference building is three complete `Level` documents. The active floor
stays in `Editor.level` so every existing edit path keeps one document; the
other floors live in `Editor.floor_levels[]` and are swapped in when the 3F /
2F / 1F selector is clicked. Each floor has its own `History`, so an undo can
never restore a snapshot from another floor. The selector is a canvas overlay,
so it is clickable in edit and play mode, and canvas input is skipped while the
pointer is over it. In edit mode each tab also carries an onion-skin checkbox.
`Editor.onion_floor` holds at most one floor; `draw_onion_skin` reads
that floor's `Level` before the active level and scales every wall,
tread, door, and label by `Editor.onion_alpha`.

A second, independent skin comes from an external file. `editor_load_onion_image`
decodes it with stb_image and uploads an RGBA8 texture; `draw_image_onion` fits
that texture inside `level_bounds` of the active floor and draws it below the
floor skin. The fitted rectangle is captured at load time in
`Editor.image_onion_fit`, so later drawing that grows the level bounds does not
move the skin. `image_onion_offset` and `image_onion_scale` apply a world-space
translation and a uniform scale about the fitted centre; the Reset control
zeroes them. Transform mode maps a canvas left-drag to the offset, Ctrl-left-drag
to detaching and moving the scaling pivot, a corner-handle drag to uniform
scaling around that pivot, and the wheel to scaling around the same pivot. The
default pivot is derived from the image centre, so it follows translation until
the user detaches it. The image has its own opacity, show toggle, and
path, so one image and one floor skin can be visible together. Both skins are
edit-mode only.

The three files use one world coordinate system. `tools/trace_1f.py` traces the
1F plan at its own screenshot resolution, and `tools/trace_2f.py` traces 2F;
both apply the measured registration. The 1F trace steps diagonal and
rounded reference corners with axis-aligned runs. It keeps the two west
stairwell rectangles shared with the other floors as transparent stair records,
and restores the missing wall span under every coloured reference door bar so a
visible white door sits in each doorway. Hidden openings cover the few passages
the reference draws with no bar. The measured registrations
are `3F = 1F - (83, 121)` and `3F = 2F - (140, 121)`. The west
stairwell, the main-hall flights, the library stair, and the east stair
therefore share world rectangles across floors; the core tests assert those
overlaps.

A legacy 2D stair run is ordinary walkable geometry; walking over its treads
alone never changes floors. Floor-to-floor travel is authored with procedural 3D
`Stairwell` records, serialized as
`stairwell <low_floor> <high_floor> <preset> <fade> <min_a> <max_a> <flight_count>`
followed by eight fields per flight and five per landing inside `ink-level 4`.
A stairwell is one continuous volume from `low_floor` to `high_floor`
(`low_floor < high_floor`) and is stored once on `low_floor`'s `Level`, so both
floors always agree and there is never a mismatched half-pair.

Each flight is a rectangle, a climb direction (`North`/`East`/`South`/`West`),
a step count, and a `z_low -> z_high` elevation span. Floors are whole numbers
(`1F = 0.0`, `2F = 1.0`, `3F = 2.0`); intermediate landings sit at the fractions
between them (`1.5F = 0.5`, `2.5F = 1.5`). `landing_count == flight_count - 1`,
each landing elevation equals the preceding flight's `z_high` and the next
flight's `z_low`, and the connected chain must climb monotonically.

`stairwell_build_preset` generates the whole volume from one bounds rectangle:
`Straight` (one flight), `L-Turn` (two flights around a corner landing), or
`U-Switchback` (two parallel flights around a full-width half landing). The turn
side picks clockwise or counterclockwise, and all four climb directions are
supported. `stairwell_build_chain` takes 1 to 4 dragged flight boxes and
auto-generates the minimal enclosing landing between consecutive flights
(expanded outward along the exit direction when the edges are collinear), with
elevation split evenly across the flights. `stairwell_flip_direction` reverses
the same volume and `stairwell_mirror_turn` mirrors it across its cross axis.

`stairwell_centerline_3d` derives an ordered 3D centerline: each flight runs
from its low center to its high center, and each landing turns 90 or 180 degrees
with a quadratic Bezier corner rounded inside the landing rect inset by the
player radius, at constant `z`. `stairwell_query_point` returns the exact
elevation under a 2D point plus the normalized arc-length parameter, so the
runtime can tell 1.5F from 2.5F when two stacked stairwells share a footprint.
`stairwell_sample_range_3d` walks that centerline forward or backward and emits
points carrying their continuous `z`.

The shipped RE2 library levels carry two stairwells on the top-right switchback:
`1F <-> 2F` on `re2-library-1f.lvl` and `2F <-> 3F` on `re2-library-2f.lvl`.
Each is a two-flight U-switchback with flights at `x 312..328` and `x 328..344`
and a landing at `(312, -152)..(344, -128)`, at `z 0.5` and `z 1.5`
respectively. Legacy `stair_flight` and `teleport` records still round-trip for
backward compatibility. Legacy `stair_connector` lines are accepted and skipped
so an older file loads cleanly, but the editor never authors, renders, or routes
over them.

`draw_stairwell` renders every flight with the existing `stair_treads` helper
(direction and fade end derived from the climb direction), crisp side rails, and
in edit or play-debug a climb chevron, landing border, `1.5F` / `2.5F` label, and
a `<low><-><high>` badge. A selected stairwell is outlined in the selection
accent with corner handles on every resizable flight and landing. Edit mode
draws every stairwell visible on the active floor. Play mode draws the active
stairwell at full opacity so the steps never wash out during a cross-fade.

The procedural Stairs tool (key `5`) replaces the old 2D stair creation tool.
Preset mode chooses From/To floors, layout, climb direction, turn side, steps,
landing depth, and fade, then drags one box. Chain mode drags one flight at a
time, auto-detects its climb direction from the drag vector, and shows the
auto-generated landings live; `Enter` commits, `Backspace` removes the last
flight, and `Esc` cancels the draft. The inspector edits From/To floors (moving
the record cleanly between owning `Level`s), Flip Climb, Mirror Turn, each
flight's direction/steps/elevation, each landing's elevation, and the fade and
opacity controls. Legacy 2D `Stairs` objects still load, draw, select, and save.

The player marker is owned by one floor (`Editor.player_floor`) and stored only
in that floor's `Level`. `Editor.player_z` is the continuous elevation, and the
owning floor is always `floor_of_z(player_z)` (nearest whole floor). Switching
the viewed floor only swaps documents; it does not copy or move the player.
While a walk crosses a half floor, `sync_player_floor_owner` moves the single
marker into the arriving document at the exact position, heading, and `z`, with
no jump. A manual floor-tab click in play mode sets `view_manual_floor`, so that
floor is shown cleanly at full opacity; double-clicking to walk or pressing `C`
clears it. In play mode a click on a floor that does not own the player sets a
cross-floor target there instead of refusing the click.

Navigation uses the player as the walking seed. `nav_build_at` clears cells by
the player radius using the per-build door centroids, then floods from the
player's cell across connected clear cells, so a room assembled from several
open Line and Rectangle shapes is one navigable region even when no individual
shape loop encloses it. This also covers rooms whose rectangle edges were
replaced by line segments. With no player marker, the grid precomputes each
shape's loop polygon and bounding box once, then floods clear cells from its
border and opens anything the exterior cannot reach, in addition to closed
shapes and geometric loops. That enclosed region is what lets the first
placement click go inside a hybrid room built from several open line and
rectangle shapes.

Each build stores the union of its solid wall spans and stair rails in
`NavGrid.solid_segs`, with a completeness flag and a size cap. `nav_line_clear`
first tests that list with a bounding-box early-out plus an exact crossing and
distance check, then walks the grid with an exact 2D DDA that steps both axes
through a cell corner instead of mistaking the touched corner cell for a
blocked interior. When the list overflowed, the old per-wall scan is the
fallback. `nav_segment_uncrossed` is the zero-clearance crossing-only cousin
used by same-side snapping. After the link graph is built, one BFS pass labels
`NavGrid.component[]`; `nav_cell_component` and `nav_cells_connected` make
reachability an O(1) question for snapping, A*, and the cross-floor planner.
`nav_nearest_open_cell_clear` ranks nearby open cells by component and by
whether the line to them crosses a wall, so a blocked query never snaps into
the room on the other side of a divider.

Edges are built once per pair: each cardinal edge sets both facing bits, and a
diagonal requires both of its cardinal halves plus a clear diagonal test. A*
uses a generation counter for O(1) per-query initialisation and an indexed
binary min-heap with decrease-key, so a lazy duplicate push can no longer
overflow the heap. A component mismatch returns no path immediately.

The grid is cached per floor. `cached_floor_nav` builds each loaded floor with
the player marker cleared, so the result depends only on geometry; a tab switch
or a handoff copies the finished grid. Every floor uses `nav_build`, which snaps
its origin to a cell multiple: the cell centres are `8k + 4` on every floor, so
cross-floor points line up without a shared union origin that could shift when
one floor is edited. A geometry edit invalidates only that floor's entry, and
undo, redo, New, and Open clear the cache.

A cross-floor target and its route are `Editor` state. `CrossTarget` holds a
present flag, a floor, a 2D position, and a `z`. `player_path` carries the
points, and the parallel `player_path_z`, `player_path_floor`, and
`player_path_sw` arrays tag each point with its continuous elevation, nearest
floor, and stairwell reference. Nothing is written to a level, so a route never
enters an undo snapshot.

Routing uses one unified 3D Dijkstra planner (`plan_unified_route_3d_raw`) for
single-floor, cross-floor, mid-stair, and multi-floor waypoint paths:

- `resolve_endpoint_3d` classifies any start or target point as mid-stair on a
  loaded `Stairwell` (inside a flight or landing whose elevation is within
  `0.55` of the viewed `z`, with `s` strictly inside `(0.02, 0.98)`) or as a
  walkable flat `NavGrid` cell on `floor_of_z(view_z)`.
- The graph nodes are `START`, `GOAL`, and `(LOW(si), HIGH(si))` for every
  loaded stairwell. Each mouth node is the stairwell mouth point `4` units
  outside the flight, snapped to the nearest open nav cell on its floor.
  Flat-floor edges use `nav_cells_connected` (O(1)) with a Euclidean
  lower-bound prune before `nav_path_length`.
- Stairwell edges traverse the 3D centerline in either direction (or any
  sub-range `[s0, s1]` for mid-stair starts and goals) at cost
  `3D_length + hop_penalty`. Stacked stairwells stay disjoint because their
  `[low_floor, high_floor]` intervals do not overlap.
- `stairwell_sample_range_3d` emits exact interpolated `Vec3` points carrying
  their continuous elevation. Flat nav pieces are then rounded once each by
  `nav_round_polyline_ex` with the stairwell mouth vertices pinned; the
  already-smooth stairwell arcs are copied verbatim.
- Runtime playback in `update_player_step` advances by 3D scaled step length
  `v3_dist_scaled(cur, next, STAIRWELL_STORY_HEIGHT)` and interpolates position
  and `z` together. `sync_player_floor_owner` moves the marker whenever
  `floor_of_z(player_z)` changes, so `z` walks smoothly through
  `0.000 -> 0.500 -> 1.000 -> 1.500 -> 2.000` with no tripwire, hold flag, or
  jump. When the final point is reached it clears the route and reports
  `Target reached`.

`Space` pauses play mode. While paused the frame loop skips `update_player`,
`update_stair_lock`, and `update_camera`, so the player, the cross-floor route,
and the camera pan freeze; the path, path index, target, waypoints, and floor
state are untouched, and canvas clicks are ignored. Pressing `Space` again
resumes the same step; leaving play mode clears the pause. `Esc` clears the
active route, its target, and the queued waypoints, and also leaves the pause,
so clicks can immediately place waypoints again.

`draw_player_path` draws the remaining route as one continuous 3D polyline.
Each segment's opacity fades with its vertical distance from the viewed `z`
(full within `0.55` of a floor, zero at one full floor away), so a route up the
stairs fades in and out smoothly instead of being clipped at a floor boundary.
Waypoints fade the same way by `|waypoint_z - view_z|`. When the player is
between two floors, `draw_play_floors_crossfade` draws the lower floor at
`1 - frac` and the upper floor at `frac`, with the active stairwell at full
opacity on top. The floor selector blends both tab highlights and shows a
`1.5F` / `2.5F` elevation pill while a cross-fade is in progress.

Pressing `C` returns to the floor that owns the player when another floor is
viewed, pans to the player, and animates the camera to 100% zoom.

`OnionSkin` in `Level` stores the image path, show flag, opacity, move offset,
scale, frozen fit rectangle, checked floor index, and floor opacity. The editor
copies its live fields into the active floor before saving and before switching
away, then restores them when that floor becomes active again. `level_save`
writes optional `onion_image` and `onion_floor` records and `level_load` reads
them back, so reopening a level restores both overlays.

Reference linework that is not a collision boundary - balcony rails, counters,
shelving - is stored as a detail wall: an optional trailing `1` on the wall
record. The editor draws and edits it normally; `nav_build` skips it, so a
railing adds visual detail without sealing a route.

The reference has open passages that are not white door bars. A door record may
carry a sixth `hidden` field; the nav grid cuts the wall there, but the editor
neither draws nor hit-tests it. Visible doors omit the field or write 0, so old
files still load.

## Fixed interaction choices

The shipped UI has six tools: Select, Line, Rectangle, Door, Stairs, and Label,
on keys 1 to 6, with Select as the default. A completed drawing action returns
the tool to Select unless the Q lock is on. The Q lock row in the left panel
shows the locked state. `Esc` keeps a locked drawing tool active. One action is
a closed chain, a completed rectangle, a placed door, a placed label, or a
committed stairwell (or one flight of an open chain draft). An open chain is not
an action. The Teleport authoring tool was removed and its editor surface is
gone: the editor does not draw, select, edit, or play teleport records. The old
Flight and Link tools were replaced by the procedural Stairs tool; legacy
`StairFlight` and `StairConnector` records still load (connectors are skipped).

The Rectangle tool follows the Snap setting on press, preview, and release.
The Door tool replaced the
marquee and context menu: the wall under the pointer projects a snapped centre
and draws a ghost bar at the panel width, and a click places the door. The
Stairs tool replaced the marquee box: a drag becomes a run with the panel's
direction, steps, and fade end, and the fade end is saved.

Selection is UI state in `editor.c`, not part of `Level`. It is five bounded
per-kind sets plus a primary reference: walls, doors, labels, stairs, and
stairwell references. Walls are selected as edges, and
hitting a wall selects that edge; clicking inside a closed shape selects all of
its edges. Shift-click adds, Ctrl-click toggles, a box replaces or adds, and
Delete removes every selected object in one snapshot. Full marquee mode is the
default and selects whole walls and objects. Partial mode skips
whole walls and instead marks the crossed part of each wall as a canonical
`Span` list, so Delete cuts every marked section through
`level_cut_wall_span` in that same snapshot. Full mode selects every wall the
box touches as a whole object. Both modes count a wall lying exactly on a box
edge as inside, so a box drawn from the level bounds does not drop the outer
walls. `Ctrl+A` selects every object on the floor without any box at all. A drag
has two modes. When
the selection is edges that are not exactly a whole shape, `GESTURE_RESHAPE`
slides each selected edge along its own normal through `level_slide_edges`, so
corners between two selected edges take both axes and unselected neighbours
stretch. When the selection mixes kinds or is exactly a whole shape,
`GESTURE_MOVE` translates the selected walls with `level_move_walls` and moves
labels and stairs. `GESTURE_VERTEX` starts within 7 screen pixels of a wall
endpoint and calls `level_move_vertex` on each drag step. A door stores a wall id and a normalized position, so it
follows its host wall and cannot be translated independently.

Snap applies to initial tool placement, rectangle draws, stairwell boxes,
reshaping, stairwell flight/landing edge resizes, and label, stair, door, and
group drags. New geometry uses `draw_snap_point`, which runs
object targets first and the grid second; a continuing line uses
`draw_snap_line_point` so only its free axis snaps and the run stays orthogonal.
Group drags snap from the primary object's anchor so relative spacing is
preserved. The Snap checkbox, Snap objects checkbox, and grid size remain user
controls; `S` toggles grid snap and `Shift+S` toggles object snap. A small
Dracula-purple dot draws at the live snap point whenever a drawing tool is
active and either snap toggle is on.

## Alternatives rejected

- Rectangle list as canonical geometry. It keeps each rectangle as editable
  geometry, but every Select reshape and every wall delete would desync the
  list from the outline, so the shape would have two sources of truth. The
  outline is the observable object, so it is the model.
- Orthogonal polygon clipping. It is exact but needs vertex classification and
  edge stitching code that the cell decomposition replaces with one occupancy
  grid.
- Welded vertex graph and generational handles. It makes connectivity
  structural and survives arbitrary wall sliding. It also adds a vertex
  invariant, stale handle repair, and cycle extraction. The shape pool keeps
  walls as segments and adds one invariant (wall to shape), one ordered
  traversal, and one cascade.
- Command-delta undo. More code, more inverses, no benefit at this document
  size.
- A link id or grouped link record. It would need a new record type and a save
  format change. Two one-way `StairFlight` records already express the link, and
  each side stays editable on its own floor. The inspector derives the reverse
  side by swapped floors and matching gate points, so no stored mate reference
  can go stale. The same rule covers a switcher pair whose two records share
  one gate.

## Tradeoffs

- Fixed capacities (512 shapes, 512 walls, 256 doors, 128 labels, 64 stairs, 64 teleports, 64 stair flights, 32 stairwells) are
  enough for a floor plan and keep the format and snapshots simple. Capacity
  failure is reported in the status line.
- The union loses which rectangles formed a shape. The outline and the area
  are what later edits and the file format need.
- A union that removes a wall removes its doors. The count is reported.
- Selection is a bounded set per object kind plus a primary reference. It is
  cleared when an undo changes pool counts, and the counts include stair
  flights and stairwells, so indices never retarget silently.
  Doors keep stable wall IDs, so no generational handles are needed.
- `./fibs test` covers the pure core only. Canvas behavior is proven by driving
  the real window and screenshotting it.
- `nav.c` is core code: an 8-unit grid, door-aware wall clearance, 8-way links
  with no corner cutting, A*, door-centre portals, and route smoothing (line-of-sight
  filtering plus per-corner adaptive quadratic Bezier arcs sampled into dense
  waypoints). Grid links keep the player radius clear of the real wall spans.
  Door crossings are centred by warping a window of the filtered route toward
  the door axis and inserting the exact centre point, with a perpendicular
  approach/exit fallback when the crossing remains far off centre. Queued
  waypoints carry a random Dracula palette colour; each numbered square and the
  route leg feeding it share that colour. `N` in edit mode draws open nav cells
  as 50% cyan fills with cyan borders. The player record lives in
  `Level`, so bounds, save/load, and undo snapshots carry it. The editor owns the
  movement state, turning/pivot rule, play-mode camera, cross-floor target and
  stairwell route, and the Krita-sourced sprite texture.

## Synthesis decision

The base is the shape document above. The earlier design carried painted room
polygons and shape fills; the empty look deleted both rather than keeping a
colourless copy. Rectangle union came from a later request. The two candidates
were a stored rectangle list and an outline rebuilt by clipping. The rebuild won
because the outline is what every other feature already uses: hit testing, edge
dragging, save and load, and door hosts. The cell decomposition made the rebuild
small, exact, and easy to test, and the door re-host rule kept doors on walls
through the rewrite. The evidence is in `README.md`, `docs/editor-ui-spec.md`,
and `tools/verify.sh`; the stair path shape is checked by
`tools/verify_stair_smooth.sh` and `tools/trace_stair_path.py`.
