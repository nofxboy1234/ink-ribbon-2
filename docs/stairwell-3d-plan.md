# Implementation Plan: Procedural 3D Stairwell System & Continuous Floor Cross-Fade

## Goal Description

Replace the current Link (`TOOL_LINK` / `StairConnector`) system with a **procedural 3D Stairwell system** where stairwells are true 3D multi-flight + landing volumes while the rest of each floor map remains 2D.

Key goals:
1. **Remove the Link system**: Delete `TOOL_LINK` (key `7`), `StairConnector` editor tooling, `SEL_CONNECTOR`, `HIT_CONNECTOR`, and `LinkDraft`, leaving a cleaner 6-tool toolbar (`Select`, `Line`, `Rectangle`, `Door`, `Stairs`, `Label`).
2. **Unified procedural `Stairs` tool (`5`)**: Replace the old 2D-only stair creation tool with a procedural 3D stairwell builder supporting:
   - **Preset mode** (`Straight`, `L-Turn`, `U-Switchback`): choose `From` / `To` floor, direction (`North`/`East`/`South`/`West`), turn side (`Left`/`Right`), and drag one bounding box to generate all 3D flights and intermediate landings automatically.
   - **Flight-Chain mode**: drag Flight 1 (auto-detects horizontal or vertical orientation and climb direction from drag vector), optionally drag Flight 2..4, and automatically generate connecting intermediate landings (`1.5F`, `2.5F`, etc.) and split elevations evenly across flights.
   - Existing legacy 2D `stairs` records in other rooms continue to load, render, select, and save unchanged.
3. **3D stairwell geometry & continuous elevation (`z`)**:
   - Floors live at integer elevations (`1F = 0.0`, `2F = 1.0`, `3F = 2.0`). Intermediate landings sit at fractional elevations (`1.5F = 0.5`, `2.5F = 1.5`).
   - Player runtime position becomes 3D `(x, y, z)`. Walking along a stairwell maps 2D map motion directly onto the 3D sloped flight / flat landing surface.
   - Each `Stairwell` is stored **once** on `low_floor`'s `Level`, eliminating cross-file duplication and stacked 2D ambiguity (two stacked stairwells `1F->2F` and `2F->3F` occupy disjoint `z` intervals `[0, 1]` and `[1, 2]`).
4. **Continuous floor cross-fade rendering & 3D route preview**:
   - When the player is at elevation `z` between `f_lo = floor(z)` and `f_hi = f_lo + 1` with `frac = z - f_lo`:
     - Floor `f_lo` renders at opacity **`1.0 - frac`** (`0.5` at `1.5F`, fading to `0.0` at `2.0F`).
     - Floor `f_hi` renders at opacity **`frac`** (`0.5` at `1.5F`, rising to `1.0` at `2.0F`).
     - The active 3D stairwell renders clearly on top so the stairs never vanish mid-cross-fade.
   - Route preview and active path carry continuous `z` per point and fade smoothly by vertical distance `|seg_z - view_z|`.
   - Clicking/stopping on a mid-landing (`1.5F`, `2.5F`) or mid-flight works seamlessly in both directions.
5. **Migrate the East Storage Room stairwell**: Update `levels/re2-library-1f.lvl`, `levels/re2-library-2f.lvl`, and `levels/re2-library.lvl` to replace the old `stair_connector` + duplicated 2D `stairs` in the top-right stairwell with two procedural 3D `stairwell` records (`1F <-> 2F` and `2F <-> 3F`), and update tests and verification scripts.

---

## Key Design Decisions & Refinements

- **3D Stair Speed Scaling**: While moving on a sloped flight, advance the player by 3D arc length `sqrt(dx^2 + dy^2 + (dz * STORY_HEIGHT)^2)` with `STORY_HEIGHT = 24.0f` world units per floor at `PLAYER_SPEED = 55.0f`. This makes stair climbing feel physically weighted (~48–52 u/s in top-down projection) while guaranteeing 2D per-frame deltas never exceed `PLAYER_SPEED * step_dt`.
- **Active Stairwell Visibility During Cross-Fade**: While surrounding floor walls/doors/labels cross-fade (`1 - frac` and `frac`), the 3D stairwell the player is currently traversing stays at full `1.0` opacity (while other stacked stairwells fade by `|mid_z - view_z|`). This prevents the steps directly under the player from looking washed out at `1.5F`.
- **Manual Floor Tab Inspection vs. Player Follow**: In play mode, clicking a different floor tab sets `view_manual_floor = true` so the user sees that floor cleanly at `1.0` opacity to place a target/waypoint. Double-clicking to walk (or pressing `C`) clears `view_manual_floor = false` and smoothly cross-fades along `player_z`.
- **Landing Corner Rounding**: Inside each 3D landing rectangle, 90° (L-turn) and 180° (U-switchback) turns are procedurally rounded with quadratic Bézier arcs clipped inside `landing.rect` inset by `PLAYER_RADIUS` (`3.2f`), keeping `z = landing.z` constant across the turn.
- **Single-File Save Format Compatibility**: Keep header `ink-level 4`. Add a new `stairwell` record line and an optional 4th `z` field on `player` (written only when `z` is non-integer). `level_load` continues to accept/ignore legacy `stair_flight`, `stair_connector`, and `teleport` lines without failing.

---

## Architecture Overview

