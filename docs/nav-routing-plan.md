# Navigation & Cross-Floor Routing Overhaul Plan

## Goal Description

Improve the multi-floor and single-floor navigation system in `ink-ribbon-2` (`src/nav.h`, `src/nav.c`, `src/editor.c`) to eliminate routing spikes to unexpected nav cells, fix geometric/state bugs in floor transitions and door smoothing, generalize multi-stairwell cross-floor route planning, and substantially improve pathfinding, smoothing, and nav-grid build performance.

This plan is written as a self-contained implementation specification for **DeepSeek v4.1 Flash** (or another coding agent). Every root cause is mapped to exact files, line numbers, data structures, code changes, invariants, and verification commands.

### Root Causes Identified (Verified on Live Traces)

1. **Unconditional stair approach insertion causes 180° hairpin spikes (`src/editor.c:2309-2341`, `2938-2956`)**
   - `plan_cross_route` always inserts every switchback / far-end approach point (`out[0..2]` or `far_end_approach`) even when the player is already midway up the stair run or on the top landing.
   - Live traces confirmed 180° spikes at `(324.0, -101.2)` (forward from top landing/left run) and `(340.0, -101.2)` (reverse from right run).
   - Hardcoded offsets (`min.y - 14.0f`, `sibling_mid = 320.0f` landing on a cell boundary) can also fall inside walls or outside tight landings.
2. **Wall-blind `nav_nearest_open_cell` snaps across walls and dividers (`src/editor.c:1873-1897`)**
   - Scans concentric rings up to 24 world units purely by Euclidean grid distance, ignoring walls, stair rails, and connected components. Any blocked query point can snap through a wall into an adjacent room or across the stairwell divider.
3. **`floors[b]` clobber bug & skipped arc entry in `smooth_route_pieces` (`src/editor.c:2828-2840`)**
   - In the joint-rounding loop, `floors[b + k] = k < half ? floors[b - 1] : floors[b];` overwrites `floors[b]` on `k = 0`, so every subsequent `k >= half` reads the clobbered `floors[b - 1]`. Live reverse traces showed `ROUTE_LINK exit_floor=2` instead of `1` and the floor tag changing 6 indices too late.
   - Furthermore, remapping `links[i].exit_point = b + half` causes `try_stair_transition` to jump `player_path_index` past the first half of the turn arc (`b .. b + half - 1`).
4. **Double smoothing explodes point counts (300–590 points) and breaks joint rounding (`src/editor.c:2382-2411`, `2645-2663`, `2720-2761`)**
   - Both `plan_cross_route` and `build_waypoint_path` smooth each individual sub-leg via `nav_smooth_path` (producing dense 0.5-unit Bezier samples) and then feed the already-dense polyline into `nav_smooth_polyline` / `nav_round_waypoints`, subdividing every 0.5-unit sample into 8 more points (~0.08-unit spacing). This wastes thousands of `nav_line_clear` calls, risks overflowing `NAV_MAX_PATH` (4096), and prevents actual leg joints from rounding cleanly because `l0` shrinks to `0.5` units.
5. **Post-routing point mutation in `plan_cross_route` (`src/editor.c:2669-2684`, `2933-2935`, `3068-3092`)**
   - `plan_cross_route` routes to raw `flight->exit`, then shifts the last point laterally (`max.x - 4.0f`) and snaps it to `exit_cell`'s center *after* routing, leaving an unvalidated sideways kink.
   - `append_route_leg_points` always starts its appended leg at `nav_cell_center(nav, from_cell)` even when the previous point `from` is elsewhere, creating a sideways/backward spike.
6. **Floor-BFS ignores reachability and multiple stairwells (`src/editor.c:2850-2906`)**
   - `plan_cross_route` picks the first `StairFlight` in array order that visits each floor. If a floor has two stairwells (e.g., West and East) or the first Link is in a disconnected room, it either fails or detours across the whole building.
7. **Single-floor smoothing bugs in `src/nav.c`**
   - **Door cubic Bezier sign bug (`src/nav.c:921`, `945-949`)**: `normal` always points `+X`/`+Y` and is never negated when traveling `-X`/`-Y` (unlike the fallback at line 993). Westbound/northbound door curves bend backwards at the doorway.
   - **Multi-door segment bug (`src/nav.c:916-1006`)**: If one LOS segment crosses two doors, the second door reuses full `(a, b)`, appending a backwards loop from `b` back toward `a`.
   - **Unvalidated door warp (`src/nav.c:836-872`)**: Warps filtered vertices within 40 units of a door without checking `nav_line_clear`, which can push vertices into adjacent walls.
   - **Midpoint-only `stair_shortcut_ok` (`src/nav.c:785-795`)**: Only checks `rect_contains(stair_rect, mid)`, allowing diagonal shortcuts through stair treads whenever the segment midpoint falls outside the stair rect.
   - **Latent buffer overflow & shadowed variable (`src/nav.c:1061`, `1083-1088`)**: `Vec2 arc[40]` while `steps` clamps to `48`; `float sn = sinf(half)` shadows `int sn`.
   - **Latent A* heap overflow (`src/nav.c:1170-1171`, `1208`)**: Lazy-deletion pushes duplicate cells into `heap[NAV_MAX_CELLS]` without bounds checks or `decrease_key`.
8. **Runtime handoff edge cases (`src/editor.c:1974-1998`, `3220-3223`, `3589-3624`)**
   - `trim_path_start` can drop across a floor boundary (`player_path_floor[0] != player_path_floor[1]`).
   - `stair_hold` is cleared on zero-movement pivot frames (`from == to`).
   - `update_player_step` only checks `try_stair_transition` once per frame on the chord `(start_pos, pos)` instead of per sub-segment inside the `while (remaining > 0)` loop.
   - `shared_nav_origin` cache drift: editing one floor can shift `shared_nav_origin(e)` without invalidating other floors' cached grids.
9. **Major performance bottlenecks (`src/nav.c`)**
   - `line_clear_of_walls` recomputes `wall_solid_spans` (`O(W × D × W)` via linear `level_wall_by_id_const`) and `stair_rails` on **every** `nav_line_clear` call.
   - `nav_line_clear` steps every `0.5` world units instead of using a 2D grid DDA.
   - `nav_build_at` ignores `near_index` in `point_clear_of_cached`, recomputes `level_shape_loop_polygon` per cell in `inside_any_shape_loop`, checks every undirected nav edge twice, and allocates a 160 KB `center[NAV_MAX_CELLS]` array on the stack.
   - `nav_find_path` zeroes all `NAV_MAX_CELLS` arrays (`O(total)`) on every query and has no O(1) connected-component early-out.

---

## Preserved Contracts & Implementation Constraints

