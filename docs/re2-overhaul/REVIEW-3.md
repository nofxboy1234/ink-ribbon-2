# RE2 Overhaul — Review #3 & Guidance to Finish to Spec

Review of `5b3b051` against `docs/re2-overhaul/REVIEW-2.md` and `docs/re2-overhaul/PLAN.md`.

## Progress Verified (Keep Intact)

- Zero-warning `-std=gnu11 -Wall -Wextra -Wno-unused-parameter` builds for `test_level` and `editor`; all core tests pass (`ALL CORE TESTS PASSED`).
- Live Xvfb launch succeeds with zero Sokol validation errors/panics and starts on `1F` with the player in `1F Main Hall`.
- PNG backdrop shortcut, dead onion code, and legacy player-sprite plumbing are gone.
- RE2 player arrow + warm radial glow (`PLAYER_FS`), dashed blueprint grid + `+` ticks, RE2 crosshair + hollow ring cursor, multi-floor 2F/3F stairwells & ladders with proper rails/climb gradients, clean `3F/2F/1F` tabs, live `Inspector` room controls, and updated `Help -> Controls` modal are all working cleanly.

---

## Part 1 — 4 Small Visual/UI Bugs to Fix First (Quick Wins)

1. **`BG_FS` is still Y-flipped (`src/map_render.c:129`):**
   - `PLAYER_FS` was fixed with `(1.0 - v_uv.y)`, but `BG_FS` still uses `vec2 screen = v_uv * u_canvas.zw;`, flipping the Edit-mode hidden-cell hatch vertically relative to the map!
   - **Fix:**
     ```glsl
     vec2 screen = vec2(v_uv.x * u_canvas.z, (1.0 - v_uv.y) * u_canvas.w);
     ```
2. **Blocky room vignette (`src/map_render.c:352-357`, `602-643`):**
   - `u_dist_tex` currently shares `mr.vis_smp` (`SG_FILTER_NEAREST`) and is computed at coarse `8.0 wu` `VisGrid` cells, producing visible 8-unit pixelated dark squares inside colored rooms when zoomed in.
   - **Fix:**
     - Create a dedicated `SG_FILTER_LINEAR` sampler `mr.dist_smp` and bind it to `samplers[1]` for `u_dist_tex` in `room_shader` (keep `SG_FILTER_NEAREST` on `samplers[0]` for crisp `u_vis_tex` cell edges).
     - Build `dist_tex` at finer resolution (~`2.5–3.0 wu`/texel, e.g. `320×280` `R8` or `RGBA8` via a fast 2-pass Chamfer distance transform from non-detail walls) so the RE2 inner wall shadow vignette is silky-smooth at every zoom level.
3. **C octal-escape bug in the Visibility Brush combo (`src/editor.c`):**
   - `"1x1\03x3\05x5\09x9\0"` is parsed by C as octal escapes `\03`, `\05`, rendering **`1x1?x3?x5`** in the Left Panel!
   - **Fix:** Split into separate concatenated string literals:
     ```c
     igCombo("Brush##vis", &idx, "1x1\0" "3x3\0" "5x5\0" "9x9\0")
     ```
   - Also shorten the 3 clipping Left Panel labels so zero text clips at `1280×800`: `"Preview hidden"`, `"Block hidden nav"`, and `"%d/%d visible"`.
4. **Remove stale onion lines from 3F in `tools/build_rpd_levels.py`:**
   - Remove the leftover `'onion_image ...'` and `'onion_pivot ...'` entries still inside `DATA["keep"]["3f"]`.

---

## Part 2 — How to Nail Blocker 2 Cleanly (Replace Raster Vectorization with Declarative Floorplan + 1D Profile Snapping)

Your diagnosis in your last update is **100% right**: automated Canny/Hough/morphology raster vectorization cannot reach clean architectural continuity on these panoramas because:
- It turns `!` exclamation diamonds, typewriters, item boxes, and stair treads into fake wall segments (e.g., a `#` wall grid inside `Main Hall` where the typewriter sits).
- It drops faint walls in unvisited black rooms (`Boiler Room`, `Interrogation Room`, `Observation Room`, `East Office`, `Break Room`, `Fire Escape`, `Main Hall 3F`, `East Storage Room`, `Balcony`).
- Meanwhile, `DATA["keep"]` still holds all the **old pre-overhaul misaligned `room_region`, `door`, `label`, and `stairwell` coordinates**, forcing `carve()` hacks.

### Recommended Architecture for `tools/build_rpd_levels.py`

