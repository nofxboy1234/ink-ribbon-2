# 3D Map View — Code Review & Fix Notes

Review of commit `de11101` (`feat(editor): add stacked 3D map view`) against [`docs/map-3d-view-plan.md`](map-3d-view-plan.md).

## Overall Assessment

The implementation is very solid overall:
- `src/view3d.h` / `src/view3d.c` compiles with zero warnings, passes all `test_view3d()` checks (orthonormality, handedness, flat & sloped ray picking, clipping, and bounds framing), and cleanly separates 3D math from `src/editor.c`.
- Stacked flat translucent floor planes (`1F`, `2F`, `3F`), depth-sorted 3D stepped stairwells, suspended `1.5F`/`2.5F` landings, and glowing multi-floor 3D routes render cleanly (`INK_START_3D=1` 1F→3F walk passes `trace_stair_path.py` with zero crashes).

Code review and visual inspection of rendered screenshots turned up **6 concrete bugs** and **2 minor polish items** to fix.

---

## 1. Bugs to Fix

### Bug #1 — Stairwell pair badges & touching flight rails draw in the wrong bands (overlapping text)
- **File:** `src/editor.c:8163-8175`, `src/editor.c:8243-8312` (`draw_stairwells_band_3d`)
- **Problem:**
  1. Neither stairwell loop checks whether `sw` actually spans `band` (`sw->low_floor`..`sw->high_floor`), and the pair-badge block (`line 8299`) has **no band check at all**. As a result, `1F<->2F` draws its green `"1F<->2F"` badge in **both** band 0 (`z = 0.5`) and band 1 (`z = 1.5`), directly overlapping `"2F<->3F"` in both places (visually garbled as `"2F<->2F"`).
  2. The flight filter `if (fl->z_low > f + 1.0f || fl->z_high < f) continue;` (lines 8175 & 8256) uses loose inequalities, so a flight ending at `z_high == 1.0 == f` passes the check in band `1` and redraws its side rails on the wrong band.
- **Fix:**
  - At the top of both stairwell loops in `draw_stairwells_band_3d`, skip stairwells outside `band`:
    ```c
    if (sw->high_floor <= band || sw->low_floor >= band + 1) continue;
    ```
  - For flight filters (lines 8175 & 8256), use strict overlap:
    ```c
    if (fl->z_low >= f + 1.0f - 1e-4f || fl->z_high <= f + 1e-4f) continue;
    ```

### Bug #2 — `Plane opacity`, `Fit`, and `Reset` stick 8px outside the left edge of the 3D HUD box
- **File:** `src/editor.c:8738-8749` (`draw_view3d_hud`)
- **Problem:**
  Line 8738 calls `igSetCursorScreenPos((ImVec2){ cmin.x + 8.0f, cmin.y + 6.0f })` before `Spacing##3d`. Because `##canvas` sets `WindowPadding = (0, 0)`, ImGui resets the cursor X back to `e->canvas.min.x` (`cmin.x - 8.0f`) on the next line, causing `Plane opacity##3d` and the `Fit`/`Reset` buttons to protrude 8px past the left border of the dark HUD box (`cmin.x`).
- **Fix:**
  Wrap lines 8739–8749 in `igBeginGroup()` / `igEndGroup()` (right after `igSetCursorScreenPos`), so every row inside the group stays aligned to `cmin.x + 8.0f`:
  ```c
  igSetCursorScreenPos((ImVec2){ cmin.x + 8.0f, cmin.y + 6.0f });
  igBeginGroup();
  igPushItemWidth(92.0f);
  igSliderFloatEx("Spacing##3d", &e->cam3d.floor_spacing,
                  VIEW3D_SPACING_MIN, VIEW3D_SPACING_MAX, "%.0f", 0);
  igSliderFloatEx("Plane opacity##3d", &e->view3d_floor_alpha, 0.05f, 0.50f,
                  "%.2f", 0);
  igPopItemWidth();
  if (igButtonEx("Fit", (ImVec2){ 64.0f, 20.0f })) fit_camera_3d(e);
  igSameLineEx(0.0f, 6.0f);
  if (igButtonEx("Reset", (ImVec2){ 64.0f, 20.0f })) {
      view3d_reset_angles(&e->cam3d);
  }
  igEndGroup();
  ```

### Bug #3 — `2D | 3D` toggle pill never highlights the `3D` half when active
- **File:** `src/editor.c:8721-8724` (`draw_view3d_hud`)
- **Problem:**
  ```c
  ImDrawList_AddRectFilledEx(
      dl, pmin, (ImVec2){ mid, pmax.y },
      col32a(e->view_3d ? 0x1d2025 : ACCENT_UI, e->view_3d ? 180 : 220),
      4.0f, 0);
  ```
  Only the left (`2D`) half gets a filled rect; when `e->view_3d` is true, the right (`3D`) half has no active `ACCENT_UI` highlight.