- Save format (`ink-level 4`) and `Level` / `StairFlight` structs are **unchanged** — no `.lvl` migration needed.
- Existing `NavGrid` public functions (`nav_build`, `nav_build_at`, `nav_find_path`, `nav_smooth_path`, `nav_line_clear`, etc.) keep their exact signatures so all existing tests in `tests/test_level.c` continue to work.
- `NavGrid` remains a **plain value-copyable struct** (no heap allocations inside `NavGrid`, stack size ~110 KB so `NavGrid navs[3]` in `tests/test_level.c` stays safe).
- All existing verification harnesses (`./fibs test`, `tools/verify_stair_path.sh`, `tools/verify_stair_smooth.sh`, `tools/verify_cross.sh`, `tools/verify_link.sh`) must continue to pass with **zero compiler warnings** under `-Wall -Wextra -Wno-unused-parameter`.
- Dead unused function `nav_segment_clear_soft` (and its sole static helper `edge_clear_of_walls`) is removed from `src/nav.h` / `src/nav.c`.

---

## Architecture Overview

```mermaid
flowchart TD
    subgraph Core["src/nav.h & src/nav.c (Core Library)"]
        NB["nav_build_at\n• Precompute door list, shape polygons+AABBs\n• Build NavNearIndex once; use for points & edges\n• Store compact solid_segs[] on NavGrid\n• Compute 16-bit component[] via BFS"]
        NS["nav_nearest_open_cell_clear\n• Wall-crossing-aware ring search\n• Component-aware preference"]
        AStar["nav_find_path\n• O(1) component early-out\n• O(1) generation-counter init\n• Binary heap with decrease_key (no overflow)\n• Subtle tie-breaker for straight lanes"]
        DDA["nav_line_clear\n• Fast solid_segs[] AABB + distance check\n• Exact 2D Grid DDA (Amanatides-Woo)"]
        Smooth["Composable 3-Stage Smoothing\n1. nav_filter_path (LOS + Liang-Barsky stair guard)\n2. nav_center_doors (validated warp + fixed cubic normal + multi-door split)\n3. nav_round_polyline_ex (single-pass adaptive arcs, pinned joints)"]
    end

    subgraph Editor["src/editor.c (Play Mode & Cross-Floor)"]
        Cache["cached_floor_nav\n• Per-floor cell-aligned nav_build\n• No cross-floor origin drift"]
        Planner["plan_cross_route\n• Dijkstra over reachable (floor, Link) edges\n• Progress-aware stair approach (no 180° spikes)\n• Pre-snapped exit points before routing\n• Single-pass smoothing per floor piece\n• Fixed floors[b] tag & exit_point mapping"]
        WP["build_waypoint_path\n• Concatenate LOS+door-centered legs\n• Single rounding pass (no double-smoothing)"]
        Step["update_player_step & try_stair_transition\n• Per-subsegment crossing test\n• Guard trim_path_start at floor boundaries\n• Only clear stair_hold after actual movement\n• Smoothed unplanned walk-out"]
    end

    Cache --> NB
    Planner --> NS
    Planner --> AStar
    Planner --> Smooth
    WP --> AStar
    WP --> Smooth
    Smooth --> DDA
    Step --> DDA
```

---

## Proposed Changes

Order of implementation: **Component 1 (`src/nav.h`, `src/nav.c`) -> Component 2 (`src/editor.c`) -> Component 3 (`tests/test_level.c`) -> Component 4 (`docs/architecture.md` & Full Verification)**.

### Component 1: Core Navigation Grid, A*, DDA, and Composable Smoothing

#### [MODIFY] `src/nav.h`

1. Add constants and `NavSolidSeg` struct:
   ```c
   #define NAV_MAX_SOLID_SEGS 1536

   typedef struct {
       Vec2 a;
       Vec2 b;
   } NavSolidSeg;
   ```
2. Extend `NavGrid` with precomputed solid obstacle segments and per-cell connected component IDs (keeps `NavGrid` value-copyable and ~110 KB total):
   ```c
   typedef struct {
       float cell;
       float radius;
       Vec2 origin;
       int cols;
       int rows;
       bool built;
       const Level* level;
       NavDoor doors[LEVEL_MAX_DOORS];
       int door_count;
       NavSolidSeg solid_segs[NAV_MAX_SOLID_SEGS];
       int solid_seg_count;
       bool solid_segs_complete;
       bool open[NAV_MAX_CELLS];
       /* 0 = closed/unassigned; >= 1 identifies the connected walkable region. */
       uint16_t component[NAV_MAX_CELLS];
       /* Bit per direction: E, W, S, N, NE, NW, SE, SW. */
       unsigned char links[NAV_MAX_CELLS];
   } NavGrid;
   ```
   *(Also fixes the comment above `links` from `E, W, N, S` to `E, W, S, N` to match bits `0=E, 1=W, 2=S, 3=N` used everywhere in `nav.c`.)*
3. Remove unused `nav_segment_clear_soft`.
4. Add new public API declarations:
   ```c
   /* Connected component ID (> 0) of an open cell, or 0 when closed/invalid. */
   uint16_t nav_cell_component(const NavGrid* nav, int index);
   bool nav_cells_connected(const NavGrid* nav, int a, int b);

   /* True when the segment (a, b) does not cross any solid wall span or stair
      rail (exact 0-clearance crossing check, used for same-side snapping). */
   bool nav_segment_uncrossed(const NavGrid* nav, Vec2 a, Vec2 b);

   /* Wall- and component-aware nearest open cell search around world point p.
      Prefers an open cell on the same side of walls (no crossing) and in
      prefer_component (when > 0). Returns -1 if none within max_rings. */
   int nav_nearest_open_cell_clear(const NavGrid* nav, Vec2 p, int max_rings,
                                   uint16_t prefer_component);

   /* Stage 1: Convert raw A* cell indices into a line-of-sight simplified
      polyline (respecting stair-tread alignment). Returns point count. */
   int nav_filter_path(const NavGrid* nav, const int* cells, int count,
                       Vec2* out, int max);

   /* Stage 2: Warp nearby vertices (with clearance validation) and route
      smoothly through doorway centres. Sets out_pinned[i] = true on points
      that must not be re-rounded (door centres and cubic curve samples).
      out_pinned may be NULL. Returns point count. */
   int nav_center_doors(const NavGrid* nav, const Vec2* pts, int count,
                        Vec2* out, bool* out_pinned, int max);

   /* Stage 3: Adaptive quadratic Bezier corner rounding. Vertices with
      pinned[i] == true are kept verbatim. Vertices with tight_flags[i] == true
      use tight_radius_cap / tight_max_dev (for queued waypoints); other corners
      use radius_cap / 0.0f. Either flag array may be NULL. */
   int nav_round_polyline_ex(const NavGrid* nav, const Vec2* pts, int count,
                             float radius_cap, float tight_radius_cap,
                             float tight_max_dev, const bool* pinned,
                             const bool* tight_flags, Vec2* out, int max);
   ```

---

#### [MODIFY] `src/nav.c`

Implement the following changes in `src/nav.c`:

