# 3D Procedural Stairwells — Code Review & Fix Notes

Review of commit `9721ba8` (`feat(editor): add procedural 3D stairwells`) against [`docs/stairwell-3d-plan.md`](stairwell-3d-plan.md).

## Overall Assessment

The core architecture is solid and matches the plan well:
- The legacy Link / `StairConnector` tool, UI, and routing paths are cleanly removed, while old `stair_connector` records are still gracefully ignored on load.
- The `Stairwell` 3D data model, `ink-level 4` serialization, and migrated RE2 library stairwells (`1F<->2F`, `2F<->3F`) are clean.
- Core unit tests pass (`ALL CORE TESTS PASSED`).
- Continuous 3D walking (`player_z`), half-floor stops (`1.5F`, `2.5F`), mid-flight stops, and `alpha_lo + alpha_hi == 1.0` cross-fading work across all 7 tested trajectories (`forward`, `reverse`, `landing_stop`, `mid_flight_stop`, `landing_up`, `landing_down`, `upper_landing_down`).

However, the audit found **1 compiler warning**, **6 high-severity bugs**, and **6 medium-severity bugs / edge cases** that should be fixed before considering this feature done.

---

## 0. Compiler Warning (Must Fix)

`tools/verify_stair_smooth.sh` fails the build check if any compiler warning is emitted.

