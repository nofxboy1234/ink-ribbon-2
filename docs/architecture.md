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

One pointer-free `Level` document of seven typed pools: shapes, walls, doors,
labels, stairs, teleports, and stair flights. Every pool has a fixed capacity and a live count. A whole
document copy is a struct assignment, which makes snapshot undo and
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

A stair run is ordinary walkable geometry. Walking over its treads alone never
changes floors. The top-right stairwell adds an explicit `StairFlight` layer on
top of the tread rectangles: a directed segment with a `from` floor state, a
`to` floor state, a handoff gate, a required travel direction, and an `exit`
arrival point. Each record lives in the document that owns its `from` state. A
`mid` flag represents the half landing between a floor and the one above it, and
`Editor.player_mid` records that the marker is on that landing. The shipped
levels no longer use a mid flag. They carry two Link pairs on the top-right
stairwell, all on one shared gate: the 16 by 8 box across the top of the right
run where the floor switcher sits. Pair A joins 1F and 2F, pair B joins 2F and
3F. The upward records point south and the downward records point north. The
1F record, the two 2F records, and the 3F record all share that gate box, so the
2F document carries a southbound record up to 3F and a northbound record down
to 1F. The old switchback records are gone, and the four half-landing presets
stay for files that still carry them. The gate is a switcher, not a run-end
box: `stair_flight_is_switcher` recognises a full-floor record whose entry
centre sits on the top edge of a vertical run.

The player can walk onto any tread, stop, turn around, or walk back out; only
reaching the gate while moving in the record's direction changes the floor
state. The direction check is what separates the two records on the shared 2F
gate: a southbound step picks the record up to 3F and a northbound step picks
the record down to 1F.
An unplanned crossing keeps the player at the gate and builds the walk out on
the new floor; a legacy standalone record still moves the player to its `exit`.
A planned cross-floor route also keeps the player at the crossing point and
walks the appended exit on the new floor, so the floor change never moves the
sprite. The heading is kept. A handoff that moves the player starts the same
smooth camera pan as C; a handoff that keeps the crossing point does not pan.
The destination is chosen by the `from` state and the specific box, so a
movement direction check rejects a sideways step or a walk out of the record. A
crossing fires whenever the player's step crosses a gate line while moving in that record's
direction; merely standing in the handoff box does not count. The walk's goal no
longer gates it, so a Link line passed on the way to a target always switches
the floor. An unplanned crossing keeps the player on
the new floor and continues to the walk's existing destination when it is
reachable there, instead of always walking out to the record exit. A click on the player's floor is a waypoint and follows the direct nav route;
it never inserts the switchback approach, so a stair waypoint stays on its
floor. An unplanned crossing with queued waypoints keeps the rest of the planned
route when it still clears the new floor; otherwise it rebuilds through the
remaining queue. Keeping the drawn route prevents a rebuilt alternative from
crossing the line straight back and ping-ponging between floor states. The cross-floor target planner inserts the switchback approach: for an
upward gate it walks the sibling run foot, the sibling top landing, and the
gate run top; other records keep the single far-end approach. The route then
appends the gate walk point on the new floor and routes the exit from there.
The waypoint preview and the executed walk share `build_waypoint_path`, so they
show the same line and both end in the final cell centre. Queued waypoints may
sit on several floors: each single-floor leg is filtered and door-centred, a
leg to another floor is planned as a complete cross-floor route, and the
contiguous same-floor runs are rounded separately. The resulting points keep
their floor tags, and `player_path_floors_exact` tells an unplanned Link
handoff not to retag the remaining route. Markers draw and pop only on their own
floor. A waypoint on a stair run shared by two floors is localized to the
player's floor when the same coordinate is reachable on the player's side of the
gate line, so the route uses the shared tread instead of crossing the Link just
to stand on the identical world position. When the viewed floor
is not the player's floor, `update_player_preview` instead plans through
`plan_route_to` to the hovered cell and draws that Link chain from the player's
own floor onward. The preview therefore shows the whole route to the hovered
cell, using the shortest reachable stairwell, before the player commits to a
click. A target placed on another floor keeps that preview when the cursor is
not over an open cell, on either the target floor's view or the player's own
floor view; only an active hover over an open cell replaces it. If a newly
hovered cell cannot be routed, the last valid preview stays rather than
clearing, so crossing walls or unreachable pockets does not make the line
flicker away. A northbound
crossing first clears the gate on the top landing and walks the sibling run
down, so the descent turns over the switchback instead of cutting back through
the divider. A southbound crossing walks straight down the gate run. A clear
straight leg is preferred when the line is open, so the walk does not zigzag
between cell centres. When the final target is on the stairwell itself (a tread
or the mid landing), the last Link skips the exit walk and routes straight from
the gate to the target. Each floor piece is filtered and door-centred, then rounded once; the joints
between the pieces are rounded as well, so the route does not kink where it
changes floor. If several windows overlap on a shared landing, the
record whose run center is nearest the click wins. The first movement step after a handoff is locked out, so the step that starts
on the gate line cannot fire the opposite record straight back; every later
step can cross normally in either direction.
Every floor's nav grid is built by `nav_build`, whose snapped 8-unit origin
puts the cell centres on the same `8k + 4` world lattice on 1F, 2F, and 3F, so
the stairwell lanes and gate points line up across floors without sharing a
union origin. The chain is 1F to 2F on A, then 2F to 3F on B, and the reverse records
return through 3F, 2F, and 1F. Each floor walks the same clockwise U on the way up: up
the left run, across the top landing, down the right run, through the gate, then
down the gate run to the next landing. The return walks the U counterclockwise,
crosses the gate northbound, and ends at the 1F orange. The 1F plan walls the
right run foot and the 3F plan walls the left run foot as ordinary walls, so the
annotation's red blocker appears and disappears with the rendered floor while
2F has neither wall.

