# RE2 Overhaul — Review & Mandatory Fix Checklist

Review of `0ac3b15` against `docs/re2-overhaul/PLAN.md` and `docs/re2-overhaul/ref/`.

## Summary

- **Working & verified (keep intact):**
  - Zero-warning `-std=gnu11 -Wall -Wextra -Wno-unused-parameter` builds for `test_level` and `editor`.
  - Core `ink-level 5` data structures (`RoomRegion`, `DoorColor`, `Ladder`, `VisGrid` RLE save/load) and `nav_build_with_rails_ex(..., block_hidden)` in `src/level.{h,c}` and `src/nav.{h,c}`.
  - 3D stairwell + ladder routing and smooth continuous-`z` traversal (all 10 cases in `tools/verify_stair_smooth.sh` pass cleanly).
- **Blocking issues (must all be fixed before sign-off):**
  1. **RPD 1F–3F layout & scale were NOT rebuilt from the stitched panoramas** (old simplified geometry was copied into `tools/rpd_base/`).
  2. **All 6 stairwells from 1F are invisible on 2F, and all 4 stairwells + both ladders from 2F are invisible on 3F**, plus vertical stair rails are drawn backwards (top/bottom instead of left/right), tread fade ignores climb direction, and 2F stair badges collide (`v ^ 3F`).
  3. **`src/map_render.c` is only a 4-line flat-color pass-through shader** — missing the RE2 dashed blueprint grid shader, Chamfer wall-distance room vignette texture, GPU `u_vis_tex` visibility mask, SDF golden V-chevron player arrow + smooth Gaussian glow, and Play-mode room labels.
  4. **Visibility tool & masking have multiple functional bugs** (invisible in Edit mode by default, ImGui overlays bleed through hidden areas in Play mode, `vis_brush` combo off-by-one bug, no drag-painting/right-drag inverse/brush preview, dead hover highlight on uncolored rooms).
  5. **Legacy geometry editor UI and dead code were left behind** (clipped legacy `Controls` list, permanently blank `Inspector`, `Q lock`, floor-onion checkboxes, `Esc` switching to hidden `TOOL_SELECT`, clipped left-panel labels, `if (0)` dead code).

---

## Priority 1 — Rebuild RPD 1F–3F Layout & Scale from `docs/re2-overhaul/ref/`