- **Fix:**
  Fill the active half cleanly:
  ```c
  ImVec2 hi_min = e->view_3d ? (ImVec2){ mid, pmin.y } : pmin;
  ImVec2 hi_max = e->view_3d ? pmax : (ImVec2){ mid, pmax.y };
  ImDrawList_AddRectFilledEx(dl, hi_min, hi_max, col32a(ACCENT_UI, 220),
                             4.0f, 0);
  ```

### Bug #4 — 3D player arrow size is inverted (huge when zoomed out, tiny when zoomed in)
- **File:** `src/editor.c:8421-8422` (`draw_player_3d`)
- **Problem:**
  ```c
  float ps = pixels_per_world_3d(b, v3(pos.x, pos.y, z));
  float size = clampf(8.0f / (ps > 0.01f ? ps : 1.0f), 2.5f, 16.0f);
  ```
  `size` is in screen pixels (`tip = center + sd * size`), while `ps` is pixels-per-world-unit. Dividing by `ps` makes the arrow shrink to a `2.5px` speck when zoomed in close to the stairs (`ps ≈ 8`) and blow up to a giant `16px` triangle when zoomed out (`ps ≈ 0.5`).
- **Fix:**
  Scale proportionally to `ps` (consistent with `draw_player_ring_3d` right above it):
  ```c
  float size = clampf(3.0f * ps, 6.0f, 16.0f);
  ```

### Bug #5 — Near-plane clipping float rounding can drop clipped segments and polygon vertices
- **File:** `src/view3d.c:130-207` (`project_cam`, `view3d_clip_segment`, `view3d_clip_poly`)
- **Problem:**
  In `view3d_clip_segment` (lines 159, 164) and `view3d_clip_poly` (line 196), `v3_lerp(a, c, t)` with `t = (b->near_z - a.z) / dz` can round in IEEE-754 float arithmetic to `b->near_z - 1e-7f` (e.g., `1.9999999f < 2.0f`). `project_cam` then rejects `cam.z < b->near_z`, silently dropping the clipped segment or polygon vertex.
- **Fix:**
  Pin the clipped coordinate explicitly after every near-plane `v3_lerp` (`ca.z = b->near_z;`, `cb.z = b->near_z;`, `clipped.z = b->near_z;`) and allow a tiny epsilon in `project_cam`:
  ```c
  if (cam.z < b->near_z - 1e-4f) return false;
  ```

### Bug #6 — `View -> Fit level` menu item ignores 3D view
- **File:** `src/editor.c:9013` (`draw_menu`) & `src/editor.c:8841-8844` (`draw_canvas`)
- **Problem:**
  Clicking `View -> Fit level` sets `e->fit_pending = true`, which in `draw_canvas` always calls `fit_camera(e)` (the 2D camera), leaving the 3D camera unchanged.
- **Fix:**
  In `draw_canvas` (lines 8841–8844):
  ```c
  if (e->fit_pending) {
      if (e->view_3d) fit_camera_3d(e);
      else fit_camera(e);
      e->fit_pending = false;
  }
  ```

---

## 2. Minor Polish

1. **Consistent floor/band elevation threshold (`src/editor.c:8370`):**
   Change `z_on_floor_3d` from `0.0801f` to `0.08f` so it matches `z_in_band_3d` (`> band + 0.08f && <= band + 1 - 0.08f`) and `draw_route_floor_3d` (`<= 0.08f`) with zero overlap.
2. **Right-panel `Controls` cheat sheet (`src/editor.c:9870`):**
   Add a short line next to `P play mode` (e.g., `V 2D/3D view   R reset 3D angle   [ / ] floor spacing`) so the sidebar cheat sheet stays in sync with the `H` Help modal.

---

## 3. Verification Commands

```bash
# 1. Core unit tests (0 warnings)
cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc \
   src/geom.c src/level.c src/nav.c src/view3d.c tests/test_level.c -lm \
   -o /tmp/test_level && /tmp/test_level && rm -f /tmp/test_level

# 2. Full editor build + smooth walk regression suite (0 warnings)
./tools/verify_stair_smooth.sh

# 3. Visual check in 3D view (Edit + Play mode):
#    - Confirm "3D" half of the 2D|3D pill is highlighted in accent blue when in 3D view.
#    - Confirm Spacing, Plane opacity, Fit, and Reset all align inside the HUD box.
#    - Confirm "1F<->2F" appears only on the lower stairwell and "2F<->3F" only on the upper stairwell.
#    - Confirm player arrow scales naturally (stays legible when zoomed in and isn't oversized when zoomed out).
#    - Confirm View -> Fit level frames all floors in 3D view.
```