##### 1.1 Precompute doors once and eliminate `level_wall_by_id_const` inside `wall_solid_spans`
- Change `wall_solid_spans` to take `const NavDoor* doors, int door_count` instead of scanning `level->doors[]` + `level_wall_by_id_const(...)`:
  ```c
  static int wall_solid_spans_doors(const NavDoor* doors, int door_count,
                                    const Wall* wall, float radius,
                                    float* t0, float* t1, int max) {
      float len = wall_length(wall);
      if (len <= 0.0001f) return 0;
      float pad = radius / len;
      float holes[LEVEL_MAX_DOORS * 2];
      int hole_count = 0;
      bool vertical = wall_is_vertical(wall);
      for (int i = 0; i < door_count; i++) {
          const NavDoor* d = &doors[i];
          if (d->vertical != vertical) continue;
          float t = point_segment_t(d->center, wall->a, wall->b);
          Vec2 on = segment_point(wall->a, wall->b, t);
          if (v2_dist(d->center, on) > 0.5f) continue;
          float half = d->half / len;
          float a = clampf(t - half - pad, 0.0f, 1.0f);
          float b = clampf(t + half + pad, 0.0f, 1.0f);
          if (b <= a) continue;
          holes[hole_count * 2] = a;
          holes[hole_count * 2 + 1] = b;
          hole_count++;
      }
      /* Keep existing insertion sort + complement interval extraction */
      ...
  }
  ```
- In `nav_build_at`, `nav->doors[]` is already populated at lines 404–424 before spans are computed, so `wall_solid_spans_doors(nav->doors, nav->door_count, ...)` drops right in and eliminates O(W) wall lookups per door.

##### 1.2 Store precomputed solid segments on `NavGrid`
- During `nav_build_at`, immediately after computing `solid_spans[]` and `rails[]`, fill `nav->solid_segs[]`:
  ```c
  nav->solid_seg_count = 0;
  nav->solid_segs_complete = true;
  for (int i = 0; i < level->wall_count; i++) {
      const Wall* w = &level->walls[i];
      for (int k = 0; k < solid_spans[i].count; k++) {
          if (nav->solid_seg_count >= NAV_MAX_SOLID_SEGS) {
              nav->solid_segs_complete = false;
              break;
          }
          nav->solid_segs[nav->solid_seg_count++] = (NavSolidSeg){
              segment_point(w->a, w->b, solid_spans[i].t0[k]),
              segment_point(w->a, w->b, solid_spans[i].t1[k]),
          };
      }
  }
  for (int r = 0; r < rail_count; r++) {
      if (nav->solid_seg_count >= NAV_MAX_SOLID_SEGS) {
          nav->solid_segs_complete = false;
          break;
      }
      nav->solid_segs[nav->solid_seg_count++] = (NavSolidSeg){
          rails[r][0], rails[r][1]
      };
  }
  ```

##### 1.3 Speed up `nav_build_at` (point checks, shape loops, symmetric edges, zero 160 KB stack array, connected components)
1. **Inline cell center helper**: Replace the 160 KB stack array `Vec2 center[NAV_MAX_CELLS]` with:
   ```c
   static inline Vec2 cell_center_xy(const NavGrid* nav, int x, int y) {
       return v2(nav->origin.x + (x + 0.5f) * nav->cell,
                 nav->origin.y + (y + 0.5f) * nav->cell);
   }
   ```
2. **Use `near_index` for `point_clear_of_cached`**:
   - Write `nav_point_clear_near(level, spans, rails, idx, nav, p, radius)` querying only the bucket `slot = nav_bucket_y(nav, p.y) * nav->cols + nav_bucket_x(nav, p.x)` (because `nav_near_add` already pads every padded wall span and rail by `nav->radius` when inserting into buckets, the single bucket is exact).
   - Fall back to linear scan (passing precomputed `rails, rail_count` — NOT rebuilding `stair_rails`) only if `idx->full`.
3. **Precompute closed shape polygons + AABBs once before the cell loop**:
   - In the `!player_present` branch of `nav_build_at`, extract all shape loops with `count >= 3` once into static scratch storage (`static Vec2 shape_verts[LEVEL_MAX_WALLS * 2]`, `int shape_off[LEVEL_MAX_SHAPES]`, `int shape_len[LEVEL_MAX_SHAPES]`, `Rect shape_box[LEVEL_MAX_SHAPES]`, `int shape_poly_count`).
   - For each clear cell `c`, test `rect_contains(shape_box[s], c)` before `point_in_polygon(...)`.
4. **Symmetric edge link building**:
   - Clear `nav->links[0..total-1] = 0`.
   - Pass 1 (cardinal edges — test only East `(x+1, y)` and South `(x, y+1)`):
     - If `x + 1 < cols && open[i + 1] && edge_clear_of_cached(...)`: set `links[i] |= (1u << 0)` (E) and `links[i + 1] |= (1u << 1)` (W).
     - If `y + 1 < rows && open[i + cols] && edge_clear_of_cached(...)`: set `links[i] |= (1u << 2)` (S) and `links[i + cols] |= (1u << 3)` (N).
   - Pass 2 (diagonal edges — test only SE `(x+1, y+1)` and SW `(x-1, y+1)`):
     - For SE (`j = i + cols + 1`): require `(links[i] & (1u<<0)) && (links[i] & (1u<<2))` AND `(links[j] & (1u<<1)) && (links[j] & (1u<<3))` and `edge_clear_of_cached(...)`:
       - Set `links[i] |= (1u << 6)` (SE) and `links[j] |= (1u << 5)` (NW).
     - For SW (`x > 0 && y + 1 < rows`, `j = i + cols - 1`): require `(links[i] & (1u<<1)) && (links[i] & (1u<<2))` AND `(links[j] & (1u<<0)) && (links[j] & (1u<<3))` and `edge_clear_of_cached(...)`:
       - Set `links[i] |= (1u << 7)` (SW) and `links[j] |= (1u << 4)` (NE).
5. **Compute connected component IDs (`nav->component[]`)**:
   - After building `nav->links[]`, run one BFS pass over `0..total-1` using `static int queue[NAV_MAX_CELLS]`:
     ```c
     memset(nav->component, 0, (size_t)total * sizeof(nav->component[0]));
     uint16_t comp = 0;
     static const int dx8[8] = { 1, -1, 0, 0, 1, -1, 1, -1 };
     static const int dy8[8] = { 0, 0, 1, -1, -1, -1, 1, 1 };
     for (int seed = 0; seed < total; seed++) {
         if (!nav->open[seed] || nav->component[seed] != 0) continue;
         if (comp < UINT16_MAX) comp++;
         int head = 0, tail = 0;
         nav->component[seed] = comp;
         queue[tail++] = seed;
         while (head < tail) {
             int cur = queue[head++];
             int cx = cur % nav->cols;
             int cy = cur / nav->cols;
             unsigned char mask = nav->links[cur];
             for (int d = 0; d < 8; d++) {
                 if (!(mask & (1u << d))) continue;
                 int nx = cx + dx8[d];
                 int ny = cy + dy8[d];
                 int nxt = ny * nav->cols + nx;
                 if (nav->open[nxt] && nav->component[nxt] == 0) {
                     nav->component[nxt] = comp;
                     queue[tail++] = nxt;
                 }
             }
         }
     }
     ```
   - Implement `nav_cell_component` and `nav_cells_connected`.

