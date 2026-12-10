# Full 3D RPD World & Complete 1F–3F Map — Code Review & Fix Notes

Review of commits `596c8bc` (`feat(editor): add hardware 3D world and orthographic 2D view`) and `9da97fd` (`feat(levels): complete the RPD 1F-3F stairwell network`) against [`docs/rpd-3d-world-plan.md`](rpd-3d-world-plan.md).

## Overall Assessment

This is a huge milestone and works impressively well out of the box:
- Both `test_level` and `editor` compile cleanly with **0 warnings** (`-Wall -Wextra -Wno-unused-parameter`).
- The hardware Z-buffered `sokol_gfx` 3D renderer (`src/render3d.c`), perspective/orthographic `Mat4` projections (`src/view3d.c`), Dracula purple human capsule, swinging white doors, and solid floor decks with open Main Hall/Library atriums render cleanly under Xvfb with zero `sokol_gfx` errors.
- All 3 floors (`1F`, `2F`, `3F`) now have **1 single walkable component each**, **0 legacy 2D stairs**, **10 procedural 3D stairwells**, restored room labels (`17` on 1F, `13` on 2F, `6` on 3F), and pass the full 3-floor global reachability test as well as cross-RPD walks (e.g. `1F Entrance` → `3F West Storage Room`, `forward`, `reverse`, `landing_stop`).

Code audit and visual inspection of rendered 2D/3D screenshots found **5 high-severity bugs** and **4 medium/map-geometry bugs** that should be fixed.

---

## 1. Critical / High-Severity Bugs (Fix First)

### Bug #1 — ALL North-climbing and West-climbing stair flights render with ZERO treads!
- **File:** `src/render3d.c:420-441` (`render3d_add_stairwells`), `src/render3d.c:210-211` (`box`)
- **Problem:**
  In `render3d_add_stairwells`, `low` and `high` run from the low end to the high end of the flight:
  - For `STAIR_CLIMB_NORTH`: `low = r.max.y > high = r.min.y` → `c0 > c1`
  - For `STAIR_CLIMB_WEST`: `low = r.max.x > high = r.min.x` → `c0 > c1`
  Lines 429 & 435 pass `c0, c1` directly to `rect_slab(m, c0, ..., c1, ...)` which calls `box()`. `box()` immediately rejects `if (hi.x <= lo.x || hi.y <= lo.y || hi.z <= lo.z) return;`!
  - **Visually confirmed in screenshots:** In 2D and 3D views, the East Stairwell's left (North-climbing) flight, both Main Hall grand stairs (North-climbing), the Library upper flight (North-climbing), and West-climbing flights render **empty** — only two floating handrails and razor-thin riser slivers, with **zero step treads**!
- **Fix:**
  Order the step bounds with `fminf` / `fmaxf` before calling `rect_slab`:
  ```c
  float s0 = fminf(c0, c1);
  float s1 = fmaxf(c0, c1);
  if (horizontal) {
      rect_slab(m, s0, r.min.y, s1, r.max.y, zb, tn,
                r3d_col(0x8b97a6, alpha),
                r3d_col(0x4a5362, alpha));
      box(m, v3(c0 - 0.25f, r.min.y, za), v3(c0 + 0.25f, r.max.y, zb),
          r3d_col(0x3d4654, alpha), r3d_col(0x3d4654, alpha));
  } else {
      rect_slab(m, r.min.x, s0, r.max.x, s1, zb, tn,
                r3d_col(0x8b97a6, alpha),
                r3d_col(0x4a5362, alpha));
      box(m, v3(r.min.x, c0 - 0.25f, za), v3(r.max.x, c0 + 0.25f, zb),
          r3d_col(0x3d4654, alpha), r3d_col(0x3d4654, alpha));
  }
  ```

### Bug #2 — Swapped normals on `-Y` and `-Z` faces in `box()`
- **File:** `src/render3d.c:216-221` (`box`)
- **Problem:**
  ```c
  quad(m, p000, p100, p101, p001, v3(0, 0, -1), side);   // BUG: this is the y=lo.y (-Y) wall face!
  ...
  quad(m, p000, p100, p110, p010, v3(0, -1, 0), side);   // BUG: this is the z=lo.z (-Z) bottom face!
  ```
  North-facing vertical walls get a downward `-Z` normal (causing them to shade dark like undersides), while bottom faces get a `-Y` normal.
- **Fix:**
  Swap those two normals:
  ```c
  quad(m, p000, p100, p101, p001, v3(0, -1, 0), side);
  ...
  quad(m, p000, p100, p110, p010, v3(0, 0, -1), side);
  ```

### Bug #3 — `Plane opacity` slider in the 3D HUD does nothing
- **File:** `src/editor.c:8787` (`draw_view3d_hud`), `src/editor.c:11146-11154` (`editor_render_3d`)
- **Problem:**
  The 3D HUD exposes `"Plane opacity##3d"` editing `e->view3d_floor_alpha`, but `editor_render_3d` hardcodes `alpha = 1.0f` for every floor in 3D view (`render3d_add_floor(..., 1.0f, true, ...)`). Moving the slider has zero visible effect.