```mermaid
flowchart LR
    subgraph Data["Core Data (src/geom.h, src/level.h, src/level.c)"]
        V3["Vec3 (x, y, z)"]
        SW["Stairwell\n(low_floor, high_floor,\nflights[1..4], landings[0..3])"]
        PROC["Procedural Builders\n(Straight, L-Turn, U-Turn,\nFlight-Chain Auto-Landing)"]
        MATH["3D Math\n(elevation_at, project_3d,\nsample_3d_centerline)"]
    end

    subgraph Nav["2D Floor Nav + 3D Stairwell Graph (src/nav.c, src/editor.c)"]
        FNAV["Per-Floor 2D NavGrid\n(z = 0.0, 1.0, 2.0)"]
        DIJK["Unified 3D Dijkstra\nSTART(x,y,z) <-> Stairwell Mouths <-> GOAL(x,y,z)"]
        SMOOTH["Per-Segment Smoothing\n(2D nav floors + 3D landing arcs)"]
    end

    subgraph Runtime["Play Mode & Rendering (src/editor.c)"]
        STEP["3D Movement Step\nplayer_pos = (x, y, z)"]
        XFADE["Continuous Floor Cross-Fade\nfloor(z): 1 - frac\nceil(z): frac"]
        PATH["3D Path & Preview Draw\nfade by |seg_z - view_z|"]
    end

    V3 --> SW --> PROC & MATH
    SW --> FNAV
    FNAV & MATH --> DIJK --> SMOOTH --> STEP
    STEP --> XFADE & PATH
```

---

## Proposed Changes

Implement in the exact dependency order below (Steps 1 → 7). Compile with `-std=gnu11 -Wall -Wextra -Wno-unused-parameter` (zero warnings required) after each step.

---

### Step 1: 3D Vector Primitives

#### [MODIFY] `src/geom.h`
#### [MODIFY] `src/geom.c`

Add lightweight `Vec3` helpers (keeping existing `Vec2` API untouched):

```c
typedef struct {
    float x, y, z;
} Vec3;

static inline Vec3 v3(float x, float y, float z) { return (Vec3){ x, y, z }; }
static inline Vec2 v3_xy(Vec3 p) { return (Vec2){ p.x, p.y }; }
Vec3 v3_lerp(Vec3 a, Vec3 b, float t);
float v3_dist_2d(Vec3 a, Vec3 b);
float v3_dist_scaled(Vec3 a, Vec3 b, float z_scale);
```

- `v3_dist_scaled(a, b, z_scale)` returns `sqrtf(dx*dx + dy*dy + (dz*z_scale)*(dz*z_scale))`.
- `v3_lerp` linearly interpolates `x`, `y`, and `z`.

---

### Step 2: 3D `Stairwell` Data Model, Procedural Builders, 3D Math, and Persistence

#### [MODIFY] `src/level.h`
#### [MODIFY] `src/level.c`

1. **Constants & Structs in `src/level.h`:**
   ```c
   #define LEVEL_MAX_STAIRWELLS    32
   #define STAIRWELL_MAX_FLIGHTS   4
   #define STAIRWELL_MAX_LANDINGS  (STAIRWELL_MAX_FLIGHTS - 1)
   #define STAIRWELL_MIN_RUN       8.0f
   #define STAIRWELL_MIN_WIDTH     6.0f
   #define STAIRWELL_STORY_HEIGHT  24.0f /* 3D rise scale per floor for movement speed */

   typedef enum {
       STAIR_CLIMB_NORTH = 0, /* low at rect.max.y -> high at rect.min.y */
       STAIR_CLIMB_EAST  = 1, /* low at rect.min.x -> high at rect.max.x */
       STAIR_CLIMB_SOUTH = 2, /* low at rect.min.y -> high at rect.max.y */
       STAIR_CLIMB_WEST  = 3, /* low at rect.max.x -> high at rect.min.x */
   } StairClimbDir;

   typedef enum {
       STAIRWELL_STRAIGHT = 0,
       STAIRWELL_L_TURN   = 1,
       STAIRWELL_U_TURN   = 2,
       STAIRWELL_CUSTOM   = 3,
   } StairwellPreset;

   typedef struct {
       Rect rect;
       StairClimbDir dir;
       int steps;
       float z_low;
       float z_high;
   } StairwellFlight;

   typedef struct {
       Rect rect;
       float z;
   } StairwellLanding;

   typedef struct {
       int low_floor;
       int high_floor;
       StairwellPreset preset;
       StairwellFlight flights[STAIRWELL_MAX_FLIGHTS];
       int flight_count;
       StairwellLanding landings[STAIRWELL_MAX_LANDINGS];
       int landing_count; /* invariant: landing_count == flight_count - 1 */
       StairFade fade;
       float min_alpha;
       float max_alpha;
       bool locked;
   } Stairwell;
   ```
   - Add `Stairwell stairwells[LEVEL_MAX_STAIRWELLS]; int stairwell_count;` to `Level`.
   - Add `float player_z;` and `bool player_z_set;` to `Level` (initialized to `0.0f` / `false` in `level_init`; when loaded from a 3-field `player x y heading`, `player_z_set = false` so editor sets `player_z = (float)floor_index`).
   - Keep `Stairs` (legacy 2D decorative stairs) untouched on `Level` so existing non-East-Storage stairs continue working.
   - Remove `StairConnector` from `Level` and have `level_load` silently skip legacy `stair_connector` lines so old files load cleanly while keeping `Level` slim. Keep legacy `stair_flight` and `teleport` parsing intact so legacy tests continue passing.