##### 1.4 Fast `line_clear_of_walls`, `nav_segment_uncrossed`, `nav_nearest_open_cell_clear`, and 2D Grid DDA `nav_line_clear`
1. **Fast `nav_line_clear_of_walls(const NavGrid* nav, Vec2 a, Vec2 b, float radius)`**:
   - When `nav->solid_segs_complete`:
     ```c
     float minx = fminf(a.x, b.x) - radius;
     float maxx = fmaxf(a.x, b.x) + radius;
     float miny = fminf(a.y, b.y) - radius;
     float maxy = fmaxf(a.y, b.y) + radius;
     float thresh = radius - 0.001f;
     for (int i = 0; i < nav->solid_seg_count; i++) {
         Vec2 c = nav->solid_segs[i].a;
         Vec2 d = nav->solid_segs[i].b;
         if (fmaxf(c.x, d.x) < minx || fminf(c.x, d.x) > maxx ||
             fmaxf(c.y, d.y) < miny || fminf(c.y, d.y) > maxy) {
             continue;
         }
         if (segment_crosses(a, b, c, d)) return false;
         if (segment_distance(a, b, c, d) < thresh) return false;
     }
     return true;
     ```
   - Otherwise fall back to full `line_clear_of_walls` (updated to use `wall_solid_spans_doors(nav->doors, nav->door_count, ...)`).
2. **`nav_segment_uncrossed(const NavGrid* nav, Vec2 a, Vec2 b)`**:
   - Same bbox check with `pad = 0.001f`, checking `if (segment_crosses(a, b, c, d)) return false;` over `nav->solid_segs[]` (or fallback).
3. **`nav_nearest_open_cell_clear(const NavGrid* nav, Vec2 p, int max_rings, uint16_t prefer_component)`**:
   - Compute `cx = (int)floorf((p.x - nav->origin.x) / nav->cell)`, `cy = (int)floorf((p.y - nav->origin.y) / nav->cell)`.
   - If `(cx, cy)` is in bounds and open and (`prefer_component == 0 || nav->component[cell] == prefer_component`), return `cell`.
   - Otherwise scan `[cx - max_rings, cx + max_rings] × [cy - max_rings, cy + max_rings]` (clamped to `[0, cols-1] × [0, rows-1]`) ranking candidates in 4 tiers:
     - Tier 0 (best): `open && (prefer_component == 0 || comp == prefer_component) && nav_segment_uncrossed(nav, p, center)`
     - Tier 1: `open && nav_segment_uncrossed(nav, p, center)`
     - Tier 2 (fallback): `open && (prefer_component == 0 || comp == prefer_component)`
     - Tier 3 (last resort): `open`
     - Within the best non-empty tier, pick the minimum exact world distance `v2_dist(p, center)`.
4. **2D Grid DDA in `nav_line_clear(const NavGrid* nav, Vec2 a, Vec2 b)`**:
   - First check `nav_line_clear_of_walls(nav, a, b, nav->radius)`.
   - Then run exact grid traversal from `(x0, y0)` to `(x1, y1)`:
     ```c
     int x = (int)floorf((a.x - nav->origin.x) / nav->cell);
     int y = (int)floorf((a.y - nav->origin.y) / nav->cell);
     int ex = (int)floorf((b.x - nav->origin.x) / nav->cell);
     int ey = (int)floorf((b.y - nav->origin.y) / nav->cell);
     if (x < 0 || y < 0 || x >= nav->cols || y >= nav->rows) return false;
     if (ex < 0 || ey < 0 || ex >= nav->cols || ey >= nav->rows) return false;
     if (!nav->open[y * nav->cols + x] || !nav->open[ey * nav->cols + ex]) {
         return false;
     }
     if (x == ex && y == ey) return true;

     float dx = b.x - a.x;
     float dy = b.y - a.y;
     int sx = dx > 0.0f ? 1 : (dx < 0.0f ? -1 : 0);
     int sy = dy > 0.0f ? 1 : (dy < 0.0f ? -1 : 0);
     float t_dx = sx != 0 ? fabsf(nav->cell / dx) : FLT_MAX;
     float t_dy = sy != 0 ? fabsf(nav->cell / dy) : FLT_MAX;
     float t_max_x = FLT_MAX;
     if (sx > 0) t_max_x = (nav->origin.x + (float)(x + 1) * nav->cell - a.x) / dx;
     else if (sx < 0) t_max_x = (nav->origin.x + (float)x * nav->cell - a.x) / dx;
     float t_max_y = FLT_MAX;
     if (sy > 0) t_max_y = (nav->origin.y + (float)(y + 1) * nav->cell - a.y) / dy;
     else if (sy < 0) t_max_y = (nav->origin.y + (float)y * nav->cell - a.y) / dy;

     int budget = abs(ex - x) + abs(ey - y) + 2;
     while ((x != ex || y != ey) && budget-- > 0) {
         if (x == ex) t_max_x = FLT_MAX;
         if (y == ey) t_max_y = FLT_MAX;
         if (t_max_x < t_max_y) {
             x += sx;
             t_max_x += t_dx;
         } else {
             y += sy;
             t_max_y += t_dy;
         }
         if (x < 0 || y < 0 || x >= nav->cols || y >= nav->rows) return false;
         if (!nav->open[y * nav->cols + x]) return false;
     }
     return x == ex && y == ey;
     ```
     *(Include `<float.h>` in `src/nav.c` for `FLT_MAX`.)*

##### 1.5 Fix `stair_shortcut_ok` using exact Liang-Barsky rect clipping
Replace the midpoint-only check (`src/nav.c:785-795`):
```c
static bool segment_clip_rect(Vec2 a, Vec2 b, Rect r, float* out_t0,
                              float* out_t1) {
    float t0 = 0.0f, t1 = 1.0f;
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    const float p[4] = { -dx, dx, -dy, dy };
    const float q[4] = { a.x - r.min.x, r.max.x - a.x,
                         a.y - r.min.y, r.max.y - a.y };
    for (int i = 0; i < 4; i++) {
        if (fabsf(p[i]) <= 1e-6f) {
            if (q[i] < 0.0f) return false;
            continue;
        }
        float t = q[i] / p[i];
        if (p[i] < 0.0f) {
            if (t > t1) return false;
            if (t > t0) t0 = t;
        } else {
            if (t < t0) return false;
            if (t < t1) t1 = t;
        }
    }
    if (t0 > t1) return false;
    *out_t0 = t0;
    *out_t1 = t1;
    return true;
}

static bool stair_shortcut_ok(const NavGrid* nav, Vec2 a, Vec2 b) {
    if (!nav->level) return true;
    for (int i = 0; i < nav->level->stairs_count; i++) {
        const Stairs* st = &nav->level->stairs[i];
        if (st->dir == STAIRS_V && fabsf(a.x - b.x) < 0.01f) continue;
        if (st->dir == STAIRS_H && fabsf(a.y - b.y) < 0.01f) continue;
        Rect r = level_stairs_rect(st);
        float t0 = 0.0f, t1 = 0.0f;
        if (!segment_clip_rect(a, b, r, &t0, &t1)) continue;
        Vec2 p0 = v2_lerp(a, b, t0);
        Vec2 p1 = v2_lerp(a, b, t1);
        /* Reject non-axis-aligned shortcuts that cut across a stair run. */
        if (v2_dist(p0, p1) > 2.0f) return false;
    }
    return true;
}
```