- **Fix:**
  Either:
  - **Recommended:** Change the slider range to `0.15f .. 1.00f` (default `1.00f` or `0.85f`, label `"Floor opacity##3d"`) and pass `e->view3d_floor_alpha` to `render3d_add_floor` for non-active/upper floors (or all floors in 3D view when `< 0.999f`) so users can dial upper floors semi-transparent to see the purple capsule and 3D routes on `1F` and `2F` beneath `3F`!
  - Also pass `active = (e->play_mode ? fabsf(current_view_z(e) - (float)f) < 0.6f : f == e->floor_index)` instead of hardcoding `true` at line 11151 so the active floor deck subtly stands out.

### Bug #4 — 2D Play mode inherits 3D hidden-floor checkboxes & drops upper-floor stairwells during cross-fade
- **File:** `src/editor.c:11159-11194` (`editor_render_3d`)
- **Problems:**
  1. Lines 11171 and 11182 check `!floor_hidden_3d(e, f_lo)` and `!floor_hidden_3d(e, f_hi)` even when **`!e->view_3d` (2D mode)**! If the user unchecks `3F` in 3D view and presses `V` to return to 2D Play mode, `3F` is completely invisible in 2D mode with no checkbox visible to unhide it.
  2. Line 11193 calls `render3d_add_stairwells(lv, spacing, 1.0f, f_lo)` — filtering strictly by `f_lo` only, ignoring `f_hi`! While cross-fading up from `1F` to `2F` (`f_lo = 0, f_hi = 1`), stairwells linking `2F <-> 3F` pop in abruptly at `z = 1.0` instead of fading in with `f_hi`.
  3. Lines 11160–11162 call `crossfade_alphas(e, &lo_a, &hi_a)` and never use `lo_a` / `hi_a`.
  4. In **3D view** (line 11157), `render3d_add_stairwells(lv, spacing, 1.0f, -1)` renders stairwells even when BOTH `sw->low_floor` and `sw->high_floor` are hidden via `view3d_floor_hidden[]` (while `draw_canvas_3d` hides their labels).
- **Fix:**
  - Never apply `floor_hidden_3d` in 2D mode (`!e->view_3d`).
  - In 2D Play mode, use `lo_a` and `hi_a` from `crossfade_alphas`, and draw stairwells touching `f_lo` (opaque if active or spanning `f_lo..f_hi`, else `lo_a`) plus stairwells touching only `f_hi` at `hi_a`.
  - In 3D view, pass `e->view3d_floor_hidden` (or filter inside `editor_render_3d` / `render3d_add_stairwells`) so stairwells whose `low_floor` and `high_floor` are both hidden are skipped.

### Bug #5 — 2D Edit mode double-draws onion skins & hides a `1.5F` player when viewing `1F`
- **File:** `src/editor.c:9015` (`draw_canvas`), `src/editor.c:11228-11237` (`editor_render_3d`)
- **Problems:**
  1. In `draw_canvas` (`!e->view_3d`), line 9015 still calls `draw_onion_skin(e)` (legacy 2D `ImDrawList` walls/doors/stairwells) even though `editor_render_3d` (lines 11203–11212) already renders the GPU orthographic `onion_floor`! This draws every onion-skinned floor twice.
  2. In `editor_render_3d` (line 11232), 2D player visibility checks `floors_rendered[e->player_floor]`. If the player stops on `1.5F` (`player_z = 0.5`, `player_floor = 1`) and the user switches to `1F` (`floor_index = 0`) in Edit mode (or manual floor view in Play mode), `floors_rendered[1]` is `false` so the purple capsule disappears even though `|0.5 - 0.0| = 0.5 < 0.99`.
  3. In 2D Play mode, routes are drawn **twice** — once as GPU `render3d_add_route` (line 11224) and again as `ImDrawList` `draw_player_path` (line 9025), and the GPU pass draws all floors' route segments at full alpha in 2D mode instead of fading distant floors!
- **Fix:**
  1. Remove the `draw_onion_skin(e)` call in `draw_canvas` (or keep only `draw_labels_level(e, onion_level, alpha)` for onion labels since walls/doors/floors are now rendered by `render3d`).
  2. Check player visibility in 2D mode using `fabsf(e->player_z - (float)e->floor_index) < 0.99f` (when `!e->play_mode || e->view_manual_floor`) and `floors_rendered[f_lo] || floors_rendered[f_hi]` when cross-fading.
  3. Only call `render3d_add_route` when `e->view_3d` is true (letting `draw_player_path` handle elevation-faded 2D routes cleanly without double-drawing or showing 3F routes at full alpha while viewing 1F in 2D).

---

## 2. Medium-Severity Renderer & Map-Geometry Fixes