2. **Validation & CRUD API in `src/level.h` / `src/level.c`:**
   - `bool level_stairwell_valid(const Stairwell* sw);`
     - Checks `0 <= low_floor < high_floor`, `1 <= flight_count <= STAIRWELL_MAX_FLIGHTS`, `landing_count == flight_count - 1`, every flight rect has cross-axis width `>= STAIRWELL_MIN_WIDTH` and climb-axis length `>= STAIRWELL_MIN_RUN`, every landing rect has width/height `>= STAIRWELL_MIN_WIDTH`, `steps` clamped to `[STAIR_MIN_STEPS, STAIR_MAX_STEPS]`, monotonic `z_low < z_high` with `flights[0].z_low == (float)low_floor`, `flights[last].z_high == (float)high_floor`, and for each `k`: `fabsf(flights[k].z_high - landings[k].z) < 0.001f && fabsf(flights[k+1].z_low - landings[k].z) < 0.001f`.
   - `int level_add_stairwell(Level* level, const Stairwell* sw);`
   - `bool level_set_stairwell(Level* level, int idx, const Stairwell* sw);`
   - `bool level_move_stairwell(Level* level, int idx, Vec2 delta);`
   - `bool level_delete_stairwell(Level* level, int idx);`
   - Update `level_is_empty` and `level_bounds` to include `stairwells[]` (union of all flight and landing rects).