### Warning: `-Wmaybe-uninitialized` on `cl` in `stairwell_query_point`
- **File:** `src/level.c:2239`
- **Message:** `'cl' may be used uninitialized [-Wmaybe-uninitialized]` in `stairwell_query_point`.
- **Cause:** `stairwell_centerline_3d(sw, cl, STAIRWELL_CENTERLINE_MAX)` is called and then `centerline_lengths(cl, cn, cum)` is called unconditionally even if the compiler cannot prove `cn > 0`.
- **Fix:** Guard `if (cn >= 2)` before calling `centerline_lengths(cl, cn, cum)` (and see Bug #3 below, which also rewrites this projection loop cleanly).

---

## 1. Critical / High-Severity Bugs

### Bug #1 — Broken `STAIRWELL_L_TURN` geometry when `W != 2 * w`
- **File:** `src/level.c:1771-1805` (`stairwell_build_preset`)
- **Problem:**
  In the `STAIRWELL_L_TURN` branch:
  ```c
  if (turn_right) {
      f0 = local_box(box, dir, 0.0f, L - w, 0.0f, W - w);   // BUG: v_max is W - w, should be w
      ld = local_box(box, dir, L - w, L, 0.0f, w);
      f1 = local_box(box, dir, L - w, L, w, W);
  } else {
      f0 = local_box(box, dir, 0.0f, L - w, w, W);          // BUG: v_min is w, should be W - w
      ld = local_box(box, dir, L - w, L, W - w, W);
      f1 = local_box(box, dir, L - w, L, 0.0f, W - w);
  }
  ```
  - Whenever `W != 2 * w` (which is almost always — e.g. dragging an `80 x 80` box with `w = 16` gives `W - w = 64`), `flights[0]` becomes `64` units wide instead of `16`, protruding way past `landings[0]` (`[0, 16]`) and overlapping sideways into the space below `flights[1]` (`[16, 80]`).
  - Also, the clamp on `w` at line 1773 only ensures `w <= W - STAIRWELL_MIN_WIDTH` (`6.0f`), not `STAIRWELL_MIN_RUN` (`12.0f`). Because `flights[0]` has run `L - w` and `flights[1]` has run `W - w`, both must be `>= STAIRWELL_MIN_RUN`.
- **Fix:**
  ```c
  float max_w = fminf(L - STAIRWELL_MIN_RUN, W - STAIRWELL_MIN_RUN);
  if (max_w < STAIRWELL_MIN_WIDTH) return false;
  float w = clampf(flight_width, STAIRWELL_MIN_WIDTH, max_w);
  Rect f0, ld, f1;
  if (turn_right) {
      f0 = local_box(box, dir, 0.0f, L - w, 0.0f, w);
      ld = local_box(box, dir, L - w, L, 0.0f, w);
      f1 = local_box(box, dir, L - w, L, w, W);
  } else {
      f0 = local_box(box, dir, 0.0f, L - w, W - w, W);
      ld = local_box(box, dir, L - w, L, W - w, W);
      f1 = local_box(box, dir, L - w, L, 0.0f, W - w);
  }
  ```

### Bug #2 — Play-mode route preview completely ignores queued waypoints
- **File:** `src/editor.c:3443-3463` (`update_player_preview`)
- **Problem:**
  `update_player_preview` computes a single `target3` (hover point or last queued waypoint) and calls `plan_route_between(e, start, goal, ...)` directly from the player to `target3`. It **never** calls `build_waypoint_path`.
  - When the user queues 2+ waypoints in Play mode, the preview draws a single direct path from the player to the cursor/last waypoint, skipping all intermediate queued waypoints — completely disagreeing with the path `execute_waypoints` will actually walk.
- **Fix:**
  Use `build_waypoint_path` in `update_player_preview`:
  - If hovering a valid target while waypoints are queued, pass `has_extra = true, extra = hover_target` to `build_waypoint_path(e, true, hover_target, pts, zs, sws, NAV_MAX_PATH, &cross)`.
  - If not hovering (or hover is outside walkable space) and `e->player_waypoint_count > 0`, call `build_waypoint_path(e, false, v3(0, 0, 0), pts, zs, sws, NAV_MAX_PATH, &cross)`.
  - If `e->player_waypoint_count == 0` and hovering a valid target, `build_waypoint_path(e, true, hover_target, ...)` handles that identically too.

### Bug #3 — `stairwell_query_point` projects `s` in 2D only, ignoring `best_z`
- **File:** `src/level.c:2236-2253` (`stairwell_query_point`)
- **Problem:**
  Phase 1 carefully picks the best flight/landing (`best_kind`, `best_idx`, `best_z`) using 3D proximity to `ref_z`.
  Phase 2 then projects `p` onto the full centerline using **2D distance only** (`v2_dist(p, v3_xy(on))`), completely ignoring `best_z`!
  - Near the shared divider of a U-switchback (e.g. `x ≈ 328`) or on overlapping flights, Phase 1 can return `out_pos.z = 0.25` (flight 0) while Phase 2 snaps `out_s` to flight 1 (`s ≈ 0.75`), causing mid-stair routing to jump to the wrong flight or reverse direction.
- **Fix:**
  In Phase 2, score candidate centerline projections using 3D distance scaled by `STAIRWELL_STORY_HEIGHT` against `v3(p.x, p.y, best_z)` (using `v3_dist_scaled` from `geom.h`), or restrict the projection to segments whose elevation range covers `best_z`:
  ```c
  Vec3 target = v3(p.x, p.y, best_z);
  ...
  float d = v3_dist_scaled(target, on, STAIRWELL_STORY_HEIGHT);
  ```
  Also guard `if (cn >= 2)` before calling `centerline_lengths` so `cl` is never read uninitialized.

### Bug #4 — Click & hover resolution uses `(float)e->floor_index` instead of continuous `view_z`
- **File:** `src/editor.c:2877, 2902, 3384` (`player_click_play`, `update_player_preview`)
- **Problem:**
  When the player stands on `1.5F` (`player_z = 0.5`, `view_manual_floor = false`), `floor_of_z(0.5f)` is `1` (`2F`), so `e->floor_index == 1`, while the active rendered view elevation is `view_z = 0.5`.
  Because `player_click_play` and `update_player_preview` resolve clicks against `(float)e->floor_index` (`1.0`) instead of `view_z` (`0.5`):
  1. Clicking the lower flight of `1F<->2F` (`z = 0.25`) while standing at `1.5F` has `|0.25 - 1.0| = 0.75 > 0.55`, so it fails to match `1F<->2F` and can instead match the stacked `2F<->3F` stairwell (`z = 1.25`, `|1.25 - 1.0| = 0.25`)!
  2. Clicking/hovering the `1.5F` landing (`z = 0.5`) has `|0.5 - 1.0| = 0.50` AND `|1.5 - 1.0| = 0.50` — an exact tie between the `1.5F` landing and the `2.5F` landing above it.
- **Fix:**
  Add a single helper:
  ```c
  static float current_view_z(const Editor* e) {
      if (!e->view_manual_floor && e->player_floor >= 0) {
          return e->player_z;
      }
      return (float)e->floor_index;
  }
  ```
  Use `current_view_z(e)` in `player_click_play`, `update_player_preview`, `crossfade_alphas`, `draw_play_floors_crossfade`, `draw_player_path`, `draw_waypoints`, and `draw_floor_selector`.

### Bug #5 — Interactive cross-floor double-click bypasses `start_cross_route` & drops reachability check
- **File:** `src/editor.c:2172, 2866-2932` (`add_waypoint_pos`, `player_click_play`)
- **Problem:**
  1. In `player_click_play`, double-clicking a cross-floor target always calls `execute_waypoints(e)` instead of `start_cross_route(e)`. `execute_waypoints` calls `clear_cross_route(e)` and sets status `"Walking 1 waypoint"`, so interactive cross-floor walks never show `"Walking to 3F through 2 stairwells"` or `"Target reached"` (only the headless `cross_repro_frame` helper calls `cross_target_click` -> `start_cross_route`).
  2. Line 2912 sets `e->cross_target` even when clicking a same-floor point (`is_same_floor`).
  3. `add_waypoint_pos` (line 2172) removed the reachability check for same-floor clicks — clicking inside a disconnected room now queues an unreachable waypoint that only fails later when walking, instead of rejecting immediately with `"No path to that point"`.
- **Fix:**
  - When `e->player_waypoint_count == 0` and clicking a single cross-floor (or mid-stair) target, either route through `cross_target_click` / `start_cross_route` on double-click, or unify `execute_waypoints` so a 1-waypoint cross-floor walk sets `e->cross_route_active` and reports `"Walking to %s through %d stairwell(s)"` / `"Target reached"`.
  - Only set `e->cross_target` when the target is off the player's current floor (or clear it for same-floor clicks).
  - Verify reachability via `plan_route_between` (or `nav_same_component` for same-floor flat targets) inside `add_waypoint_pos` before appending a waypoint.

### Bug #6 — Unnecessary mouth overshoot & 52° kinks at stairwell entries/exits
- **File:** `src/editor.c:2302-2303, 2619-2664` (`smooth_route_3d`, `plan_unified_route_3d_raw`)
- **Observed in runtime trace (`INK_REPRO_CROSS=reverse`):**
  ```
  i=27 (320.00, -92.00) z=1.000 sw=32 turn=  0.0
  i=28 (320.00, -88.00) z=1.000 sw=-1 turn= 45.0
  ...
  i=42 (338.98, -84.34) z=1.000 sw=-1 turn= 40.4   <-- overshoots x=336 to reach cell (340,-84)
  i=47 (336.00, -87.07) z=1.000 sw=-1 turn= 52.5   <-- sharp hook back west-north into mouth
  i=48 (336.00, -91.07) z=1.000 sw= 0 turn=  0.0
  ```
- **Cause:**
  1. `plan_unified_route_3d_raw` passes `v3_xy(node_pos[b])` (`(336, -87.07)`) into `nav_find_path`, which snaps it to grid cell center `(340, -84)` and returns `(340, -84)` as its final point. `plan_unified_route_3d_raw` then appends `node_pos[b] = (336, -87.07)` after it, creating a 4-unit eastward overshoot hook `(320,-88) -> (340,-84) -> (336,-87.07) -> (336,-91.07)`.
  2. `smooth_route_3d` only smooths flat segments (`sw == -1`) and always pins `seg_start` and `seg_end` (`node_pos[a]` and `node_pos[b]`), so the sharp `45°–52.5°` corner where the flat path joins the stairwell mouth is never rounded.
- **Fix:**
  1. After `nav_find_path` returns a flat leg between `node_pos[a]` and `node_pos[b]`, if the last grid point (or first grid point) is only 1 cell away and line-of-sight (`nav_line_clear`) holds directly from the penultimate point to `node_pos[b]` (or from `node_pos[a]` to the second point), replace/skip the snapped cell center instead of appending an overshoot detour.
  2. When running `smooth_route_3d`, either run corner rounding across the flat-to-mouth boundary (keeping the mouth inside the flight's entry edge) or compute the mouth approach so the tangent enters collinearly with the flight's climb direction.

---

## 2. Medium-Severity Bugs & Editor Edge Cases

### Bug #7 — `draw_player` hides the player when manually viewing the adjacent floor of a `1.5F` player
- **File:** `src/editor.c:4725-4731` (`draw_player`), `src/editor.c:3128` (`crossfade_alphas`)
- **Problem:**
  ```c
  if (!e->level.player_present) return;
  if (e->player_floor != e->floor_index) return;
  if (e->view_manual_floor &&
      fabsf(e->player_z - (float)e->floor_index) >= 0.99f) {
      return;
  }
  ```
  Line 4726–4727 returns immediately whenever `e->player_floor != e->floor_index`, making line 4728 dead code. If the player stands on `1.5F` (`player_z = 0.5`, `player_floor = 1`) and the user switches to `1F` (`floor_index = 0`), the player disappears even though `|0.5 - 0.0| = 0.5 < 0.99`.
- **Fix:**
  Check player presence via `const Level* owner = level_for_floor_const(e, e->player_floor); if (!owner || !owner->player_present) return;` (both in `draw_player` and `crossfade_alphas`), and replace the `e->player_floor != e->floor_index` guard with `fabsf(e->player_z - (float)e->floor_index) >= 0.99f` (when `view_manual_floor` is true, or in Edit mode).

### Bug #8 — Cross-floor stairwell editing: `Esc` cancel, undo mismatch, and delete-before-add data loss
- **Files:** `src/editor.c:6254` (`cancel_transient`), `src/editor.c:5245-5257` (`finish_move`), `src/editor.c:3608-3622` (`delete_selected_objects`), `src/editor.c:7981-7993` (`stairwell_change_floors`)
- **Problems:**
  1. **Esc during drag leaves off-floor stairwell mutated:** In `cancel_transient` (line 6254), pressing `Esc` mid-drag during `GESTURE_STAIRWELL_RESIZE` or `GESTURE_MOVE` only restores `e->floor_history[e->floor_index]` into `e->level`. If the user was viewing `3F` and resizing/moving the `2F<->3F` stairwell (owned by `2F`), `e->floor_levels[1]` stays mutated with no undo snapshot!
  2. **Undo mismatch on off-floor edits:** Editing, moving, resizing, or deleting the `2F<->3F` stairwell while viewing `3F` commits to `e->floor_history[1]` (`2F`), while `finish_move` also commits an empty no-op snapshot to `e->floor_history[2]` (`3F`). Pressing `Ctrl+Z` on `3F` undoes nothing on `2F`.
  3. **Data loss in `stairwell_change_floors` (line 7981-7986):** Calls `level_delete_stairwell(owner, idx)` **before** `level_add_stairwell(dest, &next)`. If `dest` is at `LEVEL_MAX_STAIRWELLS`, `nidx < 0` and the stairwell is permanently lost! (Also `if (new_low != owner_floor)` at line 7993 is redundant because `new_low == owner_floor` already returned at line 7979.)
- **Fixes:**
  1. In `cancel_transient`, restore `history_restore_current(&e->floor_history[f], &e->floor_levels[f])` for every loaded floor `f != e->floor_index` (in addition to `e->level`).
  2. In `stairwell_change_floors`, add to `dest` first (`int nidx = level_add_stairwell(dest, &next); if (nidx < 0) { set_status(e, true, "Destination floor has too many stairwells"); return; }`), then delete from `owner`.
  3. In `finish_move`, only call `commit(e, message)` if objects on `e->floor_index` actually moved (avoiding empty no-op snapshots on `3F`). Consider recording the last-edited floor or informing the user in status when an edit belonged to another floor (e.g. `"Stairwell updated on 2F"`).

### Bug #9 — `TOOL_STAIRS` gives a misleading error on a single-floor level
- **File:** `src/editor.c:6335-6348, 7522-7543` (`stair_tool_high_floor`, `finish_stairwell_drag`)
- **Problem:**
  When `e->floor_count == 1` (e.g. after `File -> New`), `stair_tool_low_floor` returns `0` and `stair_tool_high_floor` clamps `high` to `0`, so `low == high == 0`. Dragging a stairwell box then fails inside `stairwell_build_preset` and prints `"That box is too small for the selected stairwell layout"` instead of explaining that a 3D stairwell needs at least 2 floors.
- **Fix:**
  In `begin_stairwell_drag` / `finish_stairwell_drag` (and in the tool options panel when `e->floor_count < 2`), explicitly check `if (e->floor_count < 2)` and either show `"3D stairwells need a multi-floor level set"` or disable/grey out `From`/`To` with a clear hint.

### Bug #10 — Premature `"Stairs up to 2F"` status at `z = 0.50`
- **File:** `src/editor.c:3024-3030` (`sync_player_floor_owner`)
- **Problem:**
  `floor_of_z(z)` switches from `0` to `1` at `z = 0.50` (`floorf(z + 0.5f)`). As a result:
  - Walking up a U-switchback announces `"Stairs up to 2F"` halfway up the stairs at the `1.5F` landing.
  - Intentionally clicking and stopping on the `1.5F` landing (`z = 0.5`) announces `"Stairs up to 2F"` even though the player stopped on `1.5F`.
- **Fix:**
  Keep `sync_player_floor_owner` quiet when `z` is mid-stair (`fabsf(z - roundf(z)) > 0.05f`), or only emit `"Stairs up to 2F"` / `"Stairs down to 1F"` when crossing near the destination floor (`z >= next_floor - 0.05f` / `z <= next_floor + 0.05f`), and emit `"Mid-landing 1.5F"` if stopping on a landing.

### Bug #11 — `build_waypoint_path` smooths each leg independently
- **File:** `src/editor.c:2754` (`build_waypoint_path`)
- **Problem:**
  Previously, consecutive same-floor waypoints were assembled into one raw polyline and smoothed together with `tight[]` flags so the path curved gently around intermediate waypoints. Now `build_waypoint_path` calls `plan_route_between` per leg (which runs `smooth_route_3d` per leg), leaving a sharp corner at every intermediate same-floor waypoint.
- **Fix:**
  Assemble the raw 3D route across all waypoint legs first (marking intermediate waypoint vertices as `tight`), then run `smooth_route_3d` once over the combined path.

### Bug #12 — Minor Polish Items
1. **Open-plan upper-flight side rails (`src/nav.c:112-132`):**
   `nav_build` adds side-rail blockers for `sw->flights[0]` on `low_floor`, where `sw` is stored. On `high_floor`, `sw` is not in `high_floor`'s `Level`, so open-plan stairwells without surrounding walls do not get side rails along `sw->flights[last]` on `high_floor`. (On RE2 this is masked by the existing stairwell walls, but user-drawn open-plan stairwells on `high_floor` can allow flat A* paths to cut sideways across the upper flight.)
2. **Multi-landing elevation slider bounds (`src/editor.c:8096`):**
   For a 3-flight custom stairwell with 2 landings (`L0`, `L1`), clamping `rel` to `[0.1, 0.9]` lets the user drag `L0` past `L1` (which silently fails `level_stairwell_valid`). Clamping `z` between `(prev_z + 0.05f)` and `(next_z - 0.05f)` makes the slider smooth and prevents dead drags.
3. **Stacked stairwell selection on middle floors (`src/editor.c:3524-3551`):**
   On `2F`, both `1F<->2F` and `2F<->3F` occupy the same 2D footprint, so `hit_test` always returns `2F<->3F`. That's reasonable as a default (`low_floor == floor_index`), though letting a second click cycle or preferring the stairwell whose mouth/flight is closer to `2F` would make editing stacked stairwells easier without switching floors.

---

## 3. Missing Unit Tests to Add (`tests/test_level.c`)

Add targeted regression tests inside `test_stairwells()`:
1. **`STAIRWELL_L_TURN` non-square geometry test (Bug #1):**
   Build `STAIRWELL_L_TURN` inside an `80 x 80` box with `flight_width = 16.0f` for all 4 `StairClimbDir` values × both `turn_right` values, and assert:
   - `flights[0]` width across its minor axis equals `16.0f` (not `64.0f`).
   - `flights[0]`, `landings[0]`, and `flights[1]` interiors do not overlap (`rect_overlap_area == 0`).
   - `landings[0]` touches `flights[0]`'s exit edge and `flights[1]`'s entry edge.
   - A too-small box (e.g. `24 x 24` with `w = 16`, where `L - w = 8 < STAIRWELL_MIN_RUN`) is rejected cleanly.
2. **3D `stairwell_query_point` divider test (Bug #3):**
   On the U-switchback (`flights[0]` `x ∈ [312, 328]`, `flights[1]` `x ∈ [328, 344]`), query `v2(327.8f, -110.0f)` with `ref_z = 0.25f` and verify `kind == 0, idx == 0, s < 0.5f`; then query `v2(328.2f, -110.0f)` with `ref_z = 0.75f` and verify `kind == 0, idx == 1, s > 0.5f`.
3. **Malformed `stairwell` load rejection:**
   Verify `level_load` rejects `stairwell` under `ink-level 3`, rejects truncated flight/landing tokens, and rejects an out-of-range `flight_count`.

---

## 4. Verification Commands After Fixing

```bash
# 1. Core unit tests — must compile with ZERO warnings and pass all checks
cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc \
   src/geom.c src/level.c src/nav.c tests/test_level.c -lm -o /tmp/test_level \
   && /tmp/test_level && rm -f /tmp/test_level

# 2. Editor build + smooth 3D walk verification (must pass with 0 warnings)
./tools/verify_stair_smooth.sh

# 3. Interactive smoke checks in the editor:
#    - Draw Straight, L-Turn (non-square box, both Left/Right), U-Switchback, and Chain stairwells.
#    - Select a 2F<->3F stairwell while viewing 3F, drag to resize, press Esc -> confirm it snaps back cleanly.
#    - In Play mode, stop on 1.5F, then click on the lower 1F flight (z ~ 0.25) -> confirm player walks down to 1F.
#    - Queue 3 waypoints in Play mode -> confirm the hover preview traces through all 3 waypoints.
#    - Double-click a target on 3F from 1F -> confirm status shows "Walking to 3F through 2 stairwells" and ends with "Target reached".
```