Replace the extracted wall list + old `DATA["keep"]` with a **clean declarative architectural floorplan** where each floor is defined once as its real rooms & corridors (~20 on 1F, ~15 on 2F, ~8 on 3F) and compiled automatically into **exact `RoomRegion`s + continuous `Wall`s + exact `Door`s**:

#### Step 2.1 — Define Each Floor as Named Rooms/Corridors (1–4 Orthogonal Rects Each)
Read approximate world bounds `(x0, y0, x1, y1)` directly from `docs/re2-overhaul/ref/grid_{1f,2f,3f}.png` (50-wu ruler already overlaid) and anchor shared axes from `docs/re2-overhaul/measurements.json`:
```python
# Example structure per floor:
ROOMS_1F = {
    "Operations Room": [(x0, y0, x1, y1), ...],
    "Records Room":    [(x0, y0, x1, y1), ...],
    "Safety Deposit Room": [(...), ...],
    "West Office":     [(...), ...],
    "Darkroom":        [(...), ...],
    "West Hallway":    [(...), ...],
    "Reception":       [(...), ...],
    "Main Hall":       [(...), ...],
    "Entrance":        [(...), ...],
    "Interrogation Room": [...],
    "Observation Room":   [...],
    "East North Hallway": [...],
    "Boiler Room":     [...],
    "Press Room":      [...],
    "East Office":     [...],
    "East Hallway":    [...],
    "Bathroom":        [...],
    "Break Room":      [...],
    "Watchman's Room": [...],
    "Fire Escape":     [...],
}
# Plus optional cutout islands (e.g., 2F Library's 3 bookcase rectangles)
# and detail segments (Main Hall angled north V-alcove, central U-desk, Clock Tower pedestal).
```

#### Step 2.2 — Snap Key Wall Axes to ±1 px Using 1D Profile Snapping (NOT Blind Canny!)
Instead of running blind edge detection across the whole image (which picks up icons, text, and stair treads), snap only the **known architectural wall lines** against `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png`:
```python
def snap_x(gray, approx_wx, wy0, wy1, search_wu=8.0):
    """Snap a known vertical wall between wy0..wy1 to the brightest wall ridge in aligned PNG."""
    px0 = int(round((approx_wx - search_wu) * 3 + 1280))
    px1 = int(round((approx_wx + search_wu) * 3 + 1280))
    py0 = int(round(min(wy0, wy1) * 3 + 1200))
    py1 = int(round(max(wy0, wy1) * 3 + 1200))
    # Wall ridge has high local contrast even in black rooms!
    strip = gray[max(0, py0):min(gray.shape[0], py1), max(0, px0):min(gray.shape[1], px1)]
    # Median across Y ignores any icon/door along part of the wall and locks strictly onto the wall!
    prof = np.median(strip, axis=0)
    best_px = px0 + int(np.argmax(prof))
    return round((best_px - 1280.0) / 3.0, 2)

def snap_y(gray, approx_wy, wx0, wx1, search_wu=8.0):
    py0 = int(round((approx_wy - search_wu) * 3 + 1200))
    py1 = int(round((approx_wy + search_wu) * 3 + 1200))
    px0 = int(round(min(wx0, wx1) * 3 + 1280))
    px1 = int(round(max(wx0, wx1) * 3 + 1280))
    strip = gray[max(0, py0):min(gray.shape[0], py1), max(0, px0):min(gray.shape[1], px1)]
    prof = np.median(strip, axis=1)
    best_py = py0 + int(np.argmax(prof))
    return round((best_py - 1200.0) / 3.0, 2)
```
Why `np.median` along the wall span works like magic:
- An icon, door, or label covers only a small fraction of a wall's length, so the **median** ignores it completely.
- Even faint `#484848` walls in dark black rooms (`Boiler Room`, `East Office`, `Break Room`, `Main Hall 3F`, `Balcony`) stand cleanly above the `#040506` background median and snap to **exact 0–1 px alignment**!

#### Step 2.3 — Compile Rooms → Exact `RoomRegion`s + Continuous Deduplicated `Wall`s + Exact `Door`s
1. **Emit `room_region`:** Every entry in `ROOMS` becomes one exact `room_region` (covering 100% of its room/corridor with zero spillover and zero tiny label boxes).
2. **Compile orthogonal union boundary per room:**
   - For a room made of disjoint rectangles (e.g. an L-shaped room or U-shaped corridor), collect all 4 edges of each rectangle, split at shared coordinates, and **cancel any edge segment shared by two rectangles of the *same* room** (keeping only the exterior perimeter of that room!).
   - Also subtract any interior cutout islands (like 2F Library bookcases), emitting the island's 4 walls as closed obstacle walls.