3. **Procedural Builders in `src/level.c`:**
   - **`bool stairwell_build_preset(StairwellPreset preset, Rect bounds, StairClimbDir dir, bool turn_right, int low_floor, int high_floor, int steps_per_flight, float landing_depth, StairFade fade, float min_alpha, float max_alpha, Stairwell* out);`**
     - **`STAIRWELL_STRAIGHT`**: 1 flight filling `bounds`, `dir`, `z_low = low_floor`, `z_high = high_floor`, `landing_count = 0`.
     - **`STAIRWELL_L_TURN`**: 2 flights + 1 corner landing at `z_mid = 0.5f * (low_floor + high_floor)`:
       - Let `w` be flight width = clamped `min(landing_depth, min(bw, bh) * 0.45f)` (at least `STAIRWELL_MIN_WIDTH`).
       - Place `landing[0]` (`w x w`) in the corner at the high end of `dir` on the side of `turn_right` (or left if `!turn_right`).
       - `flight[0]` runs along `dir` into `landing[0]`; `flight[1]` exits `landing[0]` along the 90° turned direction (`turn_right ? (dir+1)%4 : (dir+3)%4`) to the opposite boundary of `bounds`.
     - **`STAIRWELL_U_TURN`**: 2 parallel flights + 1 full-width landing across the turn end at `z_mid = 0.5f * (low_floor + high_floor)`:
       - `ld = clampf(landing_depth, STAIRWELL_MIN_WIDTH, run_extent * 0.45f)`.
       - `landing[0]` spans the full cross-axis width at the high end of `dir` with depth `ld`.
       - Remaining rect splits cleanly into two half-width side-by-side flights: `flight[0]` climbs along `dir` (`z: low -> mid`) on the left/right side depending on `turn_right`, and `flight[1]` climbs in the opposite direction `(dir + 2) % 4` (`z: mid -> high`) on the adjacent side.
       - Works identically for **all 4 orientations (`NORTH`, `SOUTH`, `EAST`, `WEST`)** and both `turn_right = true` (clockwise, matching RE2's East Storage stairwell) and `turn_right = false` (counterclockwise).
   - **`bool stairwell_build_chain(const Rect* flight_rects, const StairClimbDir* flight_dirs, const int* flight_steps, int flight_count, int low_floor, int high_floor, StairFade fade, float min_alpha, float max_alpha, Stairwell* out);`**
     - Splits elevation evenly: `z_k = low_floor + (high_floor - low_floor) * ((float)k / flight_count)`.
     - For each consecutive pair `(flight[k], flight[k+1])`, procedurally generates `landing[k]` at `z = z_{k+1}` by taking the **exit edge** of `flight[k]` and the **entry edge** of `flight[k+1]` and forming their minimal enclosing rectangle (expanded outward along the exit direction by at least `min(flight_width, 16.0f)` if the two edges are collinear, e.g., a straight split-flight or parallel U-switchback).
     - Example: dragging Flight 1 `(312,-128)..(328,-92)` North and Flight 2 `(328,-128)..(344,-92)` South auto-generates landing `(312,-144)..(344,-128)` at `z = 0.5`.
   - **`void stairwell_flip_direction(Stairwell* sw);`**
     - Reverses flight order (`flight[k]` ↔ `flight[n-1-k]`), flips each flight's `dir = (dir + 2) % 4`, reverses landing order, and recomputes `z_low`/`z_high`/`landing.z` so `low_floor -> high_floor` still ascends.
   - **`void stairwell_mirror_turn(Stairwell* sw);`**
     - Mirrors all flight & landing rects across the stairwell bounding box's cross-axis centerline (flipping clockwise ↔ counterclockwise switchbacks or left ↔ right L-turns) and updates cross-axis flight directions.

4. **3D Geometry & Sampling Helpers in `src/level.h` / `src/level.c`:**
   - `Vec2 stairwell_flight_dir_vec(StairClimbDir dir);` — returns `(0,-1)`, `(1,0)`, `(0,1)`, `(-1,0)`.
   - `bool stairwell_flight_is_horizontal(StairClimbDir dir);` — `dir == EAST || dir == WEST`.
   - `Vec3 stairwell_flight_low_center(const StairwellFlight* fl);` — midpoint of low edge at `z_low`.
   - `Vec3 stairwell_flight_high_center(const StairwellFlight* fl);` — midpoint of high edge at `z_high`.
   - `Vec3 stairwell_mouth_point(const Stairwell* sw, bool high_end, float outset);`
     - Returns the 3D point `outset` world units outside the entry mouth (`high_end == false`, `z = low_floor`) or exit mouth (`high_end == true`, `z = high_floor`), used to connect cleanly to each floor's 2D `NavGrid`.
   - `float stairwell_flight_elevation(const StairwellFlight* fl, Vec2 p, float* out_u);`
     - Projects `p` onto the climb axis (`u ∈ [0, 1]`), returns `fl->z_low + u * (fl->z_high - fl->z_low)`.
   - **`bool stairwell_query_point(const Stairwell* sw, Vec2 p, float ref_z, float z_tol, Vec3* out_pos, float* out_s, int* out_elem_kind, int* out_elem_idx);`**
     - Checks every flight and landing of `sw` containing `p` (with tiny 0.5f tolerance) whose `z` at `p` is within `z_tol` of `ref_z`.
     - Picks the match closest in `z` to `ref_z`, outputs exact 3D `out_pos = (p.x, p.y, z)`, normalized arc-length parameter `out_s ∈ [0, 1]` along the stairwell's 3D centerline, and element type/index (`0 = flight`, `1 = landing`).
   - **`int stairwell_centerline_3d(const Stairwell* sw, Vec3* out_pts, int max);`**
     - Procedurally builds the ordered 3D centerline from low mouth to high mouth:
       - `flight[0]` low center `(z = low_floor)` → `flight[0]` high center `(z = fl[0].z_high)`.
       - For each `landing[k]` (`z = ld.z`):
         - Computes turn point(s) strictly inside `landing[k].rect` inset by `PLAYER_RADIUS` (`3.2f`):
           - If `flight[k]` and `flight[k+1]` are **opposite directions (U-turn)**: emit two corner points `(exit_x, mid_y, z)` and `(entry_x, mid_y, z)` (for vertical flights) or `(mid_x, exit_y, z)` and `(mid_x, entry_y, z)` (for horizontal flights), where `mid_y`/`mid_x` is the landing center clamped inside the inset rect.
           - If **perpendicular (L-turn)**: emit the single intersection corner `(exit_axis, entry_axis, z)` clamped inside the inset rect.
           - If **same direction (straight with mid-landing)**: connect straight across the landing.
         - Applies smooth quadratic Bézier corner rounding (`6` steps, radius = `min(8.0f, 0.45f * min_leg)`) strictly inside the inset landing rect at constant `z = ld.z`.
       - `flight[k+1]` low center → `flight[k+1]` high center, repeating to `flight[last]` high center `(z = high_floor)`.
   - **`int stairwell_sample_range_3d(const Stairwell* sw, float s0, float s1, Vec3* out_pts, int max);`**
     - Computes the full 3D centerline via `stairwell_centerline_3d`, parameterizes it by cumulative 2D arc length `s ∈ [0, 1]`, and emits exact interpolated `Vec3` points from `s0` to `s1` (forward if `s0 <= s1`, reverse if `s0 > s1`).
     - Every point in `out_pts` carries its exact continuous 3D elevation `z`.

5. **Serialization in `src/level.c` (`ink-level 4`):**
   - `level_save`:
     - Write each stairwell on one line:
       `stairwell <low_floor> <high_floor> <preset> <fade> <min_a> <max_a> <flight_count> [f_x0 f_y0 f_x1 f_y1 f_dir f_steps f_z0 f_z1 ...] [l_x0 l_y0 l_x1 l_y1 l_z ...]\n`
     - Write `player`: if `level->player_z_set && fabsf(level->player_z - roundf(level->player_z)) > 0.001f`, write 4 floats `player %.3f %.3f %.4f %.4f\n`; otherwise keep exact existing 3-float format `player %.3f %.3f %.4f\n`.
   - `level_load`:
     - Parse `stairwell ...` using `level_add_stairwell`.
     - Parse `player`: accept 3 or 4 floats (`sscanf` returning 3 or 4).
     - Silently ignore legacy `stair_connector` lines (keep `stair_flight` and `teleport` parsing intact for legacy test coverage).

---

### Step 3: 2D Floor Nav Integration for 3D Stairwells

#### [MODIFY] `src/nav.c`

- In `stair_rails()` and `stair_shortcut_ok()`, include legacy `level->stairs[]` as before.
- For `level->stairwells[]`: add the two side rails of `sw->flights[0]` (the flight entering `low_floor`) to `stair_rails()` so flat-floor A* on `low_floor` never cuts sideways through the flight's sides if a custom stairwell has no surrounding walls.
- Leave the short entry/exit mouths of `flights[0]` and `flights[last]` open for climbing.

---

### Step 4: Remove the Link System & Upgrade Unified 3D Routing + Playback

#### [MODIFY] `src/editor.c`

1. **Remove all Link / `StairConnector` remnants:**
   - Remove `TOOL_LINK` from `Tool` enum (`TOOL_COUNT` becomes 6: `Select`, `Line`, `Rectangle`, `Door`, `Stairs`, `Label`). Update `TOOL_NAMES`, `TOOL_HINTS`, remove key `7`, and update help text.
   - Remove `SEL_CONNECTOR`, `HIT_CONNECTOR`, `GESTURE_CONN_POINT`, `GESTURE_CONN_SWITCH`, `LinkDraft`, `link_width`, `link_click`, `draw_link_draft`, `draw_link_hover`, `draw_connectors_for_floor`, `conn_point_at`, `conn_switch_at`, `begin_conn_point`, `begin_conn_switch`, `inspector_connector`, and `CONN_REF_MAX`.
2. **Add 3D Stairwell Reference & Editor State:**
   ```c
   #define STAIRWELL_REF_MAX (FLOOR_MAX * LEVEL_MAX_STAIRWELLS)
   /* sw_ref(owner_floor, idx) = owner_floor * LEVEL_MAX_STAIRWELLS + idx */
   ```
   - Add `SEL_STAIRWELL`, `HIT_STAIRWELL`, `GESTURE_STAIRWELL_DRAW`, `GESTURE_STAIRWELL_RESIZE` (resize any flight or landing edge).
   - Replace `e->player_conn_ref` / `e->player_conn_t` with:
     - `float player_z;` — continuous 3D elevation in `[0, floor_count - 1]`.
     - `int player_sw_ref;` — `-1` on flat floor, else `sw_ref(owner_floor, idx)`.
     - `float player_sw_s;` — `[0, 1]` progress along `player_sw_ref` when on a stairwell.
     - `bool view_manual_floor;` — `true` when user explicitly clicked a floor tab in play mode; `false` when following player / walking.
   - Replace `player_path_floor[]` / `player_path_conn[]` with:
     - `float player_path_z[NAV_MAX_PATH];`
     - `int player_path_sw[NAV_MAX_PATH];` (`-1` on flat floor, else `sw_ref`)
     - `float preview_z[NAV_MAX_PATH];`
     - `float player_waypoint_z[PLAYER_MAX_WAYPOINTS];`
     - Inside `CrossTarget`: store `float z` (plus helper `int floor_of_z(const Editor* e, float z)` = `clampi((int)floorf(z + 0.5f), 0, e->floor_count - 1)`).
3. **3D Endpoint Resolution (`resolve_endpoint_3d`):**
   ```c
   typedef struct {
       Vec3 pos;       /* (x, y, z) */
       int floor;      /* integer floor when sw_ref < 0, else nearest floor */
       int sw_ref;     /* -1 on flat floor, else sw_ref(owner_floor, idx) */
       float sw_s;     /* normalized progress [0, 1] along sw_ref */
       int nav_cell;   /* open NavGrid cell on floor, or -1 */
   } RouteEndpoint3D;
   ```
   - Given `(view_z, world_xy, is_start)`:
     1. Scan all loaded stairwells across all floors (`f = 0..floor_count-1`):
        - Call `stairwell_query_point(sw, world_xy, view_z, 0.55f, &pos3, &s, &ekind, &eidx)`.
        - Require strictly interior (`s > 0.02f && s < 0.98f`) so points right on the flat landing mouth outside the stairwell still connect normally as flat-floor cells.
        - Pick the match closest in `|pos3.z - view_z|` (tie-break: prefer `e->player_sw_ref` when `is_start`).
        - If matched, return `RouteEndpoint3D` with `pos = pos3`, `sw_ref = ref`, `sw_s = s`, `floor = floor_of_z(e, pos3.z)`.
     2. Otherwise, check flat floor `fl = floor_of_z(e, view_z)` on `cached_floor_nav(e, fl)`:
        - If `nav_cell_is_open(nav, cell)` (or nearest open within 3 when `is_start`), return `pos = v3(center.x, center.y, (float)fl)`, `sw_ref = -1`, `nav_cell = cell`.
4. **Unified 3D Dijkstra Router (`plan_unified_route_3d_raw`):**
   - Nodes:
     - `0 = START` (`start.pos`, `start.sw_ref`, `start.sw_s`)
     - `1 = GOAL` (`goal.pos`, `goal.sw_ref`, `goal.sw_s`)
     - For each loaded `Stairwell si`:
       - `2 + 2*si = LOW(si)`: mouth point `stairwell_mouth_point(sw, false, 4.0f)` at `z = (float)sw->low_floor`, snapped to nearest open nav cell on `low_floor` via `nav_nearest_open_cell_clear`.
       - `2 + 2*si + 1 = HIGH(si)`: mouth point `stairwell_mouth_point(sw, true, 4.0f)` at `z = (float)sw->high_floor`, snapped to nearest open nav cell on `high_floor`.
   - Edges:
     - **Flat-floor `EDGE_NAV`** on integer floor `f`: connects any two flat nodes on floor `f` (guarded by O(1) `nav_cells_connected` + Euclidean lower-bound pruning), cost = `nav_path_length`.
     - **3D Stairwell `EDGE_SW`**:
       - `LOW(si) <-> HIGH(si)` (cost = 3D centerline length + `8.0f` hop penalty).
       - If `START` is mid-stair on `si`: `START -> LOW(si)` (`s -> 0`), `START -> HIGH(si)` (`s -> 1`), and if `GOAL` is on the same `si`, direct `START -> GOAL` (`start.sw_s -> goal.sw_s`).
       - If `GOAL` is mid-stair on `si`: `LOW(si) -> GOAL` (`0 -> goal.sw_s`) and `HIGH(si) -> GOAL` (`1 -> goal.sw_s`).
   - **Path Reconstruction & Smoothing:**
     - Flat-floor `EDGE_NAV` segments emit 2D filtered & door-centred points tagged with constant `z = (float)floor`, `sw = -1`.
     - Stairwell `EDGE_SW` segments emit exact 3D points from `stairwell_sample_range_3d(sw, s0, s1, ...)`, tagged with their continuous `z` and `sw = sw_ref`.
     - If `START` is off-centerline inside a stairwell, prepend `start.pos` so the player blends smoothly onto the centerline; if `GOAL` is off-centerline inside a landing, append `goal.pos`.
     - **Smoothing**: Run `nav_round_polyline_ex` **only** on contiguous flat-floor pieces (`sw == -1`, constant integer `z`), pinning the stairwell mouth entry/exit vertices while leaving the already-smooth 3D stairwell arcs verbatim.
5. **3D Continuous Player Movement (`update_player_step`):**
   - Advance along `player_path[i]` + `player_path_z[i]` using 3D scaled step length:
     ```c
     float seg_len = v3_dist_scaled(cur3, next3, STAIRWELL_STORY_HEIGHT);
     ```
     - Interpolate `pos` and `z` together (`t = remaining / seg_len`, `pos = v2_lerp(...)`, `z = lerpf(...)`).
     - Update `e->player_z = z`, `e->player_sw_ref = seg_sw`.
     - **Player Document Ownership Sync (`sync_player_floor_owner`):**
       - Whenever `new_floor = floor_of_z(e, e->player_z)` differs from `e->player_floor`:
         - Move `player_present` from old floor's `Level` to `new_floor`'s `Level` at exact `(pos, heading, z)` (zero jump, zero snap).
         - Update `e->floor_index = new_floor` (when `!e->view_manual_floor`) by swapping `e->level` cleanly via `enter_floor(e, new_floor)` without interrupting movement.
         - Update status text when crossing floor milestones (`"Stairs up to %s"` / `"Stairs down to %s"`, and `"Target reached"` on final arrival).
   - No tripwire checks, no `stair_hold`, no sudden jump: `z` moves smoothly every frame from `0.000 → 0.500 → 1.000 → 1.500 → 2.000`.

---

### Step 5: Continuous Floor Cross-Fade & 3D Stairwell Rendering

#### [MODIFY] `src/editor.c`

1. **`draw_stairwell(const Editor* e, const Stairwell* sw, float alpha_scale, bool selected, bool show_guides)`:**
   - Draws every flight `k` by mapping `StairClimbDir` to `(StairsDir dir, bool bottom)` and calling the existing `stair_treads(...)` helper:
     - `NORTH`: `STAIRS_V`, `bottom = false` (faint at `max.y`, bright at `min.y`)
     - `SOUTH`: `STAIRS_V`, `bottom = true` (faint at `min.y`, bright at `max.y`)
     - `EAST`:  `STAIRS_H`, `bottom = true` (faint at `min.x`, bright at `max.x`)
     - `WEST`:  `STAIRS_H`, `bottom = false` (faint at `max.x`, bright at `min.x`)
   - Draws crisp side rails along the two non-open edges of each flight.
   - In edit mode (or `play_debug`): draws subtle directional climb chevron on each flight, light border + `1.5F` / `2.5F` elevation label on each landing, and a `1F<->2F` badge.
   - When selected in edit mode: highlights outline in `ACCENT_COL` and draws edge/corner resize handles on flights & landings.
2. **`draw_canvas` Play-Mode Continuous Cross-Fade:**
   - Replace the single-floor `draw_stairs`/`draw_walls`/`draw_doors`/`draw_labels` block in play mode with `draw_play_floors_crossfade(Editor* e)`:
     ```c
     bool crossfading = e->play_mode && !e->view_manual_floor &&
                        e->player_floor >= 0 && e->floor_count > 1;
     float view_z = crossfading ? e->player_z : (float)e->floor_index;
     int f_lo = clampi((int)floorf(view_z), 0, e->floor_count - 1);
     int f_hi = clampi(f_lo + 1, 0, e->floor_count - 1);
     float frac = (f_lo == f_hi) ? 0.0f : clampf(view_z - (float)f_lo, 0.0f, 1.0f);
     ```
     - If `frac <= 0.001f`: draw floor `f_lo` at `alpha = 1.0f`.
     - Else:
       - Draw `level_for_floor_const(e, f_lo)` (legacy stairs, walls, doors, labels) at **`alpha = 1.0f - frac`**.
       - Draw `level_for_floor_const(e, f_hi)` (legacy stairs, walls, doors, labels) at **`alpha = frac`**.
     - Draw all loaded 3D `Stairwell`s whose `[low_floor, high_floor]` touches `f_lo` or `f_hi`:
       - If the stairwell spans `[f_lo, f_hi]` (or `sw_ref == e->player_sw_ref`): draw at `alpha = 1.0f`.
       - Otherwise fade smoothly by distance in `z` (`clampf(1.0f - dist_z, 0.0f, 1.0f)`).
   - **Edit mode rendering**:
     - Draws active floor `e->level` at `1.0f`, onion skin floor (if checked) at `e->onion_alpha`, AND every 3D `Stairwell` visible on `e->floor_index` (`sw->low_floor <= floor && floor <= sw->high_floor`).
3. **3D Path & Waypoint Rendering (`draw_player_path`, `draw_waypoints`, `draw_player`):**
   - `draw_player_path` computes `view_z` and per-segment opacity from `dz = fabsf(0.5f * (z0 + z1) - view_z)`:
     - `dz <= 0.55f` → `1.0f`
     - `0.55f < dz < 1.0f` → `1.0f - (dz - 0.55f) / 0.45f`
     - `dz >= 1.0f` → skip
   - `draw_waypoints` fades each waypoint by `clampf(1.0f - fabsf(e->player_waypoint_z[i] - view_z), 0.0f, 1.0f)` (skipping if `< 0.05f`).
   - `draw_player` renders whenever `!e->view_manual_floor` OR `fabsf(e->player_z - (float)e->floor_index) < 0.99f`.
4. **Floor Selector HUD (`draw_floor_selector`):**
   - When `crossfading && frac > 0.02f && frac < 0.98f`:
     - Blend the active border/fill highlight across tabs `f_lo` (`1 - frac`) and `f_hi` (`frac`).
     - Draw a compact elevation pill above the floor tabs showing **`%.1fF`** (e.g., `1.5F`, computed as `view_z + 1.0f`).

---

### Step 6: Procedural `Stairs` Tool (`5`), Selection, Resizing & Inspector

#### [MODIFY] `src/editor.c`

1. **Left Panel (`TOOL_STAIRS`, key `5`) Options:**
   - **Mode** toggle buttons: `Preset` | `Chain`
   - **From Floor** / **To Floor** combos (default `active_floor` → `min(active_floor + 1, floor_count - 1)`).
   - **In `Preset` mode:**
     - Layout buttons: `Straight` | `L-Turn` | `U-Switchback`
     - Climb direction combo: `North` | `East` | `South` | `West`
     - Turn side toggle (shown for `L-Turn` / `U-Switchback`): `Right (CW)` | `Left (CCW)`
     - `Steps` slider (`4..32`, default `13`), `Landing` depth slider (`8..48`, default `16`), `Fade` combo + `Min/Max` opacity sliders.
     - Dragging on canvas shows a live ghost of the complete procedural stairwell (flights + treads + landing + `1.5F` / `1F->2F` labels) and commits on release.
   - **In `Chain` mode:**
     - `Steps` slider, `Fade` combo + `Min/Max` opacity sliders.
     - Draft struct `StairChainDraft`: `bool active; int low_floor, high_floor; Rect rects[STAIRWELL_MAX_FLIGHTS]; StairClimbDir dirs[STAIRWELL_MAX_FLIGHTS]; int steps[STAIRWELL_MAX_FLIGHTS]; int count;`
     - Each drag adds a flight (auto-detecting `STAIR_CLIMB_NORTH/SOUTH/EAST/WEST` from drag delta `dx, dy`).
     - Live preview calls `stairwell_build_chain(...)` to show auto-generated landings and `1.5F` / `2.5F` labels immediately.
     - `Enter` (or `Finish` button) commits; `Backspace` removes last flight; `Esc` cancels draft.
2. **Select, Move, Resize & Inspector (`SEL_STAIRWELL`):**
   - `hit_test` checks all stairwells visible on `e->floor_index` (any flight or landing rect inflated by `tol`).
   - `select_all`, `marquee_select`, `delete_selected_objects`, `object_locked`, `set_selection_locked`, `GESTURE_MOVE` all handle `SEL_STAIRWELL` on its `owner_floor` (committing via `commit_floor`).
   - Resizing: grabbing any edge of a selected stairwell's flight or landing starts `GESTURE_STAIRWELL_RESIZE`, resizing that component cleanly with snap support and committing `owner_floor` on release.
   - `inspector_stairwell(Editor* e, int ref)`:
     - Displays `Stairwell (<low> <-> <high>)`, preset name, and owner floor.
     - `From` / `To` floor combos (if `low_floor` changes, moves the record cleanly to the new owner floor's `Level` and commits both floors).
     - `Flip Climb` button (`stairwell_flip_direction`) & `Mirror Turn` button (`stairwell_mirror_turn`).
     - Flight selector (`F1`, `F2`, ...): Direction combo, Steps slider, `z_low -> z_high` readout.
     - Landing selector (`L1`, ...) when `landing_count > 0`: Elevation `z` slider (`0.1..0.9` relative to story, displayed as e.g. `1.5F`), syncing adjacent flights' `z_high` / `z_low`.
     - Fade curve + Min/Max opacity sliders.
     - `Switch to <other floor>` button (switches view keeping the stairwell selected).
     - `Delete` button.
   - Keep `inspector_stairs` working for any remaining legacy 2D `Stairs` objects in other rooms.

---

### Step 7: Shipped Levels, Tests, Verification Scripts, and Docs

#### [MODIFY] `levels/re2-library-1f.lvl`
#### [MODIFY] `levels/re2-library-2f.lvl`
#### [MODIFY] `levels/re2-library.lvl`

- Remove the 2 `stair_connector` lines (1F, 2F) and the 6 duplicated 2D `stairs` lines in the East Storage stairwell (`312.000 -128.000` and `328.000 -129.500` on 1F, 2F, 3F).
- Add:
  - In `levels/re2-library-1f.lvl`:
    ```
    stairwell 0 1 2 3 0.000 0.680 2 312.000 -128.000 328.000 -92.000 0 13 0.000 0.500 328.000 -129.500 344.000 -91.069 2 13 0.500 1.000 312.000 -152.000 344.000 -128.000 0.500
    ```
  - In `levels/re2-library-2f.lvl`:
    ```
    stairwell 1 2 2 3 0.000 0.680 2 312.000 -128.000 328.000 -92.000 0 13 1.000 1.500 328.000 -129.500 344.000 -91.069 2 13 1.500 2.000 312.000 -152.000 344.000 -128.000 1.500
    ```
- Leave `player 316.000 -76.000 0.0000` on 3F and all other decorative 2D `stairs` untouched.

#### [MODIFY] `tests/test_level.c`

- Replace `test_stair_connectors()` with `test_stairwells()` covering:
  - Validation of valid & invalid `Stairwell` structs.
  - `stairwell_build_preset` for `STRAIGHT`, `L_TURN`, `U_TURN` across all 4 directions (`NORTH`, `EAST`, `SOUTH`, `WEST`) and both turn sides (`Left`/`Right`).
  - `stairwell_build_chain` for 2-flight L-turn, 2-flight U-switchback, and 3-flight stairwells (verifying auto-generated landings and evenly split elevations).
  - `stairwell_flip_direction` and `stairwell_mirror_turn`.
  - `stairwell_query_point` (verifying `z = 0.0`, `0.25`, `0.5` on landing, `0.75`, `1.0`, and disambiguating two stacked stairwells at the same `(x, y)` using `ref_z`).
  - `stairwell_sample_range_3d` (full upward `0->1`, full downward `1->0`, mid-stair sub-range `0.25->0.75`, and verifying monotonic `z`).
  - `level_save` / `level_load` round-trip in `ink-level 4` (including optional 4-float `player` with mid-stair `z = 0.5`).
- Update `test_stair_flight_network()` → `test_stairwell_network()`:
  - Verify `re2-library-1f.lvl` has 1 stairwell (`0->1`), `re2-library-2f.lvl` has 1 stairwell (`1->2`), `re2-library.lvl` has 0 stairwells.
  - Verify every stairwell mouth point snaps cleanly to an open `NavGrid` cell on its floor and `stairwell_query_point` evaluates to `z = 0.5` at `(328, -140)` (1.5F) and `z = 1.5` at `(328, -140)` (2.5F).

#### [MODIFY] `tools/trace_stair_path.py`
#### [MODIFY] `tools/verify_stair_smooth.sh`

- Update `PLAYER` trace line in `src/editor.c` to include `z=%.4f alpha_lo=%.3f alpha_hi=%.3f`.
- Update `tools/trace_stair_path.py` to validate:
  - Continuous monotonic `z` progression (`0.0 -> 0.5 -> 1.0 -> 1.5 -> 2.0` forward; reverse mirrored).
  - Cross-fade opacity invariant: `abs((alpha_lo + alpha_hi) - 1.0) < 0.01`, and at `1.5F` (`|z - 0.5| < 0.05`) / `2.5F` (`|z - 1.5| < 0.05`) both `alpha_lo` and `alpha_hi` are within `[0.45, 0.55]`.
  - Smooth clockwise U-loops forward and counterclockwise U-loops reverse with zero opposite-direction kinks.
- Update `tools/verify_stair_smooth.sh` to validate:
  - Zero 2D position jumps (`delta <= 55 * step_dt + 0.05`).
  - Zero 3D elevation jumps (`|dz| <= (55 * step_dt) / 24.0 + 0.05`).
  - Zero heading snaps (`d_heading <= 10 * step_dt + 0.002`).
  - Exact target `(x, y, z)` arrival and mid-landing stop test (`1F -> 1.5F -> 3F`).

#### [MODIFY] `docs/architecture.md`
#### [MODIFY] `docs/editor-ui-spec.md`

- Document the 6-tool toolbar, procedural 3D `Stairwell` data model & serialization, Preset + Flight-Chain authoring UX, 3D Dijkstra routing, and continuous `z` floor cross-fade rendering.

---

## Verification Plan

### Automated Tests

1. **Zero-warning build & core unit tests:**
   ```bash
   ./fibs build editor
   ./fibs test
   ```
   (Verify zero compiler warnings under `-Wall -Wextra -Wno-unused-parameter` and `ALL CORE TESTS PASSED`.)

2. **Full 3-floor runtime trace & continuous cross-fade checks:**
   ```bash
   tools/verify_stair_smooth.sh
   ```
   - Forward `1F (316, -76, 0.0)` → `3F (296, -95.5, 2.0)` via `tools/trace_stair_path.py`
   - Reverse `3F (296, -95.5, 2.0)` → `1F (316, -76, 0.0)` via `tools/trace_stair_path.py`
   - Smoothness & `z` continuity forward & reverse (`1F <-> 3F`)
   - Mid-landing & mid-flight edge cases:
     - `1F -> 1.5F landing (328, -140, 0.5)`: stops at `z = 0.5`, `alpha_lo = 0.5`, `alpha_hi = 0.5`
     - `1.5F landing -> 3F`: continues smoothly up without returning to 1F
     - `1.5F landing -> 1F`: descends smoothly back to 1F (`alpha_lo -> 1.0`)
     - `2.5F landing -> 1F`: descends smoothly through 2F and 1.5F to 1F

### Manual Verification

1. Open the editor (`./fibs editor`), verify toolbar has 6 tools (`Select`, `Line`, `Rectangle`, `Door`, `Stairs`, `Label`) and no `Link` tool.
2. Inspect the East Storage Room stairwell on 1F, 2F, and 3F: confirm it draws crisp treads, side rails, `1.5F` / `2.5F` landing labels, and `1F<->2F` / `2F<->3F` badges; selecting it works from any connected floor and shows the Stairwell inspector.
3. Enter Play mode (`P`), click a cell on 3F and double-click to walk from 1F → 3F:
   - Watch 1F smoothly fade from `1.0 → 0.5` as the player climbs to `1.5F` while 2F fades in `0.0 → 0.5`, then 1F fades `0.5 → 0.0` while 2F reaches `1.0`, and the same smooth cross-fade from 2F → `2.5F` → 3F.
   - Watch the floor HUD display `1.5F` / `2.5F` live during ascent/descent and the route preview fade smoothly by elevation.
4. Click directly on the `1.5F` mid-landing and double-click: confirm the player stops on `1.5F` with both 1F and 2F visible at `0.5` opacity, then walk back down to 1F or up to 3F.
5. In Edit mode, select `Stairs` (`5`) and test:
   - **Preset mode**: draw a horizontal `Straight` stair, an `L-Turn` stair, and a `U-Switchback` stair across floors.
   - **Chain mode**: draw two flights at 90° and 180°, verify the connecting landing is auto-generated and elevation splits `0.0 -> 0.5 -> 1.0`.
   - Save (`Ctrl+S`), reopen, and confirm all 3D stairwells round-trip identically.