A record's Dracula-green gate line, approach arrow, and `2F->3F` label belong to its
`from_floor`, so `draw_stair_flights_level` draws them only when the drawn floor
matches `from_floor`. The exit is the landing the walk stops on. It is not
drawn as an arrival marker; the selected Link shows a small square handle on it
so it stays draggable. The active floor and the onion floor use the same rule.

The Link tool writes those records, and loaded files may still carry legacy
half-landing records written by the removed Flight tool. One Link action joins
two existing stair runs at chosen ends, one on each of two neighbouring floors,
and writes two one-way `StairFlight` records, one into each floor's `Level`.
`StairFlight` is reused unchanged: there is no link id, no group record, no new
record type, and no save-version bump. The two records are the link. A pair
authored on the top ends of the two right runs is a floor switcher; the runtime
recognises it from the gate geometry, not from a new field.

A run end is the centre of the run rectangle's end edge. For a vertical run the
min end is `min.y` and the max end is `max.y`; for a horizontal run they are
`min.x` and `max.x`. `link_run_end_at` requires the click inside the run
rectangle inflated by `LINK_END_TOL` (16 world units) and within the same
tolerance of the nearer end point, then derives the outward direction.

Placement is two steps. The first click stores an Editor-owned `LinkDraft` with
the floor, run rectangle, linked end point, and outward direction.
Nothing enters a level. Because the draft is Editor state rather than level
state, a floor switch keeps it, while Esc, a tool switch, play mode, New, and
Open drop it. Before the first click, and again after a floor switch with the
draft pending, `draw_link_hover` calls the same `link_run_end_at`, so the cyan
box and diamond show the exact point the next click will use on the active
floor. `draw_snap_indicator` has a `TOOL_LINK` case that puts the purple dot on
that run end instead of the raw cursor, and the Link tool bypasses the
both-snap-toggles-off early return because it does not use the grid. The second
click builds both entry boxes from the run width and `LINK_ENTRY_DEPTH` (8 world
units), calls `level_add_stair_flight` once per floor, and commits both floor
histories. The first side uses the panel's direction; the second side always
points outward from its run. Each record's `exit` is the other run's linked end,
so the walk lands on the other side. Two runs joined at their top ends share
world coordinates, so the resulting records form one shared gate; their exits
still point at each other's gate and can be edited to the landings below.