##### 1.6 Fix & Split Smoothing into 3 Composable Stages (`nav_filter_path`, `nav_center_doors`, `nav_round_polyline_ex`)
1. **`nav_filter_path`**: Extract lines 800–831 of `src/nav.c` (deduplicate cell centers + greedy LOS filter using `nav_line_clear && stair_shortcut_ok`).
2. **`nav_center_doors`**: Extract lines 836–1016 of `src/nav.c` with **four critical fixes**:
   - **Fix 1 (Validated door warp)**: When shifting `warped[j]` toward `nd->center` within `radius = 40.0f`, verify `nav_line_clear(nav, warped[j - 1], candidate)` and `nav_line_clear(nav, candidate, warped[j + 1])`. If not clear, try half shift (`0.5f * delta * w`), and if still not clear, skip warping `j`.
   - **Fix 2 (Cubic door curve normal sign)**: Immediately after computing `Vec2 normal = nd->vertical ? v2(1.0f, 0.0f) : v2(0.0f, 1.0f);`, align `normal` with the segment direction:
     ```c
     if (v2_dot(v2_sub(b, a), normal) < 0.0f) {
         normal = v2_scale(normal, -1.0f);
     }
     ```
     *(Remove the now-redundant swap on lines 993–997 since `normal` is already directed from `a` to `b`.)*
   - **Fix 3 (Multi-door segment split)**: When `hit_count > 1` on segment `(a, b)`, compute per-door sub-endpoints:
     ```c
     Vec2 p0 = h == 0 ? a : v2_lerp(a, b, (hits[h - 1] + hits[h]) * 0.5f);
     Vec2 p3 = h == hit_count - 1
                   ? b
                   : v2_lerp(a, b, (hits[h] + hits[h + 1]) * 0.5f);
     ```
     And for the fallback `before`/`after` distances, measure relative to `p0..nd->center` and `nd->center..p3` rather than full `a..b`.
   - **Fix 4 (Validate cubic & fallback against `nav_line_clear`, and pin all cubic samples)**:
     - Validate cubic curve segments with `nav_line_clear(nav, curve[k - 1], curve[k])` (checks both walls AND open cells).
     - When `curve_clear` is true, set `out_pinned[rn] = true` for **every** appended cubic sample `k = 1 .. cn - 1` (except `p3` when `h == hit_count - 1`, which is `b` and will be rounded normally as the next corner if not a door). That prevents Stage 3 from re-rounding the smooth cubic curve into 500 points.
     - In the fallback (`before`, `nd->center`, `after`), shrink `d_before` / `d_after` (e.g. `1.0f, 0.5f, 0.0f`) until `nav_line_clear` accepts `(routed[rn - 1], before)` and `(before, nd->center)` (and similarly for `after`), omitting `before`/`after` if blocked so it never clips a wall.
3. **`nav_round_polyline_ex`**: Update `round_polyline_cap` (`src/nav.c:1026-1126`):
   - Increase `Vec2 arc[40]` to `Vec2 arc[52]` and clamp `steps <= 48` (fixes buffer overflow hazard).
   - Rename `float sn = sinf(half);` to `float sin_half = sinf(half);` (eliminates shadowing of `int sn`).
   - Accept `const bool* pinned` and `const bool* tight_flags`, plus `radius_cap`, `tight_radius_cap`, `tight_max_dev`.
   - For vertex `i`:
     - If `pinned && pinned[i]`: emit `cur` verbatim and `continue`.
     - If `dot > 0.996f` (turn < ~5.1°, e.g., nearly collinear or already-sampled curve): emit `cur` verbatim and `continue`.
     - Choose `(cap, max_dev)` = `(tight_radius_cap, tight_max_dev)` when `tight_flags && tight_flags[i]`, else `(radius_cap, 0.0f)`.
4. Keep existing convenience wrappers compatible:
   - `nav_smooth_path`: calls `nav_filter_path` -> `nav_center_doors` -> `nav_round_polyline_ex(..., 10.0f, 0.0f, 0.0f, pinned, NULL, ...)`.
   - `nav_smooth_polyline`: deduplicates -> `nav_round_polyline_ex(..., 10.0f, 0.0f, 0.0f, NULL, NULL, ...)`.
   - `nav_round_waypoints`: deduplicates -> `nav_round_polyline_ex(..., 5.0f, 5.0f, 1.8f, NULL, NULL, ...)`.

##### 1.7 Upgrade `nav_find_path` (O(1) init, `decrease_key` heap, O(1) component early-out, tie-breaker)
In `src/nav.c:1164-1225`:
- Early-out:
  ```c
  if (!nav_cell_is_open(nav, start) || !nav_cell_is_open(nav, goal)) return 0;
  if (start == goal) {
      if (max > 0) out[0] = start;
      return max > 0 ? 1 : 0;
  }
  if (nav->component[start] != 0 &&
      nav->component[start] != nav->component[goal]) {
      return 0;
  }
  ```
- Generation-counter O(1) reset:
  ```c
  static uint32_t search_gen = 0;
  static uint32_t cell_gen[NAV_MAX_CELLS];
  static int came_from[NAV_MAX_CELLS];
  static float g_score[NAV_MAX_CELLS];
  static bool closed[NAV_MAX_CELLS];
  static int heap[NAV_MAX_CELLS];
  static float heap_cost[NAV_MAX_CELLS];
  static int heap_pos[NAV_MAX_CELLS]; /* -1 when not in heap */

  search_gen++;
  if (search_gen == 0) {
      memset(cell_gen, 0, sizeof cell_gen);
      search_gen = 1;
  }
  ```
  Whenever accessing cell `c`: if `cell_gen[c] != search_gen`, initialize `cell_gen[c] = search_gen; came_from[c] = -1; g_score[c] = INFINITY; closed[c] = false; heap_pos[c] = -1;`.
- Indexed binary min-heap (`heap_push_or_decrease` and `heap_pop`):
  - Maintain `heap_pos[heap[i]] = i` on every swap.
  - When `heap_pos[next] >= 0`, update `heap_cost[heap_pos[next]] = f` and sift up — guarantees `heap_count <= total <= NAV_MAX_CELLS`, eliminating the heap overflow bug.
- Subtle heuristic tie-breaking:
  - Multiply `heuristic(nav, next, goal)` by `1.0005f` (keeps paths optimal on grids up to 2000 cells while collapsing equal-`f` search diamonds and eliminating unnecessary zigzags).

---

### Component 2: Editor Cross-Floor Planner, Waypoints, and Runtime Transitions

#### [MODIFY] `src/editor.c`