3. **Deduplicate shared walls between adjacent rooms:**
   - Split collinear overlapping segments between neighboring rooms (e.g., `West Office` east wall and `Main Hall` west wall) and merge collinear contiguous spans so every wall is ONE crisp, continuous, non-overlapping segment — **100% closed rooms, 0 fake icon walls, 0 missing black-room walls, 0 `carve()` hacks!**
4. **Place doors & hidden archways directly onto the compiled walls:**
   - Every visible RE2 door (matching `aligned_{1f,2f,3f}.png`, all starting `DOOR_COLOR_WHITE`) and every open corridor/archway pass-through (`hidden = 1`) attaches directly to its exact wall segment (`distance < 1.0 wu`).
5. **Align `stairwell`, `ladder`, and `label` coordinates to the same snapped room coordinates:**
   - Place all **9 stairwells** (plus West Office's short decorative 1F steps) and **2 ladders** (`Library` at `(-215.7, -63.7)`, `Roof/Balcony` at `(+312.0, -45.7)`) directly inside their true aligned boxes from `docs/re2-overhaul/measurements.json`, with mouths flush to the snapped corridor/room interiors!
   - Center every room `label` inside its true `RoomRegion`.
   - Update `tools/verify_stair_smooth.sh` coordinates to match the new aligned coordinates and re-verify all 10 stairwell + ladder walk cases pass.

#### Step 2.4 — Fix `tools/check_rpd_walls.py` Bias
Right now `check_rpd_walls.py` runs raw `Canny(gray, 25, 70)` over the entire PNG, counting `!` icons, typewriters, item boxes, text labels, and stair treads as "wall edges" (`edges_px = 103,988`), which artificially caps recall even for a 100% accurate wall layout.
- Mask out known stairwell rects, ladder icons, and interior label/icon zones in `check_rpd_walls.py` when computing recall, AND always verify visually with:
  ```bash
  python3 tools/build_rpd_levels.py
  python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check
  ```
  Inspect `/tmp/re2-layout-check/overlay_{1f,2f,3f}.png` visually to confirm every room, corridor, alcove, door, stairwell, and ladder matches `aligned_{1f,2f,3f}.png` with crisp, continuous lines and zero icon artifacts.

---

## Part 3 — Live Verification of Blocker 3 (Per-Floor Cross-Fade with Separate Visibility Textures)

To verify Blocker 3 conclusively:
1. Create a temporary copy of the 3 floors where:
   - On `1F`, hide a room near a `1F↔2F` stairwell (e.g., `Darkroom` or `West Office`), and color `Main Hall 1F` Blue.
   - On `2F`, hide a *different* room overlapping or adjacent in XY (e.g., `Shower Room` or `Library`), and color `Main Hall 2F` Red.
   - Place the player on a `1.5F` mid-landing (`player <x> <y> 0.0 0.5`).
2. Launch `editor` under Xvfb, enter Play mode (`P`), and capture a screenshot.
3. Visually verify that:
   - Both `1F` and `2F` render simultaneously at ~50/50 cross-fade opacity (with the orange `1.5F` pill above the floor tabs).
   - `1F`'s hidden room is masked out while `2F`'s geometry in that same XY spot remains visible, and `2F`'s hidden room is masked out while `1F`'s geometry in that same XY spot remains visible!

---

## Final Sign-Off Checklist

Before reporting done, confirm ALL of the following:
1. Zero-warning builds (`-std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter`) for `test_level` and `editor`.
2. `test_level` passes (`ALL CORE TESTS PASSED`, including 100% global 3-floor RPD reachability across all rooms, 9 stairwells, and 2 ladders).
3. `python3 tools/build_rpd_levels.py` + `python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check` overlays show clean, continuous, pixel-aligned procedural rooms, corridors, doors, stairwells, ladders, and tight `RoomRegion` footprints across all 3 floors (zero icon walls, zero missing black rooms).
4. `./tools/verify_stair_smooth.sh` passes every stairwell and ladder walk case.
5. Live Xvfb screenshots confirm:
   - `BG_FS` hidden-cell hatch aligns vertically (no Y-flip).
   - Smooth linear-filtered Chamfer room vignette (no blocky 8-unit squares).
   - Clean Left Panel (`"1x1"` / `"3x3"` / `"5x5"` / `"9x9"` combo with no `?` corruption, zero clipped labels).
   - Live `1.5F` Play-mode cross-fade screenshot showing both floors cross-fading with independent per-floor visibility masks.