### What Is Wrong
- `tools/build_rpd_levels.py` currently copies the old pre-overhaul simplified levels (`184` walls on 1F, `121` on 2F, `85` on 3F) from `tools/rpd_base/` with `room_region`, `visgrid`, and 2 `ladder` lines tacked on.
- Running `python3 docs/re2-overhaul/verify_rpd_layout.py` reveals severe misalignment and wrong room/corridor scale on every floor:
  - **1F:** West wing is shifted right and wrongly proportioned; `West Office` is far too small and missing its east short indoor steps; `Darkroom` does not align with West Stairwell; `Main Hall` twin stairs are too narrow/short/far south; `Main Hall` north V-alcove is a blocky zigzag instead of angled V-lines and central desk is an oversized closed rectangle instead of RE2's open U-desk; `East Office` is half its real size and shifted north; `Press Room`, `Bathroom`, `Watchman's Room`, `Break Room`, `Boiler Room`, and `Fire Escape` are all shifted/wrong scale.
  - **2F:** `Main Hall` 2F is missing its U-shaped balcony corridor and iconic notched south wings (it's just two floating vertical lines in a box); `Shower Room`, `West Stairwell`, `Armory`, `S.T.A.R.S. Office`, `Linen Room`, `Lounge`, `Library` bookcase islands, `Chief's Office`, `Private Collection Room`, `Waiting Room`, `Art Room`, `Roof`, and `Fire Escape` are all heavily misaligned.
  - **3F:** Every room is shifted `30–100 px` off `ref/aligned_3f.png`, and the 6 `room_region` entries on 3F are tiny arbitrary square patches hovering around labels instead of covering the actual rooms/corridors (`West Storage Room`'s box even spills outside the west wall!).
  - **Player start:** Default player starts on `3F` East Storage Room instead of `1F Main Hall` near the central desk (`wx ≈ +12, wy ≈ +68`, facing South `heading = pi`).

### Required Fixes
1. **Allow non-orthogonal `detail` walls** in `src/level.c` (keep collision walls `detail == false` orthogonal; allow `detail == true` to accept any finite segment with length `> 0.01f`) so `Main Hall`'s angled north goddess V-alcove and curved U-desk match `ref/aligned_1f.png` & `ref/aligned_2f.png` accurately while `nav.c` continues ignoring `detail` walls.
2. **Trace and generate `levels/re2-library-{1f,2f,''}.lvl` directly from `docs/re2-overhaul/ref/grid_{1f,2f,3f}.png`, `ref/aligned_{1f,2f,3f}.png`, `ref/overview_3f_f081.png`, and `measurements.json`** using `wx = (px - 1280.0) / 3.0`, `wy = (py - 1200.0) / 3.0`:
   - Match every shared cross-floor wall axis in `measurements.json` (`far_west_outer = -382.7`, `west_storage_outer = -349.0`, `library_east_main_hall_west = -95.0`, `main_hall_west_atrium = -67.3`, `main_hall_east_outer = +83.7`, `far_east_outer = +448.0`, `north_wing_top = -200.3`, `main_hall_north = -152.0`, `south_wing_bottom = +156.7`).
   - Trace all rooms, corridors, alcoves, stepped notches (e.g., 2F Main Hall south balcony wings), bookcase islands (2F Library), partitions, doors, all 9 stairwells, West Office's 1F decorative steps, and both ladders (`Library` at `(-215.7, -63.7)` and `Roof/Balcony` at `(+312.0, -45.7)`).
   - Every `RoomRegion` on 1F, 2F, and 3F must accurately decompose the **entire interior footprint** of that room or corridor into tight disjoint `Rect`s (zero spillover past walls, zero tiny label-sized boxes!).
   - Start with all rooms `ROOM_COLOR_NONE`, all visible doors `DOOR_COLOR_WHITE`, all `VisGrid` cells visible (`1`), and the initial player marker in `1F Main Hall` (and open the multi-floor set on `1F` by default so the user immediately sees the player in 1F Main Hall!).
   - Also make `--level levels/re2-library-1f.lvl` or `--level levels/re2-library-2f.lvl` detect and load the sibling 3-floor set cleanly (not only `--level levels/re2-library.lvl`)!
3. **Verify with `python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check`** and visually inspect `overlay_1f.png`, `overlay_2f.png`, and `overlay_3f.png` until every room, corridor, door, stair, and ladder aligns tightly with the stitched reference maps.
4. Update `tools/verify_stair_smooth.sh` start/target coordinates to match the new pixel-accurate coordinates and verify all stairwell + ladder cases pass.

---

## Priority 2 — Fix Stairwells & Ladders Rendering, Direction, Rails, and 2F Stacking

### What Is Wrong (`src/editor.c`)
1. **Stairwells & ladders invisible on upper floors (`src/editor.c:10374-10416`):** `map_floor` only loops over `lv->stairwells` and `lv->ladders` for the single passed floor `lv`. Because each connector is stored once on `low_floor`:
   - `2F` fails to draw ALL 6 stairwells coming up from `1F` (Main Hall West/East, West Lower, East Lower, Boiler/Roof, Fire Escape).
   - `3F` fails to draw ALL 4 stairwells AND both ladders coming up from `2F` — 3F literally renders ZERO stairs and ZERO ladders!
2. **Vertical stair flights draw horizontal top/bottom bars instead of side rails (`src/editor.c:10397-10400`):**
   ```c
   map_world_line(e, r.min, v2(r.max.x, r.min.y), 1.4f, rail);
   map_world_line(e, v2(r.min.x, r.max.y), r.max, 1.4f, rail);
   ```
   This ignores `horiz`! Vertical flights (`STAIR_CLIMB_NORTH` / `STAIR_CLIMB_SOUTH`) must draw left/right rails (`(min.x, min.y)-(min.x, max.y)` and `(max.x, min.y)-(max.x, max.y)`).
3. **Tread gradient ignores climb direction (`src/editor.c:10386`):** `float a = 0.28f + 0.62f * t;` always brightens toward `+x` / `+y`, which is backwards for `STAIR_CLIMB_NORTH` (climbs `max.y -> min.y`) and `STAIR_CLIMB_WEST` (climbs `max.x -> min.x`). Bright end MUST always be at the **high (`z_high`)** end (`STAIR_CLIMB_NORTH` and `STAIR_CLIMB_WEST` use `1.0f - t`)!
4. **Cluttered/colliding stair cues & missing stacked-2F priority (`src/editor.c:7963-8012`):**
   - On 2F, stacked stairwells (`1F<->2F` and `2F<->3F`) draw `^ 3F` and `v 1F` directly on top of each other (`v ^ 3F` collides), and ladder cues overlap room names (`Armory`).
   - No uphill directional chevron on stair flights, no dark outline backing on white ladder icons, and no active-stairwell priority dimming on stacked 2F stairwells during Play mode.

### Required Fixes
1. Extract stairwell and ladder rendering out of per-floor `map_floor` into dedicated `map_stairwells(...)` and `map_ladders(...)` passes that iterate across **all loaded floors `f = 0..e->floor_count-1`**:
   - In Edit mode: draw every stairwell with `stairwell_visible_on(sw, e->floor_index)` and every ladder with `ladder_visible_on(ld, e->floor_index)`.
   - In Play mode: compute per-stairwell alpha from `view_z = current_view_z(e)` (`clampf(1.0f - dist, 0.0f, 1.0f)`). Draw non-active stairwells first; if `e->player_sw_ref >= 0`, dim any non-active stairwell whose XY bounds overlap the active stairwell by `0.35f`, and draw `e->player_sw_ref` **last at `1.0f`** so stacked 2F stairwells never clash!
2. Fix side rails (`horiz` → top/bottom edges; `!horiz` → left/right edges) and tread alpha gradient (`bool bright_at_max = (fl->dir == STAIR_CLIMB_SOUTH || fl->dir == STAIR_CLIMB_EAST); float grad = bright_at_max ? t : (1.0f - t);`).
3. Add a subtle, clean uphill directional chevron (`^` / `>` / `v` / `<`) inside each flight, and draw ladders with a tight `#050506` backing silhouette behind crisp `#e4e6e8` vertical rails + 4 horizontal rungs.
4. De-clutter floor cues (`draw_stair_cues`):
   - Only draw a cue at the **current-floor entry mouth** (pointing to the destination floor, e.g. `▲ 2F` on 1F, `▼ 1F` / `▲ 3F` on 2F, `▼ 2F` on 3F) — offset stacked 2F labels cleanly (e.g. `▼ 1F` slightly toward the descending flight entrance and `▲ 3F` slightly toward the ascending flight entrance, or combine into one crisp `1F ⇅ 3F` pill when two mouths coincide within 16px!).
   - Only show intermediate `1.5F`/`2.5F` landing pills when zoomed in (`zoom >= 1.2f`) or while traversing that stairwell (`play_mode && ref == player_sw_ref` or `play_debug`), and cull all stair/ladder cues whose screen position sits in a hidden cell (in Play / Preview-hidden mode)!

---

## Priority 3 — True Sokol GLSL 410 Shaders in `src/map_render.{h,c}`

### What Is Wrong
- `src/map_render.c` only has a 4-line pass-through shader (`frag_color = v_color;`).
- The legacy ImGui `draw_grid(e)` is still drawn on top of the Sokol canvas (`src/editor.c:8089`), giving a bright dense grey grid instead of the subtle RE2 dashed blueprint grid, and bleeding over hidden cells in Play mode.
- Room fills draw 8 crude nested quads (`src/editor.c:10306-10318`) with ugly internal seams between multi-rect room pieces instead of a smooth inner wall shadow vignette.
- Visibility masking is drawn as black quads on top of Sokol geometry instead of GPU fragment masking via `u_vis_tex`, and only masks `e->level.vis` (breaking 2-floor cross-fade masking).
- The player arrow (`src/editor.c:10468-10495`) is a spiky 2-triangle dart with NO dark `#181006` outline and a crude 16-triangle linear fan glow — visually nothing like `docs/re2-overhaul/ref/ref_player_arrow.png`.
- Room labels disappear completely in Play mode (`src/editor.c:8094`: `if (!e->play_mode) draw_labels(e);`).

### Required Fixes
1. **Remove ImGui `draw_grid(e)`** and implement **Pass 1 (`pip_grid`)** in `src/map_render.c`:
   - Full-canvas quad whose GLSL 410 fragment shader converts pixel → world XY via `(u_cam_center, u_cam_zoom, u_canvas_rect)` and draws `#040506` void + subtle RE2 dashed blueprint grid every `18.0 wu` with tiny `+` ticks at intersections (`#1d242b`, alpha `0.42`).
   - Samples `u_vis_tex` (`SG_PIXELFORMAT_R8` texture bound via Sokol's `sg_view` + `sg_sampler` + `sg_shader_texture_sampler_pair`):
     - In Play mode or `preview_hidden`: hidden cells (`vis < 0.5`) render pure `#040506` with no grid.
     - In Edit mode (default): hidden cells render a crisp subtle diagonal hatch over `#040506`.
2. **Implement per-floor Chamfer wall-distance texture + Pass 2 (`pip_rooms`)**:
   - Build a lightweight per-floor `R8` texture (e.g. `320×280` covering level bounds, computed once per floor load via 2-pass Chamfer distance transform from all non-detail walls, `< 1 ms`) storing distance to nearest exterior wall (`0` on wall → `255` at `>= 18 wu` inside).
   - Fragment shader samples `u_wall_dist_tex` and `u_vis_tex`:
     - `vignette = smoothstep(0.0, 0.85, d) * 0.58 + 0.42;`
     - `ROOM_COLOR_RED`: `mix(vec3(0.15, 0.027, 0.035), vec3(0.36, 0.086, 0.098), vignette)`
     - `ROOM_COLOR_BLUE`: `mix(vec3(0.051, 0.11, 0.15), vec3(0.118, 0.235, 0.306), vignette)`
     - Multiplies alpha by visibility (`0.0` in Play/Preview when hidden; `0.22` in Edit when hidden).
   - Zero internal seams across multi-rect L/U/T rooms, matching `ref/aligned_1f.png` & `ref/aligned_2f.png`!
3. **Implement GPU-masked Pass 3 (`pip_geom`)** for walls, doors, stair treads/rails, and ladders:
   - Fragment shader samples each floor's own `u_vis_tex` at the fragment's world XY (`0.0` alpha in Play/Preview when hidden; `0.22` alpha in Edit when hidden) AND performs smooth 1px edge anti-aliasing via a vertex `edge_uv` attribute!
   - Works cleanly for BOTH floors independently during `1.5F`/`2.5F` cross-fading!
4. **Implement Pass 4 (`pip_glow` + `pip_player`) matching `docs/re2-overhaul/ref/ref_player_arrow.png`**:
   - **`pip_glow` (additive blend):** Quad (`r = 28 px`) centered on player with fragment shader computing smooth radial Gaussian falloff `vec4(1.0, 0.94, 0.76, 1.0) * (0.42 * exp(-3.6 * r2) * smoothstep(1.0, 0.15, r))`.
   - **`pip_player` (alpha blend, analytic SDF fragment shader):** Oriented quad rotated by `owner->player_heading`, evaluating the exact sleek RE2 V-chevron shape from `ref/ref_player_arrow.png` (wide crisp V-wings tapering cleanly to points, open inner notch), filled with champagne-gold gradient (`#ffe999` apex → `#d8b35a` wing tips) and bordered by a tight crisp `#181006` dark outline (`~1.6 px`) with 1px smooth AA!
5. **Keep room labels visible in Play mode (`src/editor.c`):**
   - Draw room labels in BOTH Edit and Play mode!
   - In Play mode, cross-fade labels for `f_lo` (`1 - frac`) and `f_hi` (`frac`) alongside the floors.
   - Cull any label whose world position sits in a hidden cell when `play_mode || preview_hidden`, and dim hidden labels to `~0.25` alpha in Edit mode!

---

## Priority 4 — Fix Visibility Tool, Brush Drag, Hover Highlight, and Cursor Polish

### What Is Wrong (`src/editor.c`)
1. **Hidden cells invisible in Edit mode by default (`src/editor.c:10442`):** Painting hidden cells in Edit mode shows nothing unless `Preview hidden in Edit` is checked.
   - **Fix:** With GPU `u_vis_tex` in `map_render.c`, Edit mode ALWAYS displays hidden cells dimmed (`0.22` alpha) with a subtle diagonal hatch, while `Preview hidden in Edit` switches Edit mode to pure-black Play-mode hiding (`0.0` alpha)!
2. **`vis_brush` combo off-by-one bug (`src/editor.c:8491-8495`):**
   - Currently `e->vis_brush` starts at `1`, is passed raw as combo index (showing `"3x3"`), and saved as `brush + 1` (so `"9x9"` writes `4` = out-of-bounds and paints `4×4` instead of `9×9`).
   - **Fix:** Store `int vis_brush_index` (`0..3`) and map cleanly via `static const int VIS_BRUSH_SIZES[4] = { 1, 3, 5, 9 };`!
3. **Brush drag, right-drag inverse, and brush footprint preview missing:**
   - In `TOOL_VISIBILITY` Brush mode (`vis_mode == 0`), support smooth **click-and-drag** (`io->MouseDown[0]` paints `vis_show_cells`, `io->MouseDown[1]` paints `!vis_show_cells`), committing ONE single `History` undo step when the mouse button is released!
   - In `TOOL_VISIBILITY` Box mode (`vis_mode == 1`), also support right-drag inverse (`!vis_show_cells`).
   - In `TOOL_VISIBILITY` Room mode (`vis_mode == 2`), highlight the hovered room outline and support right-click inverse (`!vis_show_cells`).
   - Draw a subtle snapped cell-grid brush preview rectangle around the cursor in Brush mode so the user sees the exact `1×1`/`3×3`/`5×5`/`9×9` cell footprint before clicking!
4. **Dead room hover highlight on uncolored rooms (`src/editor.c:10283-10305`):**
   - `if (a <= 0.0f) continue;` runs BEFORE `if (i == hover_room)`, so uncolored rooms NEVER highlight on hover!
   - **Fix:** Draw the subtle hover highlight outline/tint for `hover_room` BEFORE skipping `ROOM_COLOR_NONE` fill!
5. **Clean RE2 cursor (`draw_re2_cursor` / `draw_nav_hover`):**
   - Hide the bright green `draw_nav_hover` cell box inside the hollow RE2 crosshair ring in normal Play mode (only show `draw_nav_hover` when `e->play_debug` or `e->player_place_pending` is active so the RE2 cursor matches `ref/ref_cursor.png` cleanly!).

---

## Priority 5 — Remove Legacy Editor UI & Dead Code Completely

### What Is Wrong (`src/editor.c`)
- **Legacy `Controls` block in Right Panel** still lists `1 Select, 2 Line, 3 Rectangle, 4 Door, 5 Stairs...`, `Drag a box to mark wall sections for cutting`, `Ctrl+C copy, Ctrl+V paste`, etc., AND overflows/clips horizontally past the panel border.
- **Right Panel `Inspector`** stays permanently `"Nothing selected"` instead of showing hovered/active Room name & color buttons, hovered Door color buttons, and floor summary stats (room counts by color, door counts by color, % cells visible).
- **Left Panel** still shows `Q lock: off`, clips `"Preview hidden in E..."`, `"Block hidden nav (..."`, and `"10973 / 10976 cells vi..."` horizontally, and wraps legacy UI inside `if (0) { ... }` (`src/editor.c:8527`).
- **Floor selector tabs** still draw the legacy floor-onion checkboxes next to `3F / 2F / 1F` in Edit mode.
- **Hidden legacy tools still reachable:** `Tool` enum still has `TOOL_SELECT..TOOL_LABEL`; pressing `Esc` (`src/editor.c:9970`) switches to invisible `TOOL_SELECT`; `auto_select_after_action` (`src/editor.c:1916-1926`) resets `room_brush`, `vis_brush`, `preview_hidden`, and `block_hidden_nav`!
- **Unused dead fields/functions:** `vbuf_staging` in `src/map_render.c:25` and `__attribute__((unused)) draw_player` in `src/editor.c:7920`.

### Required Fixes
1. Shrink `Tool` enum strictly to `{ TOOL_ROOM_COLOR = 0, TOOL_DOOR_COLOR, TOOL_VISIBILITY, TOOL_COUNT }` and remove ALL legacy geometry-drafting gestures, menus (`Select All`, `Delete`, `Copy`, `Paste`), floor-onion checkboxes, image-onion machinery, `Q lock`, `auto_select_after_action`, and `if (0)` dead blocks.
2. Make `Esc` cleanly cancel `vis_box_active` / `player_place_pending` / queued waypoints — NEVER switch to a non-existent tool.
3. Polish Left & Right panels so **zero text clips horizontally** at `1280×800`:
   - Left panel: concise labels (`Preview hidden`, `Block hidden nav`, wrapped cell count `10973/10976 visible`), color swatch indicators next to `Red - Searching` / `Blue - Complete` and `White` / `Blue` / `Red` door buttons, no `Q lock`.
   - Right panel (`Inspector`):
     - Live hovered Room info (name + current color + quick `Black / Red / Blue` buttons when clicked/selected) or hovered Door info.
     - Floor summary (Red rooms, Blue rooms, Default rooms; White/Blue/Red doors; visible cell %).
     - Concise, non-clipping `Controls` list showing ONLY the real shortcuts (`1 Room Color`, `2 Door Color`, `3 Visibility`, `P Play mode`, `F Fit`, `C Center player`, `Space Pause`, `Up/Down Floors`, `Ctrl+Z/Shift+Z Undo/Redo`, `Ctrl+S Save`, `Middle/Space+Drag Pan`, `Wheel Zoom`).
   - Update `Help -> Controls` modal to match the streamlined editor.
4. Remove unused `vbuf_staging` from `src/map_render.c` and unused legacy `draw_player` / `player_image` / `player_sprite.h` plumbing if no longer used.

---

## Mandatory Verification Gate Before Reporting Done

1. **Zero-warning builds** (`-std=gnu11 -Wall -Wextra -Wno-unused-parameter`) for both `test_level` and `editor`.
2. **Core unit tests:** `test_level` prints `ALL CORE TESTS PASSED` (including full 3-floor RPD global reachability across every room/corridor, all 9 stairwells, and both ladders).
3. **Layout fidelity overlay check:**
   ```bash
   python3 tools/build_rpd_levels.py
   python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check
   ```
   Visually inspect `/tmp/re2-layout-check/overlay_{1f,2f,3f}.png` and verify walls, doors, rooms, stairwells, and ladders tightly match `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png` across all 3 floors.
4. **Smooth-walk + ladder suite:** `./tools/verify_stair_smooth.sh` passes every stairwell and ladder case with zero 2D/elevation/heading jumps.
5. **Visual Xvfb screenshots** verifying EVERY item visually:
   - `1F`, `2F`, and `3F` default look: crisp white walls on `#040506` black, faint RE2 dashed blueprint grid, white cased doors, **visible stairs & ladders on 2F and 3F**, properly oriented side rails and climbing tread gradients, clean non-overlapping floor cues, clean non-clipping Left/Right panels, no floor-onion checkboxes.
   - Colored Red & Blue rooms showing smooth continuous Chamfer inner wall shadow vignette (no internal rect seams!) + White, Blue, and Red cased doors + live room hover highlight on uncolored rooms.
   - Visibility masking: dimmed + hatched hidden cells visible immediately in Edit mode; pure-black clipped hidden cells in Play mode (with grid, walls, fills, doors, labels, and stair cues ALL cleanly hidden!) + `Block hidden nav` routing around hidden corridors.
   - Zoomed-in Play mode close-up showing the exact RE2 golden V-chevron player arrow with crisp `#181006` outline + smooth warm radial glow (matching `ref/ref_player_arrow.png`), clean RE2 crosshair + hollow ring cursor (no bright green square cluttering the center), and visible room labels!