##### 2.1 Eliminate `shared_nav_origin` cache drift (`src/editor.c:577-618`)
- Because `nav_build` already snaps each floor's `origin` to an exact multiple of `NAV_CELL_SIZE` (`floorf((bounds.min - pad) / 8) * 8`), all floors automatically share identical world cell centers `(8k + 4, 8m + 4)`.
- Replace `nav_build_at(..., shared_nav_origin(e))` in `cached_floor_nav` with:
  ```c
  bool ok = nav_build(&e->floor_nav[floor], level, NAV_CELL_SIZE, PLAYER_RADIUS);
  ```
- Remove `shared_nav_origin` (avoids unused-function warning). Editing Floor 1 can no longer desync Floors 2 or 3, and smaller floors build smaller, faster grids.

##### 2.2 Replace all `nav_nearest_open_cell` calls with `nav_nearest_open_cell_clear`
- Delete the old wall-blind `static int nav_nearest_open_cell(...)` (`src/editor.c:1873-1897`).
- Update all callers (`set_play_mode`, `player_command`, `build_waypoint_path`, `stair_entry_goal_cell`, `plan_cross_route`, `try_stair_transition`) to call `nav_nearest_open_cell_clear(nav, world_pos, 3, prefer_comp)`:
  - When routing from a known `start_cell`, pass `prefer_comp = nav_cell_component(nav, start_cell)` so snapped approach/gate/exit cells are guaranteed reachable in the same connected component and on the same side of walls.
  - When snapping the player's own position (e.g. `set_play_mode`, `player_command`), pass `prefer_comp = 0` (still wall-crossing-aware so the player never teleports across a wall).

##### 2.3 Progress-aware & geometry-aware stair approach/exit planning (`src/editor.c:2156-2342`, `2597-2641`)
1. **Landing cell finder helper (`stair_landing_cell`)**:
   ```c
   /* Find an open cell on the landing just past a run edge, staying on the
      same side of walls as `anchor` (inside the run) and in `comp`. */
   static int stair_landing_cell(const NavGrid* nav, Vec2 anchor,
                                 Vec2 preferred, uint16_t comp) {
       int c = nav_cell_at_world(nav, preferred);
       if (nav_cell_is_open(nav, c) &&
           (comp == 0 || nav_cell_component(nav, c) == comp) &&
           nav_segment_uncrossed(nav, anchor, nav_cell_center(nav, c))) {
           return c;
       }
       for (int step = 1; step <= 6; step++) {
           float t = (float)step / 6.0f;
           Vec2 probe = v2_lerp(preferred, anchor, t);
           int pc = nav_cell_at_world(nav, probe);
           if (nav_cell_is_open(nav, pc) &&
               (comp == 0 || nav_cell_component(nav, pc) == comp) &&
               nav_segment_uncrossed(nav, anchor, nav_cell_center(nav, pc))) {
               return pc;
           }
       }
       return nav_nearest_open_cell_clear(nav, preferred, 2, comp);
   }
   ```
2. **Progress-aware `stair_route_approach_cells`** (replaces raw world-point `stair_route_approach_points`):
   - Signature:
     ```c
     static int stair_route_approach_cells(const Level* level,
                                           const NavGrid* nav,
                                           const StairFlight* flight,
                                           Vec2 start_pos, int start_cell,
                                           int goal_cell, int* out_cells,
                                           int max);
     ```
   - Compute `comp = nav_cell_component(nav, start_cell)`, `line_center = stair_entry_center(flight)`, `host = stair_entry_host_run(level, flight, &host_rect)`.
   - **Case A: Southbound switchback on `STAIRS_V`** (`host && host->dir == STAIRS_V && flight->dir == STAIR_FLIGHT_SOUTH` and `entry` near `min.y` or `max.y`, with `sibling = stair_sibling_run(...)`):
     - Compute the 3 canonical approach cells cleanly (nudging `sibling_mid + 0.5f` off the exact cell boundary so `[312, 328]` consistently selects column `324` matching the verified clockwise path, clamped inside `sibling_rect`):
       - `c0`: `stair_landing_cell(nav, v2(sibling_lane, sibling_rect.max.y - 4.0f), v2(sibling_lane, sibling_rect.max.y - 12.0f), comp)` (sibling run foot)
       - `c1`: `stair_landing_cell(nav, v2(sibling_lane, sibling_rect.min.y + 4.0f), v2(sibling_lane, sibling_rect.min.y - 14.0f), comp)` (sibling top landing)
       - `c2`: `stair_landing_cell(nav, v2(host_east, host_rect.min.y + 4.0f), v2(host_east, host_rect.min.y - 14.0f), comp)` (host top landing)
     - **Skip already-passed approach stages based on `start_pos`**:
       - If `start_pos` is already **on the top landing above the host run** (`start_pos.x >= host_rect.min.x - 1.0f && start_pos.x <= host_rect.max.x + 1.0f && start_pos.y < line_center.y - 0.5f && start_pos.y >= host_rect.min.y - 28.0f` and `nav_segment_uncrossed(nav, start_pos, nav_cell_center(nav, goal_cell))`):
         -> Emit **0** approach cells (walk straight south through the gate).
       - Else if `start_pos` is already **on the top landing above the sibling/well** (`start_pos.x >= fminf(sibling_rect.min.x, host_rect.min.x) - 1.0f && start_pos.x <= fmaxf(sibling_rect.max.x, host_rect.max.x) + 1.0f && start_pos.y <= sibling_rect.min.y + 1.0f && start_pos.y >= sibling_rect.min.y - 28.0f` and `c2 >= 0 && nav_segment_uncrossed(nav, start_pos, nav_cell_center(nav, c2))`):
         -> Emit `[c2]` only.
       - Else if `start_pos` is already **inside `sibling_rect`** (`rect_contains(sibling_rect, start_pos)`):
         -> Emit `[c1, c2]` (skip `c0`, continue climbing straight up the left run).
       - Else:
         -> Emit `[c0, c1, c2]` (full clockwise switchback U).
   - **Case B: Standard single far-end approach** (e.g. northbound switcher on right run, or `STAIRS_H` run):
     - Compute `far_point` via `stair_far_end_approach`.
     - **Skip `far_point` if `start_pos` is already inside `host_rect` on the approach side of the gate line**:
       ```c
       Vec2 dir = level_stair_flight_dir_vec(flight->dir);
       float start_along = v2_dot(v2_sub(start_pos, line_center), dir);
       float far_along = v2_dot(v2_sub(far_point, line_center), dir);
       if (rect_contains(host_rect, start_pos) &&
           start_along < -0.5f && start_along > far_along &&
           nav_segment_uncrossed(nav, start_pos, nav_cell_center(nav, goal_cell))) {
           return 0;
       }
       ```
     - Otherwise emit `c0 = nav_nearest_open_cell_clear(nav, far_point, 2, comp)`.
   - Deduplicate adjacent identical cells and drop any cell equal to `start_cell`, `goal_cell`, or `< 0`.