### Bug #6 — 4 Stairwell / Wall Intersections in the Updated RPD 1F–3F Maps
Audited via a 3-floor nav/wall/stairwell overlay plot of `levels/re2-library-{1f,2f,}.lvl`. All 3 floors are 100% globally connected (awesome!), but 4 stairwells have walls slicing through their flights:
1. **Main Hall East Grand Stairs (`1F ↔ 2F`, `levels/re2-library-1f.lvl`):**
   - The stair box (`x = 88..112, y = -88..-24`) straddles the `1F` Main Hall east wall (`x ≈ 96`), so the `1F` east wall slices vertically right down the middle of the East Grand Staircase!
   - **Fix:** Shift the East Grand Stairs west to `x = 64..88` (symmetric inside `1F` Main Hall `[-48..+94]` and well inside `2F` Main Hall balcony `x < 112`!), keeping `Main Hall` walls clean on both floors.
2. **West Stairwell (`2F ↔ 3F`, `levels/re2-library.lvl`):**
   - On `3F`, the existing small central shaft rectangle (`(-128,-162)..(-88,-133)`) overlaps the `2F ↔ 3F` West Stairwell flights (`(-148,-172)..(-64,-132)`), so its vertical walls poke through the stair steps in 3D.
   - **Fix:** Remove or narrow that central shaft box on `3F` so it sits cleanly on the U-switchback divider without intersecting either flight's steps.
3. **Roof ↔ Balcony Connector (`2F ↔ 3F`, `levels/re2-library-2f.lvl`):**
   - On `2F`, a horizontal interior wall (`y ≈ -20`) cuts across the `2F ↔ 3F` Roof ↔ Balcony straight stair (`x ≈ 288..312`).
   - **Fix:** Trim or add a doorway/opening in that `2F` wall (or shift the stair cleanly south/north of `y = -20`) so no wall passes through the steps.
4. **Fire Escape L-Turn (`1F ↔ 2F`, `levels/re2-library-1f.lvl`):**
   - On `1F`, the bottom edge of the Fire Escape horizontal flight touches/clips the south wall of Fire Escape, and the `"Fire Escape"` label sits directly over the stair. Tuck the flight slightly inside the Fire Escape room walls and offset the label slightly north.

### Bug #7 — `sg_pipeline_desc` hardcoded pixel formats (`src/render3d.c:120, 123`)
- **File:** `src/render3d.c:120-123`
- **Problem:** Hardcodes `pd.depth.pixel_format = SG_PIXELFORMAT_DEPTH` and `pd.colors[0].pixel_format = SG_PIXELFORMAT_RGBA8`. `sglue_environment()` defaults to `SG_PIXELFORMAT_DEPTH_STENCIL` on Linux GLX/X11; leaving `pixel_format = 0` lets `sokol_gfx` automatically inherit the exact swapchain format from `sg_desc.environment.defaults` (avoiding validation failures under `SOKOL_DEBUG` or other platforms).
- **Fix:** Remove lines 120 and 123 (leave `0` to inherit swapchain defaults).

### Bug #8 — Minor Polish Items
1. **Default `VIEW3D_SPACING_DEFAULT` & capsule aspect ratio (`src/view3d.h:13`, `src/editor.c:11233`):**
   - `VIEW3D_SPACING_DEFAULT` is still `64.0f` (plan suggested `48.0f`), so `0.40f * 64 = 25.6` hits the `24.0f` clamp (`24 / 5.6 = 4.3:1`, slightly tall/thin). Setting `h = clampf(0.36f * spacing, 14.0f, 19.2f)` (and optionally `VIEW3D_SPACING_DEFAULT = 48.0f`) gives a spot-on `3.4:1` human capsule silhouette relative to the stairs.
2. **Capsule visor orientation (`src/render3d.c:533-539`):**
   - Using `add_panel` (rotated with `heading`) instead of an axis-aligned `box()` keeps the white facing visor aligned with the capsule's forward direction at diagonal headings too.
3. **Remove dead `EDITOR_UNUSED` legacy 2D geometry helpers (`src/editor.c`):**
   - `draw_stairs`, `draw_walls`, `draw_doors`, `draw_player`, `draw_play_floors_crossfade` are now unused (`EDITOR_UNUSED`); safe to clean up once Bug #5's onion-skin cleanup is done (keep `draw_stairwell` only if Edit-mode guides/chevrons/labels still use it).

---

## 3. Verification Commands After Fixing

```bash
# 1. Core unit tests — 0 warnings, all checks including full 3-floor RPD global connectivity
cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc \
   src/geom.c src/level.c src/nav.c src/view3d.c tests/test_level.c -lm \
   -o /tmp/test_level && /tmp/test_level && rm -f /tmp/test_level

# 2. Editor build + smooth-walk regression suite (0 warnings)
./tools/verify_stair_smooth.sh

# 3. Visual verification (2D Orthographic + 3D Perspective, Edit + Play):
#    - Confirm ALL 10 stairwells (especially North-climbing Main Hall, East, West, and Library flights)
#      render solid 3D step treads and risers in both 2D and 3D views.
#    - Confirm no walls slice through Main Hall East stairs, 3F West Stairwell, 2F Roof-Balcony stair, or Fire Escape.
#    - Confirm Floor opacity slider smoothly fades non-active/upper floors in 3D view.
#    - Confirm hiding a floor in 3D view does NOT hide it after switching back to 2D Play mode (V).
#    - Confirm North-facing (-Y) walls are lit cleanly (not dark like undersides).
```