The inspector calls the records Links. It shows `Link <n> of <count>`, the
Transition and Direction combos, entry position and size, exit position, floor
pair, and **Switch to the other side** when a mate exists. `find_link_mate`
scans every loaded floor for a record whose `from_floor` and `to_floor` are
swapped and that either has its exit within `LINK_MATE_TOL` (1 world unit) of
this entry box centre and its entry centre within the same tolerance of this
exit (two runs joined end to end), or shares this entry box centre (the two
directions of one floor switcher).
The button calls `enter_floor` first when the mate lives elsewhere, then
`sel_only(SEL_FLIGHT, mate)`. The four half-landing presets stay for old files,
and `Floor to next floor` and `Floor to previous floor` let a fresh Link record
match a preset instead of `Custom`. The inspector still edits the box, exit,
transition, and direction. Deleting one side leaves the other on its floor.

The player marker is owned by one floor (`Editor.player_floor`) and stored only
in that floor's `Level`. Switching the viewed floor only swaps documents; it
does not copy or move the player, so the marker is never shown on a floor the
player has not reached. Ownership moves through a Link record or through the
explicit Place player action. A walk belongs to the owning floor too: while another floor is
viewed the player keeps advancing in that floor's stored `Level`, and the
active document catches up when the player's floor is shown again. In play mode a click on a floor that does not
own the player sets a cross-floor target there instead of refusing the click;
the camera fits the viewed floor instead of staying parked on the player
elsewhere.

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
present flag, a floor, and the clicked cell's centre. `CrossRoute` holds an active
flag, an ordered `PlannedLink` list (`floor`, `index`, `exit_point`), and a
cursor. The list holds up to four times `FLOOR_MAX` records, so indirect
multi-stairwell chains fit. The existing `player_path` carries the points, and
the parallel `player_path_floor` array tags each point with its floor. Nothing is
written to a level, so the save format and every level record stay unchanged and
a route never enters an undo snapshot.