3. **Pre-compute snapped destination `exit_pos` BEFORE routing to it**:
   - Write helper `stair_resolved_exit_pos(const Level* source_level, const NavGrid* to_nav, const StairFlight* flight, uint16_t to_comp, Vec2* out_pos, int* out_cell)`:
     - Starts from `Vec2 ep = flight->exit;`.
     - If `stair_entry_host_run(source_level, flight, &exit_host) && rect_contains(exit_host, ep)`, apply the east-lane coordinate (`ep.x = exit_host.max.x - 4.0f` for vertical, `ep.y = exit_host.max.y - 4.0f` for horizontal).
     - Snap once via `int ec = nav_nearest_open_cell_clear(to_nav, ep, 3, to_comp)`.
     - Return `nav_cell_center(to_nav, ec)` as `*out_pos` and `ec` as `*out_cell`.
   - Use this resolved `exit_pos` as the routing target directly — **never mutate `points[count - 1]` after routing**.

##### 2.4 Replace Blind Floor-BFS with Shortest-Path Dijkstra Over Reachable Links (`src/editor.c:2850-2906`)
- Model the multi-floor Link network as a small directed graph:
  - Start state: `(start_floor, player_pos, start_cell)`
  - Link nodes: each full-floor `StairFlight` record `(from_floor, link_idx)` across all loaded floors (`N_links <= FLOOR_MAX * LEVEL_MAX_STAIR_FLIGHTS`, typically 4–16).
  - Goal state: `(target_floor, cross_target.pos, target_cell)`
- Run Dijkstra over `(floor, link)` states:
  - From `(cur_floor, cur_pos, cur_cell)`:
    - If `cur_floor == target_floor`: check `nav_cells_connected(cur_nav, cur_cell, target_cell)` (O(1)). If connected, evaluate A* path length to `target_cell`.
    - For every full-floor `StairFlight f` on `cur_floor` (`!f->from_mid && !f->to_mid && f->from_floor == cur_floor` and `f->to_floor` loaded):
      - Find `entry_cell = stair_entry_goal_cell(cur_nav, f)`.
      - **O(1) reachability check**: `if (!nav_cells_connected(cur_nav, cur_cell, entry_cell)) continue;` (instantly skips Links in disconnected rooms).
      - Compute edge cost using A* path length from `cur_cell` to `entry_cell` + small hop penalty (`16.0f`) + walk-out distance on `f->to_floor`.
      - Destination state on `f->to_floor` starts at resolved `exit_pos` (or at the gate walk point if `f->to_floor == target_floor && target_in_well`).
- Increase `CrossRoute.links` capacity from `FLOOR_MAX` to `FLOOR_MAX * 4` (12) so indirect multi-stairwell chains are supported.
- On the shipped single-stairwell RE2 levels, this picks the exact same 2-Link chains (`1F->2F->3F` and `3F->2F->1F`), while automatically supporting multiple stairwells and skipping unreachable Links.

##### 2.5 Single-Pass Per-Floor Smoothing & Fixed `floors[b]` / `exit_point` Tracking (`src/editor.c:2645-3128`)
Replace the double-smoothing pipeline (`append_route_leg` calling `nav_smooth_path`, followed by `smooth_route_pieces` calling `nav_smooth_polyline`) with a **single-pass pipeline**:

1. **Add `append_filtered_leg` helper** (replaces `append_route_leg` inside `plan_cross_route`):
   - Runs `nav_find_path(nav, from_cell, to_cell, cells, NAV_MAX_PATH)`.
   - Runs **Stage 1 (`nav_filter_path`) + Stage 2 (`nav_center_doors`) ONLY** — no corner rounding yet.
   - When `*count > 0 && leg_count >= 2 && nav_line_clear(nav, points[*count - 1], leg[1])` (e.g. continuing from a non-cell-center point like `via`, `cross`, or `player_pos`), skip `leg[0]` (`nav_cell_center(nav, from_cell)`) so it never inserts a sideways/backward spike back to `from_cell`'s center.
   - Appends points into `raw_pts[]`, `raw_floors[]`, and `raw_pinned[]` (propagating `pinned` from `nav_center_doors`).
2. **Build each floor piece cleanly in `plan_cross_route`**:
   - Pin exact gate-crossing points (`cross` on `from_floor`), destination gate-walk points (`gate` on `to_floor`), and the final target point in `raw_pinned[]`.
   - Leave `via` (top landing turn) and approach corners unpinned so Stage 3 rounds them smoothly in one pass.
3. **Single-pass `smooth_route_pieces`**:
   - Round each contiguous same-floor piece `[start..end]` **ONCE** via `nav_round_polyline_ex(nav, points + start, len, 10.0f, 0.0f, 0.0f, pinned + start, NULL, smoothed, cap)`.
   - Ensure `old_to_new` maps every `links[k].exit_point` accurately (each `links[k].exit_point` is `start` of its destination floor piece, so `old_to_new[start]` maps it directly).
   - **Fix the joint-rounding loop (`src/editor.c:2777-2843`)**:
     ```c
     int next_floor = floors[b];
     ...
     /* Verify the arc clears next_floor's nav grid. */
     for (int k = 1; clear && k < an; k++) {
         if (!nav_line_clear(nav, arc[k - 1], arc[k])) clear = false;
     }
     ...
     /* All points of this arc sit at/past the gate corner on next_floor (since
        points[b - 1] is the gate line and points[b] is the post-gate turn
        point on next_floor). Tag them with next_floor and keep exit_point at b
        (the arc entry), NOT b + half, so the walk never skips half the arc. */
     for (int k = 0; k < an; k++) {
         points[b + k] = arc[k];
         floors[b + k] = next_floor;
     }
     for (int i = 0; i < link_count; i++) {
         int old = links[i].exit_point;
         if (old == b) {
             links[i].exit_point = b;
         } else if (old > b) {
             links[i].exit_point = old + delta;
         }
     }
     ```

##### 2.6 Single-Pass Smoothing for Multi-Waypoint Routes (`build_waypoint_path`, `src/editor.c:2359-2411`)
- Replace `append_nav_leg` + `nav_round_waypoints` double-smoothing:
  1. For each waypoint leg `from -> to`, run `nav_find_path` -> `nav_filter_path` -> `nav_center_doors` (Stage 1 + Stage 2 only).
  2. Concatenate into `raw_pts[]` with `raw_pinned[]` (door centers & cubic samples) and `raw_tight[]` (`true` on each intermediate queued waypoint index `i < targets - 1`).
  3. Call `nav_round_polyline_ex(&e->nav, raw_pts, raw_n, 10.0f, 5.0f, 1.8f, raw_pinned, raw_tight, out, max)` **ONCE**.
  - Regular corners get full `10.0f` rounding, door centers stay exact, and waypoint joints stay within `1.8` units of each numbered waypoint so `update_waypoint_progress` (`< 2.0f`) always pops them — with zero double-smoothing.

##### 2.7 Guard `trim_path_start`, `stair_hold`, Per-Subsegment Crossing, and Unplanned Walk-Out Smoothing (`src/editor.c`)
1. **`trim_path_start` (`src/editor.c:1974-1998`)**:
   - Add guard inside the `while` condition so it never drops across a floor boundary:
     ```c
     e->player_path_floor[0] == e->player_path_floor[1] &&
     ```
   - In `start_cross_route`, stop trimming if `dropped` would reach `links[0].exit_point - 1` (never drop the gate crossing point).
2. **`stair_hold` (`src/editor.c:3220-3223`)**:
   - Only consume `e->stair_hold` when the player actually moved:
     ```c
     if (e->stair_hold) {
         if (v2_dist(from, to) > 0.001f) e->stair_hold = false;
         return false;
     }
     ```
3. **Per-subsegment crossing & waypoint pop in `update_player_step` (`src/editor.c:3589-3624`)**:
   - Inside the `while (remaining > 0.0f && e->player_path_index < e->player_path_count)` loop, capture `Vec2 seg_from = pos;` before advancing `pos`, update `level->player_pos = pos;`, call `update_waypoint_progress(e, level, seg_from, pos);`, and call `if (try_stair_transition(e, level, seg_from, pos)) { level = player_move_level(e); break; }` (stopping the rest of that frame's step cleanly on transition while keeping per-frame delta `<= PLAYER_SPEED * dt`).
   - Keep the `e->player_pivot` branch updating `level->player_heading` without calling `try_stair_transition`.
4. **Smooth unplanned walk-out (`src/editor.c:3424-3491`)**:
   - In the unplanned switcher walk-out (`!goal_ok`), assemble `to -> gate -> via -> exit_pos` (using `stair_resolved_exit_pos`) via `append_clear_leg` / `append_filtered_leg` and round once with `nav_smooth_polyline`.
   - When `goal_ok` is true and `append_clear_leg` fails, route via `append_filtered_leg` + single `nav_round_polyline_ex` without snapping backwards behind the gate line.

---

### Component 3: Core Unit Tests

#### [MODIFY] `tests/test_level.c`

Add focused, headless unit tests to `tests/test_level.c` and invoke them from `main()`:

1. **`test_nav_door_both_directions`**:
   - Two-room doorway setup (`[0,0..100,100]` + `[100,0..200,100]`, vertical door at `(100, 50)` width `10`, plus a horizontal door test).
   - Route **eastbound (+X)** `(50, 20) -> (150, 80)`, **westbound (-X)** `(150, 80) -> (50, 20)`, **southbound (+Y)**, and **northbound (-Y)**.
   - Assert for all 4 directions:
     - Path passes through door center (`< 0.05`).
     - Every segment passes `nav_line_clear`.
     - No backwards loop (`worst_turn < 30°`, no segment reverses against travel axis near the door).
     - Path point count is bounded (no double-smoothing explosion, e.g., `count < 120`).
2. **`test_nav_nearest_open_cell_wall_aware`**:
   - Two rooms separated by a solid vertical wall at `x = 100` (no door).
   - Query `nav_nearest_open_cell_clear(nav, v2(99.5f, 50.0f), 3, 0)` (just west of wall, inside blocked radius zone).
   - Assert the returned cell center has `x < 100.0f` (never jumps across the wall).
   - Also test with `prefer_component` set to the left room's component.
3. **`test_nav_components_and_unreachable`**:
   - Two disconnected rooms: assert `nav_cells_connected(nav, left, right) == false` and `nav_find_path(nav, left, right, ...) == 0`.
   - Add a door between them, rebuild: assert `nav_cells_connected(nav, left, right) == true` and `nav_find_path` succeeds.
4. **`test_nav_stair_no_diagonal_shortcut`**:
   - Room containing a vertical stair run; route from landing outside the run to a cell mid-way up the run.
   - Assert `nav_filter_path` does NOT emit a single diagonal segment cutting through the stair run's treads (even when the segment midpoint lies outside the stair rect).
5. **`test_nav_dda_matches_clearance`**:
   - Verify `nav_line_clear` returns `false` for segments clipping a single blocked corner cell and `true` for open corridors and doorways across the shipped `re2-library` levels.

---

### Component 4: Documentation Update

#### [MODIFY] `docs/architecture.md`
- Update the nav/cross-floor paragraphs to reflect:
  - Per-floor cell-aligned grids (no cross-floor origin drift), cached solid obstacle segments, and connected components on `NavGrid`.
  - Dijkstra shortest reachable Link chain across multi-stairwell floors.
  - Progress-aware stair approach (no backtracking when starting on stairs/landing) and single-pass composable smoothing.

---

## Verification Plan

### 1. Build & Core Unit Tests (Zero Warnings Required)
```bash
./fibs build --rebuild editor >/tmp/build.log 2>&1
grep -E "warning:|error:" /tmp/build.log && echo "FAIL warnings" || echo "PASS no warnings"
./fibs test
```

### 2. Automated Editor & Cross-Floor Harnesses
Run all four existing end-to-end verification harnesses:
```bash
bash tools/verify_stair_path.sh
bash tools/verify_stair_smooth.sh
bash tools/verify_cross.sh
bash tools/verify_link.sh
```

### 3. Spike & Regression Trace Audit (New Edge Cases)
Run trace checks against the rebuilt `.fibs/dist/*/editor` binary (with `INK_TRACE_PLAYER=1` and `INK_REPRO_CROSS` / `INK_REPRO_TARGET`) for all edge cases that previously spiked or had corrupted floor tags:
1. **Standard forward & reverse** (`1F (319.3, -73.8) -> 3F (296.0, -95.5)` and reverse):
   - Assert `ROUTE_POINT` count drops from 305–510 down to `< 150`.
   - Assert every `ROUTE_LINK` has `exit_floor == to_floor` (fixing the `floors[b]` clobber bug).
   - Assert zero sharp spikes (`> 35°` direction reversals).
2. **Start on top landing (`1F (332.0, -140.0) -> 3F`) & right next to gate (`1F (340.0, -132.0) -> 3F`, `3F (340.0, -124.0) -> 1F`)**:
   - Assert **zero** 180° hairpin reversals (previously spiked at `(324.0, -101.2)` and `(340.0, -101.2)`).
   - Assert the walk crosses directly through the gate and reaches the target cleanly.
3. **Start midway up stair run (`1F (316.0, -116.0) -> 3F`, `3F (332.0, -116.0) -> 1F`)**:
   - Assert player continues forward along the run without backtracking to the foot.
4. **Target inside stairwell well (`1F -> 3F (332.0, -116.0)`, `3F -> 1F (320.0, -116.0)`)**:
   - Assert smooth arrival with zero spikes and accurate `exit_floor`.

### 4. Manual Verification in Play Mode
1. Launch `./fibs editor`, press `P` to enter play mode.
2. Click across doorways in all 4 cardinal directions (especially westbound and northbound) and verify the green preview and walked route curve smoothly through every doorway center with no backwards S-loop or wall clipping.
3. Queue 4–6 waypoints across rooms and stairwells; verify hover preview is responsive and joints stay smooth without spikes.
4. Place the player on 1F at the top landing, mid-left run, bottom landing, and distant room, then switch to 2F and 3F and double-click targets (both in rooms and inside the stairwell). Verify smooth traversal across every floor with no unexpected nav-cell spikes.
5. Press `Space` mid-walk to pause and switch floor tabs (`1F`/`2F`/`3F`) to inspect the full rendered route line for smoothness and absence of kinks.