The planner runs a shortest-path search over `(floor, Link)` states. The start
state is the player's floor and cell; a Link record with `!from_mid &&
!to_mid` from a loaded floor is one edge, and its destination state is that
record's resolved exit on the destination floor. Each edge costs the A* walk
length to the entry plus a small hop penalty and the destination walk-out;
`nav_cells_connected` rejects a Link whose entry sits in a disconnected room
before any path is searched, and the same test decides when the goal floor is
reached. Reconstructing the predecessor chain gives the Link order in walk
order. On the shipped single-stairwell set this picks the same two-Link chains
as before, while a floor with two stairwells now uses whichever is genuinely
reachable and shortest.

For each chosen Link the planner routes from the player position or the
previous resolved exit, through the Link's approach cells, then through the
handoff box. The approach is progress-aware: a walk already on the top landing
above the gate run skips the approach entirely, one above the sibling or inside
the sibling run skips only the stages it has passed, and only a walk still on
the floor below takes the full clockwise U. The single far-end approach for a
non-switchback entry is skipped when the player already stands inside the host
run on the approach side of the gate line. Gates, landings, and the record exit
are resolved to open cells on the destination grid before the walk is routed to
them, so no leg is snapped sideways after routing.

The route is assembled as filtered, door-centred points per floor with a pin
flag per point, and each contiguous same-floor piece is rounded exactly once by
`nav_round_polyline_ex`. Door centres, gate walk-out points, resolved exits, and
the final target are pinned; approach corners and the switchback `via` are left
to round. `smooth_route_pieces` remaps every `exit_point` to the smoothed path
and then rounds the joint where the source and destination pieces meet. Every
arc keeps the destination floor tag and the exit index stays at the arc entry,
so the walk never skips half a turn or jumps past the gate.

`try_stair_transition` reads the planned Link at the cursor while a route is
active. It matches the record against the player floor, the entry box, and the
travel direction, and it ignores every other flight. It bypasses
`stair_goal_allows` because the path goal is now on another floor. The handoff
keeps the player at the crossing point and keeps the path, the path index, the
waypoints, and `player_moving`; it advances the cursor and points the path
index at the appended exit, so the next update walks from the crossing point to
the exit on the new floor. The view switches through
`enter_floor` and sets the player as the follow target, so the camera follows
every handoff. When the last point is reached, `update_player` clears the
active route and reports `Target reached`.

`Space` pauses play mode. While paused the frame loop skips `update_player`,
`update_stair_lock`, and `update_camera`, so the player, the cross-floor route,
and the camera pan freeze; the path, path index, target, waypoints, and floor
state are untouched, and canvas clicks are ignored. Pressing `Space` again
resumes the same step; leaving play mode clears the pause. `Esc` clears the
active route, its target, and the queued waypoints, and also leaves the pause,
so clicks can immediately place waypoints again.

`draw_player_path` draws only the part of the remaining route that belongs to
the viewed floor, using the per-point floor tags. A route from 3F to 2F
therefore stops at the gate on the 3F view, shows the whole 2F walk on the 2F
view, and draws nothing on 1F. The cross-floor hover preview stores the same
per-point floor tags, so previews obey the same rule. Within a floor the line is
one world-space polyline; it does not bridge a floor change, because the next
floor's piece is hidden until that floor is viewed. The queued waypoints draw only on their own floor. The target is the last
queued waypoint, so there is no separate target marker.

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

The shipped UI has seven tools: Select, Line, Rectangle, Door, Stairs, Label,
and Link, on keys 1 to 7, with Select as the default. A completed drawing
action returns the tool to Select unless the Q lock is on. The Q lock row in
the left panel shows the locked state. `Esc` keeps a locked drawing tool
active. One action is a closed chain, a completed rectangle or stair, a placed
door, a placed label, or a complete Link pair. An open chain is not an action.
The Teleport authoring tool was removed and its editor surface is gone: the
editor does not draw, select, edit, or play teleport records, and its records,
inspector, Select row, and play trigger no longer exist. The Flight authoring
tool was replaced by Link. Link records are `StairFlight` records and keep their
guides, inspector, Select editing, and play handoffs. A record whose gate sits
on the top edge of a vertical run is a floor switcher: both directions of the
pair share that gate, and play mode changes the rendered floor at the gate
instead of at a run foot.

The Rectangle tool follows the Snap setting on press, preview, and release.
The Door tool replaced the
marquee and context menu: the wall under the pointer projects a snapped centre
and draws a ghost bar at the panel width, and a click places the door. The
Stairs tool replaced the marquee box: a drag becomes a run with the panel's
direction, steps, and fade end, and the fade end is saved.

Selection is UI state in `editor.c`, not part of `Level`. It is five bounded
per-kind sets plus a primary reference: walls, doors, labels, stairs, and
flights (the Link records). Walls are selected as edges, and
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

Snap applies to initial tool placement, rectangle draws, Link boxes,
reshaping, Link corner and stair edge resizes, landing point drags, and label, stair,
door, and group drags. New geometry uses `draw_snap_point`, which runs
object targets first and the grid second; a continuing line uses
`draw_snap_line_point` so only its free axis snaps and the run stays orthogonal.
Group drags snap from the primary object's anchor so relative spacing is
preserved. The Snap checkbox, Snap objects checkbox, and grid size remain user
controls; `S` toggles grid snap and `Shift+S` toggles object snap. A small
Dracula-purple dot draws at the live snap point whenever a drawing tool is
active and either snap toggle is on. The Link tool is the exception: it ignores
the grid, so the dot sits on the run end under the pointer and draws with both
toggles off.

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

- Fixed capacities (512 shapes, 512 walls, 256 doors, 128 labels, 64 stairs, 64 teleports, 64 stair flights) are
  enough for a floor plan and keep the format and snapshots simple. Capacity
  failure is reported in the status line.
- The union loses which rectangles formed a shape. The outline and the area
  are what later edits and the file format need.
- A union that removes a wall removes its doors. The count is reported.
- Selection is a bounded set per object kind plus a primary reference. It is
  cleared when an undo changes pool counts, and the counts include stair
  flights, so indices never retarget silently.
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
  Link chain, and the Krita-sourced sprite texture.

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
`tools/verify_stair_path.sh`.
