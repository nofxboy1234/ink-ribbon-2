# RE2 Remake RPD Map Overhaul — Sokol 2D Visual Renderer on 3D Navigation

> **Self-contained handoff package (`docs/re2-overhaul/`):** Everything needed to implement this overhaul lives inside this folder:
> - `PLAN.md` — this complete architecture, data-model, shader, navigation, editor UI, and verification specification
> - `measurements.json` — machine-readable transform, calibrated RE2 hex palette, shared cross-floor wall axes, and exact vertical connector coordinates
> - `verify_rpd_layout.py` — automated overlay verifier drawing generated `.lvl` geometry over the stitched panoramas
> - `ref/` — pixel-exact stitched & 3-floor-aligned max-zoom panoramas (`aligned_{1f,2f,3f}.png`), coordinate-gridded sheets (`grid_{1f,2f,3f}.png`), 3-floor RGB alignment proof (`aligned_overlay_rgb.png`), zoomed-out 3F overview (`overview_3f_f081.png`), and visual close-ups (`ref_player_arrow.png`, `ref_cursor.png`, `ref_doors_white_blue_red.png`)

---

## Goal

Overhaul Ink Ribbon so the entire 1F–3F Raccoon City Police Station map matches the exact layout, corridor/room scale, and visual craft of the RE2 Remake in-game map (`/home/dylan/Downloads/re2-map/video-2.mp4`, `00:21:21`–`00:23:18`), rendered natively in **Sokol (`sokol_gfx`)**, while keeping a **3D spatial model behind the scenes** for navigation, 9 stairwells, 2 navigable vertical ladders, continuous `player_z` elevation, and smooth floor cross-fading.

### Approved Design Decisions

1. **Streamlined Editor UI:** Replace the legacy geometry-drawing tools (`Select`, `Line`, `Rect`, `Door`, `Stairs`, `Label`, `Marquee wall-cut`, `Image/Floor Onion`) completely. Keep only **Room Color**, **Door Color**, **Visibility / Loaded Cells**, and **Play Mode**.
2. **Default Look & Coloring:** Render all 3 floors with crisp white walls on a pure black background (`#040506`) and all doors white by default. Let the editor set any room/corridor region to **Red** (*Currently Searching*), **Blue** (*Search Completed*), or **Default (Black)**, and any door to **White**, **Blue**, or **Red**. Ignore all map icons (exclamation diamonds, typewriters, item boxes, key emblems).
3. **Visibility / Loaded Cells:** Support painting/boxing/room-filling hidden/unloaded cells on a per-floor grid aligned to `8.0` world units (`VIS_CELL_SIZE == NAV_CELL_SIZE`). In Edit mode, hidden cells display dimmed with a subtle hatch (plus a "Preview hidden in Edit" toggle); in Play mode, they mask cleanly to pure black in the Sokol fragment shader, with an optional **"Block hidden nav"** toggle to make hidden cells non-walkable.
4. **3D Vertical Connectors:** Include all **9 MapGenie Claire A stairwells** plus both **navigable vertical ladders** (`2F Library ↔ 3F Library` and `2F Roof ↔ 3F Balcony`), with clear directional and floor cues so players immediately know which floor's stairs they are on and which direction they climb.
5. **Authentic RE2 Player & Cursor:** Match the video's **golden-cream V-chevron player arrow with crisp dark contour and soft warm radial glow** and the **edge-to-edge thin crosshair + hollow center ring cursor**.

---

## Pre-Stitched Reference Assets (`docs/re2-overhaul/ref/`)

All three max-zoom floors have already been extracted from `/home/dylan/Downloads/re2-map/video-2.mp4` (`00:21:21`–`00:23:18`), crosshair-masked, stitched, and pixel-aligned onto a **single shared `2800 × 2350` coordinate canvas** (verified to ±1 px across 1F, 2F, and 3F). Use these files directly as pixel-exact ground truth:

| File | Description |
| --- | --- |
| `ref/aligned_1f.png` | Pixel-exact stitched 1F max-zoom panorama (`2800×2350`) |
| `ref/aligned_2f.png` | Pixel-exact stitched 2F max-zoom panorama (`2800×2350`) |
| `ref/aligned_3f.png` | Pixel-exact stitched 3F max-zoom panorama (`2800×2350`) |
| `ref/grid_1f.png` | `aligned_1f.png` overlaid with world-unit coordinate grid (every `50 wu`, cyan origin `(0, 0)`) |
| `ref/grid_2f.png` | `aligned_2f.png` overlaid with world-unit coordinate grid (every `50 wu`, cyan origin `(0, 0)`) |
| `ref/grid_3f.png` | `aligned_3f.png` overlaid with world-unit coordinate grid (every `50 wu`, cyan origin `(0, 0)`) |
| `ref/aligned_overlay_rgb.png` | 3-floor RGB edge alignment proof (`R=1F`, `G=2F`, `B=3F`) confirming exact vertical alignment |
| `ref/overview_3f_f081.png` | Zoomed-out 3F overview showing the complete Main Hall 3F C-shaped perimeter corridor |
| `ref/ref_player_arrow.png` | Zoomed close-up of the RE2 golden V-chevron player arrow + warm radial glow |
| `ref/ref_cursor.png` | Zoomed close-up of the RE2 edge-to-edge crosshair + hollow center ring cursor |
| `ref/ref_doors_white_blue_red.png` | Side-by-side 6× close-up of White, Blue, and Red cased doors |

---

## Coordinate System, Scale & Palette Specifications

*(All values are also stored in `docs/re2-overhaul/measurements.json`.)*

### Exact Pixel-to-World Mapping

Convert any pixel `(px, py)` on `ref/aligned_{1f,2f,3f}.png` directly to world units `(wx, wy)` via:

```python
WORLD_ORIGIN_PX = (1280.0, 1200.0)   # Center of Main Hall
PX_PER_WORLD    = 3.0                # 3.0 max-zoom pixels == 1.0 world unit

def px_to_world(px, py):
    return (round((px - 1280.0) / 3.0, 2), round((py - 1200.0) / 3.0, 2))
```

| Metric | Aligned Pixel Measurement | World Units (`PX_PER_WORLD = 3.0`) |
| --- | --- | --- |
| Full station X span | `px ∈ [132, 2624]` (`2492 px`) | `wx ∈ [-382.7, +448.0]` (`~831 wu`) |
| Full station Y span | `py ∈ [126, 2265]` (`2139 px`) | `wy ∈ [-358.0, +355.0]` (`~713 wu`) |
| Standard corridor width | `78–96 px` | `26–32 wu` (`3.2–4.0` nav cells) |
| Narrowest corridor (3F Main Hall perimeter / 1F Interrogation hall) | `56–68 px` | `18.7–22.7 wu` (`2.3–2.8` nav cells) |
| Standard door bar length × thickness | `32 × 10 px` | `10.5–12.0 × 3.2 wu` (with dark casing) |
| Blueprint dashed grid pitch | `54 px` | `18.0 wu` |
| Nav / Visibility grid (`8.0 wu` cell) | `~106 × 92` cells | `~9,752` cells (`< 50%` of `NAV_MAX_CELLS = 20000`) |

### Verified Shared Cross-Floor Wall Anchors

Every vertical landmark must share the exact same world axis across floors (verified ±1 px in `ref/aligned_overlay_rgb.png`):

| Architectural Axis | Aligned Pixel | World Coord | Floors |
| --- | --- | --- | --- |
| Far West outer wall (Operations / Shower / STARS / Records / Linen) | `px = 132` | `wx = -382.7` | 1F, 2F |
| West Storage Room west wall (3F) | `px = 233` | `wx = -349.0` | 3F |
| Library / West Wing east wall (= Main Hall west outer wall) | `px = 995` | `wx = -95.0` | 1F, 2F, 3F |
| Main Hall west inner atrium edge | `px = 1078` | `wx = -67.3` | 1F, 2F, 3F |
| Main Hall east outer wall | `px = 1531` | `wx = +83.7` | 1F, 2F, 3F |
| Far East outer wall (Boiler/Roof/Break Room/Fire Escape) | `px = 2624` | `wx = +448.0` | 1F, 2F |
| North Wing top wall (Operations / Shower / West Stairwell) | `py = 599` | `wy = -200.3` | 1F, 2F, 3F |
| Main Hall north outer wall | `py = 744` | `wy = -152.0` | 1F, 2F, 3F |
| South Wing bottom wall (Records / Reception / Lounge / Clock Tower / East Office / Fire Escape) | `py = 1670` | `wy = +156.7` | 1F, 2F, 3F |
| Library Ladder center | `(633, 1009)` | `(-215.7, -63.7)` | 2F, 3F |
| Roof / Balcony Ladder center | `(2216, 1063)` | `(+312.0, -45.7)` | 2F, 3F |

### Calibrated RE2 Remake Palette (Un-dimmed Direct Sokol Rendering)

- **Canvas Void:** `#040506`
- **Subtle Dashed Blueprint Grid + `+` Intersections:** `#1d242b` (alpha `0.42`, pitch `18.0 wu`)
- **Walls:** `#dcdcd6` crisp off-white architectural lines (`~2.0 px` screen thickness with 1px smooth AA; `detail` walls like Main Hall desk & Clock Tower pedestal `~1.4 px` at `0.78` alpha)
- **Room Fill — Default (`ROOM_COLOR_NONE`):** transparent / `#040506` black
- **Room Fill — Red (`ROOM_COLOR_RED`, *Currently Searching*):** `#5c1619` interior fading smoothly to `#260709` near exterior room walls via inner vignette
- **Room Fill — Blue (`ROOM_COLOR_BLUE`, *Search Completed*):** `#1e3c4e` interior fading smoothly to `#0d1c26` near exterior room walls via inner vignette
- **Door — White (`DOOR_COLOR_WHITE`, default):** `#dcdcdc` fill with `#050506` `1.5 px` dark casing outline
- **Door — Blue (`DOOR_COLOR_BLUE`, unlocked):** `#2d52c4` fill with `#050506` `1.5 px` dark casing outline
- **Door — Red (`DOOR_COLOR_RED`, locked):** `#b42428` fill with `#050506` `1.5 px` dark casing outline
- **Stair Treads & Rails:** Light grey `#a8adb2` treads (climbing gradient `0.28` low → `0.90` high), `#d0d4d8` side rails
- **Ladder Icon:** Crisp `#e4e6e8` two vertical rails + 4 horizontal rungs with `#050506` outline
- **Player Arrow + Glow:** Champagne-gold V-chevron (`#ffe999` apex → `#d8b35a` wing tips), tight `#181006` dark outline, smooth additive warm cream radial glow (`#fff1c4`, `exp(-3.5 * r*r)`, radius `~2.4×` chevron size)
- **Crosshair Cursor:** Edge-to-edge `1 px` translucent light-grey lines (`#c8c8c8`, alpha `0.62`) flanked by subtle `1 px` `#000000` shadow halo, stopping cleanly at `r = 12 px` hollow center ring (`1.5 px` stroke)

---

## Step-by-Step Implementation Plan

### Step 1 — Extended Data Model (`src/level.h`, `src/level.c`, `src/nav.h`, `src/nav.c`)

#### 1.1 Update `src/level.h` & `src/level.c`
1. **Bump geometry capacities** for the full high-detail RPD 1F–3F layout:
   - `LEVEL_MAX_WALLS`: `512` → `1024`
   - `LEVEL_MAX_ROOMS`: `64` (`ROOM_MAX_RECTS = 16`)
   - `LEVEL_MAX_LADDERS`: `16`
   - `VIS_CELL_SIZE`: `8.0f`, `VIS_MAX_CELLS`: `20000`
2. **Allow non-orthogonal `detail` walls** (in `src/level.c`):
   - Keep collision walls (`detail == false`) strictly orthogonal, while allowing `detail == true` walls to store any finite non-zero segment (`v2_dist(a, b) > 0.01f`). This lets Main Hall's iconic angled north goddess-statue V-alcove and curved central reception desk match `ref/aligned_1f.png` & `ref/aligned_2f.png` accurately while `nav.c` continues ignoring `detail` walls!
3. **Add `RoomColor` and `RoomRegion`:**
   ```c
   #define LEVEL_MAX_ROOMS 64
   #define ROOM_MAX_RECTS 16

   typedef enum {
       ROOM_COLOR_NONE = 0, /* Black / uncolored default */
       ROOM_COLOR_RED = 1,  /* Currently Searching (RE2 crimson) */
       ROOM_COLOR_BLUE = 2, /* Search Completed (RE2 slate blue) */
       ROOM_COLOR_COUNT
   } RoomColor;

   typedef struct {
       char name[LEVEL_LABEL_LEN];
       RoomColor color;
       Rect rects[ROOM_MAX_RECTS];
       int rect_count;
   } RoomRegion;
   ```
   - Add `RoomRegion rooms[LEVEL_MAX_ROOMS]; int room_count;` to `Level`.
   - Implement:
     - `int level_add_room(Level* level, const char* name, RoomColor color, const Rect* rects, int rect_count);`
     - `int level_room_at(const Level* level, Vec2 p);` (returns room index containing `p` in any of its `rects`, or `-1`)
     - `bool level_set_room_color(Level* level, int room_index, RoomColor color);`
4. **Add `DoorColor` to `Door`:**
   ```c
   typedef enum {
       DOOR_COLOR_WHITE = 0,
       DOOR_COLOR_BLUE = 1,
       DOOR_COLOR_RED = 2,
       DOOR_COLOR_COUNT
   } DoorColor;
   ```
   - Add `DoorColor color;` to `Door` (defaults to `DOOR_COLOR_WHITE`).
   - Implement `bool level_set_door_color(Level* level, int door_index, DoorColor color);`.
   - Serialize in column 1 of `door <color> <wall> <t> <width> [hidden]` (backward-compatible with `ink-level 1..4` where column 1 was `0`).
5. **Add navigable vertical `Ladder`:**
   ```c
   #define LEVEL_MAX_LADDERS 16

   typedef struct {
       int low_floor;
       int high_floor;
       Vec2 pos;        /* world XY center of ladder rung icon */
       Vec2 entry_low;  /* walkable point on low_floor */
       Vec2 entry_high; /* walkable point on high_floor */
       bool horizontal; /* false = standard vertical rails (N/S), true = rotated */
   } Ladder;
   ```
   - Stored once on `low_floor`'s `Level` (`Ladder ladders[LEVEL_MAX_LADDERS]; int ladder_count;`).
   - Implement `int level_add_ladder(Level* level, int low_floor, int high_floor, Vec2 pos, Vec2 entry_low, Vec2 entry_high, bool horizontal);` and `bool ladder_visible_on(const Ladder* ld, int floor);`.
6. **Add per-floor cell visibility grid (`VisGrid`):**
   ```c
   #define VIS_CELL_SIZE 8.0f
   #define VIS_MAX_CELLS 20000

   typedef struct {
       bool initialized;
       Vec2 origin;
       int cols;
       int rows;
       float cell;
       /* 1 = visible/loaded (default), 0 = hidden/unloaded. */
       uint8_t visible[VIS_MAX_CELLS];
   } VisGrid;
   ```
   - Add `VisGrid vis;` to `Level`.
   - Implement:
     - `bool level_vis_init_bounds(Level* level, Rect bounds, float cell);` — snaps `origin` to multiples of `cell` (with a 2-cell margin around `bounds`) and fills all cells with `1` (visible).
     - `bool level_vis_is_visible(const Level* level, Vec2 world);` — returns `true` if `!vis.initialized` or outside grid or `vis.visible[r * cols + c] != 0`.
     - `bool level_vis_set_cell(Level* level, int col, int row, bool visible);`
     - `int level_vis_set_rect(Level* level, Rect world_rect, bool visible);` (returns count of cells changed)
     - `int level_vis_set_room(Level* level, int room_index, bool visible);` (sets all cells whose center falls inside any rect of `rooms[room_index]`)
     - `int level_vis_set_all(Level* level, bool visible);`
     - `void level_vis_counts(const Level* level, int* out_visible, int* out_total);`
7. **Update `level_save` / `level_load` (`ink-level 5`):**
   - Continue loading `ink-level 1..4` cleanly.
   - Write `ink-level 5` with:
     - `door <color> <wall> <t> <width> [hidden]`
     - `room_region <color> <rect_count> <x0> <y0> <x1> <y1> ... | <name>`
     - `ladder <low> <high> <px> <py> <elx> <ely> <ehx> <ehy> <horiz>`
     - `visgrid <ox> <oy> <cols> <rows> <cell> <rle_pairs> <val0>:<len0> <val1>:<len1> ...` (only written when `vis.initialized`; compact RLE keeps an all-visible grid to one short line!).

#### 1.2 Update `src/nav.h` & `src/nav.c`
- Increase `NAV_MAX_SOLID_SEGS` from `1536` to `2048`.
- Add `nav_build_with_rails_ex(NavGrid* nav, const Level* level, float cell, float radius, const Vec2 extra_rails[][2], int extra_rail_count, bool block_hidden)`:
  - When `block_hidden` is `true` and `level->vis.initialized`, mark any cell whose center fails `level_vis_is_visible(level, center)` as closed (`open[idx] = false`) before computing connected components and links.
- Keep `nav_build`, `nav_build_at`, and `nav_build_with_rails` forwarding to `_ex` with `block_hidden = false`.

---

### Step 2 — Generate Pixel-Accurate RPD 1F–3F Levels from `docs/re2-overhaul/ref/`

#### 2.1 Create `tools/build_rpd_levels.py`
Build a clean, deterministic generator script that writes `levels/re2-library-1f.lvl`, `levels/re2-library-2f.lvl`, and `levels/re2-library.lvl` (`ink-level 5`) directly from coordinates measured off `docs/re2-overhaul/ref/grid_{1f,2f,3f}.png`, `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png`, and `docs/re2-overhaul/measurements.json` (`wx = (px - 1280)/3.0`, `wy = (py - 1200)/3.0`).

**Geometry & Scale Rules (CRITICAL — "layout and scale of corridors and rooms is extremely important"):**
- Trace every room, corridor, alcove, stepped notch, bookcase island, interior partition, and doorway to match `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png` within `~1–2 wu` (`3–6 px`).
- **Default state on load:**
  - Every `RoomRegion` starts with `color = ROOM_COLOR_NONE` (`0` = black interior, white walls).
  - Every visible `Door` starts with `color = DOOR_COLOR_WHITE` (`0` = white).
  - Every `VisGrid` is initialized covering the unified station bounds `[-400, -376]..[+464, +376]` with all cells visible (`1`).
  - Place the initial player marker in `1F Main Hall` near the central desk (`wx ≈ +12, wy ≈ +68`, facing South `heading = pi`), matching the video!
- **All rooms & regions to include:**
  - **1F (`re2-library-1f.lvl` — 20 `RoomRegion` entries + labels):**
    `Entrance` (stepped south courtyard), `Main Hall` (angled north goddess alcove + central curved/polygonal desk as `detail` walls), `Reception`, `West Office` (inner SW partition + east short decorative 1F `Stairs`), `Operations Room` (+ SW side office), `Records Room`, `Safety Deposit Room` (with SW alcove), `Darkroom` (with interior partition), `West Hallway` (wrapping Operations, Records, Safety Deposit, West Office, Darkroom, West Stairwell), `Interrogation Room`, `Observation Room`, `East North Hallway` (east of Interrogation/Observation), `Boiler Room` (+ NE exterior walkway to north stairs), `Press Room`, `East Office` (interior partition nibs), `East Hallway`, `Bathroom`, `Break Room` (with inner divider), `Watchman's Room`, `Fire Escape` (1F exterior yard).
  - **2F (`re2-library-2f.lvl` — 15 `RoomRegion` entries + labels):**
    `Main Hall` (U-shaped upper balcony with notched south wings wrapping the open 1F atrium), `Shower Room`, `West 2F North Hallway` (connecting Shower Room, West Stairwell, Library), `Armory`, `S.T.A.R.S. Office`, `Linen Room` (+ east closet), `West 2F Corridor` (connecting Shower Room, STARS, Linen, Lounge), `Library` (with north-west/central/east bookcase island cutouts), `Lounge`, `Chief's Office` (+ foyer), `Private Collection Room`, `Waiting Room`, `Art Room` (+ wrapping L-corridor), `Roof` (exterior NE deck), `Fire Escape` (2F exterior SE balcony).
  - **3F (`re2-library.lvl` — 8 `RoomRegion` entries + labels):**
    `West Storage Room` (+ wrapping west outer corridor), `West 3F Stairwell Hall`, `Library` (3F upper catwalk wrapping around open atrium + middle bridge), `Clock Tower` (with central clockwork platform `detail` lines), `Main Hall` (3F C-shaped perimeter corridor along west, south, and east edges of the Main Hall atrium connecting Library east door ↔ Clock Tower east door ↔ East Storage Room west door — see `ref/overview_3f_f081.png`!), `East Storage Room` (+ SE storage alcove), `East 3F Stairwell Hall`, `Balcony`.
- **All 11 Cross-Floor Vertical Connectors (exact coordinates in `measurements.json`, matching MapGenie Claire A & `ref/`):**
  1. `Main Hall West Grand Staircase` (`1F ↔ 2F`, straight, climbs North)
  2. `Main Hall East Grand Staircase` (`1F ↔ 2F`, straight, climbs North)
  3. `West Stairwell Lower` (`1F ↔ 2F`, north of Darkroom → east of Shower Room, 2-flight switchback around central void)
  4. `West Stairwell Upper` (`2F ↔ 3F`, stacked identically above West Stairwell Lower → north of Library 3F)
  5. `East Stairwell Lower` (`1F ↔ 2F`, north of Bathroom → east of Chief's Office, 2-flight U-switchback)
  6. `East Stairwell Upper` (`2F ↔ 3F`, stacked identically above East Stairwell Lower → east of East Storage Room)
  7. `Boiler Room / Roof Exterior Stairs` (`1F ↔ 2F`, NE yard north of Break Room → 2F Roof north edge)
  8. `Fire Escape Exterior Stairs` (`1F ↔ 2F`, SE Fire Escape yard → 2F Fire Escape balcony)
  9. `Library South-East Staircase` (`2F ↔ 3F`, south 2F Library → SE L-turn up to 3F Library catwalk)
  10. `Library Ladder` (`2F ↔ 3F`, `pos = (-215.7, -63.7)`, connecting NW 2F Library ↔ NW 3F Library catwalk)
  11. `Roof / Balcony Ladder` (`2F ↔ 3F`, `pos = (+312.0, -45.7)`, connecting 2F Roof west edge ↔ 3F Balcony east edge)
- **Openings & Walkability:**
  - Every doorway shown in the video gets a visible `DOOR_COLOR_WHITE` `door`.
  - Every open passage/archway between rooms/corridors (e.g. Reception ↔ Main Hall, Library 2F ↔ Shower hallway, Main Hall 3F ↔ perimeter corridor) gets a `hidden = 1` `door` so `nav_build` carves a clean passage while rendering no door bar.

#### 2.2 Run `docs/re2-overhaul/verify_rpd_layout.py`
After running `python3 tools/build_rpd_levels.py`, run:
```bash
python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check
```
Visually inspect `/tmp/re2-layout-check/overlay_{1f,2f,3f}.png` and iterate on `tools/build_rpd_levels.py` until every room, corridor, alcove, pillar, door, stairwell, and ladder matches `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png` closely!

---

### Step 3 — Dedicated Sokol 2D Map Renderer (`src/map_render.h`, `src/map_render.c`)

Create a dedicated Sokol (`sokol_gfx`) 2D rendering module using **GLSL 410 (`SOKOL_GLCORE`)**.

> **Important Sokol API note for this repo's vendored `vendor/sokol/sokol_gfx.h`:**
> This version of Sokol uses the `sg_view` + `sg_shader_texture_sampler_pair` API (NOT legacy `sd.fs.images[]`). Use:
> - `sd.vertex_func.source = ...; sd.vertex_func.entry = "main";`
> - `sd.fragment_func.source = ...; sd.fragment_func.entry = "main";`
> - `sd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;`
> - `sd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;`
> - `sd.texture_sampler_pairs[0] = (sg_shader_texture_sampler_pair){ .stage = SG_SHADERSTAGE_FRAGMENT, .view_slot = 0, .sampler_slot = 0, .glsl_name = "u_vis_tex" };`
> - Bind via `bind.views[0] = view; bind.samplers[0] = sampler;`
> - Upload dynamic `R8` textures cleanly using `sg_image_desc` with `.usage.stream_update = true` (or `.usage.dynamic_update = true`) + `sg_update_image(img, &(sg_image_data){ .mip_levels[0] = { .ptr = data, .size = size } })`.

#### 3.1 Render Passes inside `map_render_draw()` (clipped to `canvas` via `sg_apply_viewport` & `sg_apply_scissor_rect`)

1. **Per-Floor GPU Textures (cached & updated only when dirty):**
   - `vis_tex[FLOOR_MAX]` (`SG_PIXELFORMAT_R8`, `cols × rows`): `255` = visible, `0` = hidden. Re-uploaded whenever a visibility cell changes.
   - `wall_dist_tex[FLOOR_MAX]` (`SG_PIXELFORMAT_R8`, e.g. `320 × 280` covering level bounds): precomputed once per floor via a fast 2-pass Chamfer distance transform from all non-detail walls (`0` on wall → `255` at `>= 18 wu` inside room). Produces **authentic RE2 Remake soft inner wall shadow vignette** inside every red & blue room regardless of L/U/T shape or bookcase islands!
2. **Pass 1 — Background & RE2 Blueprint Grid (`pip_grid`):**
   - Full-canvas quad. Fragment shader converts pixel → world XY via `(u_cam_center, u_cam_zoom, u_canvas_rect)`.
   - Renders `#040506` void + faint dashed blueprint grid every `18.0 wu` with subtle `+` intersection ticks (`#1d242b`, alpha `0.42`).
   - Samples `u_vis_tex`: in Play / Preview-Hidden mode, hidden cells render pure `#040506` (no grid); in Edit mode, hidden cells show a subtle dark diagonal hatch pattern over `#040506`.
3. **Pass 2 — Room Fills with Inner Wall Vignette (`pip_rooms`):**
   - Draws every `RoomRegion` with `color != ROOM_COLOR_NONE` (weighted by `lo_alpha` / `hi_alpha` during play-mode floor cross-fading!).
   - Fragment shader samples `u_wall_dist_tex` (`d ∈ [0, 1]`):
     - `vignette = smoothstep(0.0, 0.85, d) * 0.58 + 0.42;`
     - `ROOM_COLOR_RED`: `mix(vec3(0.15, 0.027, 0.035), vec3(0.36, 0.086, 0.098), vignette)`
     - `ROOM_COLOR_BLUE`: `mix(vec3(0.051, 0.11, 0.15), vec3(0.118, 0.235, 0.306), vignette)`
     - Multiplies alpha by `vis_mask` (`0.0` if hidden in Play/Preview; `0.22` if hidden in Edit!).
   - Also supports a subtle hover highlight outline/tint in `TOOL_ROOM_COLOR` or `TOOL_VISIBILITY (Room)` mode.
4. **Pass 3 — Anti-Aliased Map Geometry (`pip_geom`):**
   - Dynamic vertex buffer emitting screen-space AA quads (`uv` edge-distance attribute for 1px smooth anti-aliasing) + world XY for `u_vis_tex` visibility masking:
     - **Stair treads & rails:** For each floor's `Stairs` and `Stairwell` flights, emit crisp parallel `#a8adb2` treads fading smoothly along the climb direction (`0.28` at low end → `0.90` at high end), crisp `#d0d4d8` side rails, and a clean subtle uphill directional chevron in the flight center.
       - **Stacked 2F stairwell clarity:** In Play mode (`crossfade`), draw non-active stairwells first; if the player is actively on `player_sw_ref`, dim any other stairwell whose XY bounds overlap `player_sw_ref` by `0.35`, and draw `player_sw_ref` **last at `1.0`** so it is always unmistakable which stairwell you are traversing!
     - **Walls:** Every solid span from `level_wall_solid_spans_ex(lv, w->id, 0.0f, true, ...)` rendered as a crisp `#dcdcd6` AA quad (`2.0 px` screen thickness; `detail` walls at `1.4 px`, `0.78` alpha).
     - **Doors:** Every non-hidden `Door` rendered as a 2-layer quad matching `ref/ref_doors_white_blue_red.png`: `#050506` dark casing (`+2.5 px` border) + inner fill (`#dcdcdc` White / `#2d52c4` Blue / `#b42428` Red, thickness `max(3.2 * zoom, 3.5px)`). Hovering in `TOOL_DOOR_COLOR` adds a subtle bright highlight border.
     - **Ladders:** Every `Ladder` visible on the floor rendered as crisp `#e4e6e8` two vertical rails + 4 horizontal rungs over a tight `#050506` backing silhouette (matching `ref/aligned_2f.png` & `ref/aligned_3f.png`).
5. **Pass 4 — RE2 Player Arrow + Warm Radial Glow (`pip_glow` + `pip_player`):**
   - Drawn when player is present and `fabsf(e->player_z - current_view_z(e)) < 0.99f` (always visible on top in Play mode so the player never loses sight of themselves).
   - **`pip_glow` (additive blend):** Square quad (`r = 28 px`) centered on player, fragment shader outputs `vec4(1.0, 0.94, 0.76, 1.0) * (0.42 * exp(-3.6 * r2) * smoothstep(1.0, 0.15, r))`.
   - **`pip_player` (alpha blend, analytic SDF in fragment shader):** Oriented quad rotated by `owner->player_heading`, evaluating the exact RE2 sleek V-chevron SDF matching `ref/ref_player_arrow.png`:
     - Fill gradient: `#ffe999` (apex/core) → `#d8b35a` (wing tips)
     - Crisp dark outline: `#181006` (`~1.6 px`) with 1px smooth AA edge.
6. **Pass 5 — RE2 Crosshair Cursor (`pip_cursor`):**
   - Drawn when pointer is inside the canvas (with `igSetMouseCursor(ImGuiMouseCursor_None)` while hovered), matching `ref/ref_cursor.png`:
     - Edge-to-edge horizontal & vertical `1 px` lines (`#c8c8c8`, alpha `0.62`, flanked by `1 px` `#000000` at `0.45` alpha), cleanly broken inside `r = 12 px`.
     - Crisp hollow center ring (`r = 12 px`, `1.5 px` stroke, analytic ring SDF in fragment shader).
     - When `TOOL_VISIBILITY` is active, also renders the cell-aligned brush / box-drag preview outline.

#### 3.2 Wire into `src/main.c`, `src/editor.h`, `fibs.ts`
- `fibs.ts`: add `'map_render.c'` to target `editor`.
- `src/editor.h`: declare `void editor_render_map(Editor* editor);` and `void editor_draw_map(Editor* editor);`.
- `src/main.c`: call `editor_render_map(editor)` after `simgui_flush()` and `editor_draw_map(editor)` right after `sg_begin_pass(...)` and before `simgui_draw()`, so Sokol renders the entire map natively and ImGui renders crisp HUD/labels/panels on top!

---

### Step 4 — Streamlined Editor UI & 3D Stairwell + Ladder Navigation (`src/editor.c`)

#### 4.1 Streamline Editor Tools & Panels
- **Replace the 6 old geometry tools** with:
  ```c
  typedef enum {
      TOOL_ROOM_COLOR = 0, /* 1: set room/corridor color (Default / Red / Blue) */
      TOOL_DOOR_COLOR,     /* 2: set door color (White / Blue / Red) */
      TOOL_VISIBILITY,     /* 3: hide/show cell areas (Brush / Box / Room) */
      TOOL_COUNT,
  } Tool;
  ```
- **Remove legacy geometry-editing machinery:** remove `TOOL_LINE`, `TOOL_RECT`, `TOOL_DOOR`, `TOOL_STAIRS`, `TOOL_LABEL`, `TOOL_SELECT`, wall/shape/door/stair drafting & resizing gestures, vertex dragging, marquee wall cutting, clipboard copy/paste/duplicate, image onion skin, floor onion skin, and their modals/inspector panes.
- **Left Panel (compact, clean RE2 styling):**
  - **Tools:** `1 Room Color`, `2 Door Color`, `3 Visibility Cells`
  - **Tool Options (context-sensitive):**
    - *Room Color:* Swatch buttons (`Default (Black)`, `Red — Currently Searching`, `Blue — Search Completed`), hint (*"Click a room to set its color; right-click to reset"*), buttons: `Reset floor rooms`, `Reset all rooms`.
    - *Door Color:* Swatch buttons (`White (Default)`, `Blue (Unlocked)`, `Red (Locked)`), hint (*"Click a door to set its color; right-click to cycle"*), buttons: `Reset floor doors`, `Reset all doors`.
    - *Visibility Cells:*
      - Action toggle: `Hide cells` / `Show cells` (right-drag always applies the inverse!)
      - Mode toggle: `Brush` (size `1×1`, `3×3`, `5×5`, `9×9` cells), `Box` (drag marquee), `Room` (click any room to hide/show all its cells)
      - Checkboxes: `Preview hidden in Edit`, `Block hidden nav (Play mode)`
      - Buttons: `Show all (floor)`, `Hide all (floor)`
  - **Player:** `Play mode (P)` checkbox, `Place player` / `Remove player`, compact play controls note.
- **Right Panel (compact Inspector):**
  - Displays hovered/active Room name & quick color buttons, hovered Door color buttons, floor summary (visible cell %, red/blue room counts, white/blue/red door counts), and concise keybind reference (`1-3` tools, `P` Play, `F` Fit, `C` Recenter, `Space` Pause, `D` Nav debug, `Up/Down` Floors, `Ctrl+Z/Shift+Z` Undo/Redo, `Ctrl+S` Save).
- **Canvas ImGui Overlay (drawn cleanly over Sokol map, with `ImGuiWindowFlags_NoBackground`):**
  - **Room labels:** Crisp white labels (`LABEL_COL`), culled when their world position sits in a hidden cell (in Play mode or when `Preview hidden` is on), and alpha-cross-faded during `1.5F`/`2.5F` floor transitions!
  - **Simple, unmistakable stair & ladder direction/floor cues:**
    - Near every stairwell entrance on the current floor, draw a compact clean pill (`▲ 2F`, `▼ 1F`, `▲ 3F`, `▼ 2F`) and on intermediate landings `1.5F` / `2.5F` (subtly faded with floor cross-fade alpha, and brightened on the active stairwell!).
    - Near every ladder, draw a clean compact badge (`▲ 3F` on 2F, `▼ 2F` on 3F) when hovered or on the active route!
  - **Play-mode route polyline & waypoints:** Keep existing `draw_player_path` and `draw_waypoints` (z-faded cleanly with `route_segment_alpha`).
  - **Right-edge RE2-style `3F / 2F / 1F` floor tabs** + floating `1.5F` / `2.5F` pill while mid-stair or mid-ladder.
  - **Bottom status strip** & top-right FPS readout.
- **Undo/Redo & Save/Load:**
  - Every Room Color click, Door Color click, and Visibility Brush/Box/Room stroke commits to `History` (`Ctrl+Z` / `Ctrl+Shift+Z`).
  - `Ctrl+S` saves all 3 floors in `ink-level 5`, preserving room colors, door colors, visibility grids, and player state!

#### 4.2 Extend 3D Behind-the-Scenes Navigation for Ladders & `block_hidden_nav`
- **Navigable Ladders (`plan_unified_route_3d_raw` & `update_player_step`):**
  - In the cross-floor portal graph, add each `Ladder` as a bidirectional portal between `entry_low` (on `low_floor`) and `entry_high` (on `high_floor`) with 3D travel distance `STAIRWELL_STORY_HEIGHT * 1.15f`.
  - When building the unified 3D polyline across a ladder portal, emit the entry point on the source floor (`z = from_floor`), the ladder position (`pos`, `z = from_floor`), the ladder position at the destination elevation (`pos`, `z = to_floor`), and the exit point (`entry_dest`, `z = to_floor`).
  - In `update_player_step`: when a path segment is purely vertical (`v2_dist(a, b) < 0.01f && fabsf(z_b - z_a) > 0.01f`), advance `player_z` smoothly toward `z_b` at rate `PLAYER_SPEED / STAIRWELL_STORY_HEIGHT` per second! This automatically drives the exact same smooth `1.5F`/`2.5F` floor cross-fade, updates `sync_player_floor_owner`, and announces `"Ladder up to 3F"` / `"Ladder down to 2F"` without any teleport or jump!
- **`block_hidden_nav` wiring:**
  - Pass `e->block_hidden_nav` into `nav_build_with_rails_ex` inside `cached_floor_nav`.
  - Whenever visibility cells change while `e->block_hidden_nav` is on (or when toggling `e->block_hidden_nav`), invalidate `e->floor_nav_valid[f]` and `e->nav_ready = false` so Play mode immediately routes around hidden cells!

---

### Step 5 — Tests & Documentation

#### 5.1 Update `tests/test_level.c`
- Add comprehensive unit tests:
  1. `test_rooms_doors_ladders`: `RoomRegion` creation, `level_room_at`, `level_set_room_color`, `DoorColor` mutation, `Ladder` creation/visibility, and `ink-level 5` save/load round-trip.
  2. `test_visgrid_and_nav_blocking`: `VisGrid` init, cell/rect/room hide & show, RLE save/load round-trip, and `nav_build_with_rails_ex` verifying hidden corridors block A* when `block_hidden = true` and stay walkable when `block_hidden = false`.
  3. `test_rpd_global_network`: Load the generated `levels/re2-library-{1f,2f,''}.lvl`, verify every room region's interior is walkable, verify all 9 stairwells + 2 ladders are valid, and run a 3-floor BFS/Dijkstra across all floors + stairwells + ladders proving **every single walkable room & corridor across 1F, 2F, and 3F is mutually reachable from 1F Main Hall**!

#### 5.2 Update `tools/verify_stair_smooth.sh`
- Update start/target coordinates to the new pixel-accurate RPD world coordinate frame and test:
  - Multi-floor stairwell walks (1F Main Hall → 2F Library → 3F Clock Tower → 3F East Storage → 1F Boiler Room → 1F Fire Escape → 2F Fire Escape).
  - Ladder climbs/descents (`2F Library ↔ 3F Library` and `2F Roof ↔ 3F Balcony`) verifying smooth continuous `z` transition, zero position jumps, zero heading snaps, and exact arrival.

#### 5.3 Update `README.md` & `docs/editor-ui-spec.md`
- Document the Sokol 2D RE2 Remake map renderer, the 3D behind-the-scenes navigation model (9 stairwells + 2 ladders), the streamlined 3-tool + Play Mode editor, and `tools/build_rpd_levels.py`.

---

## Verification Checklist (Required Before Finishing)

1. **Zero-warning builds:**
   ```bash
   ./fibs build --rebuild
   ```
   Confirm **0 warnings and 0 errors** across `ink-core`, `test_level`, and `editor`.
2. **Core, Visibility, Ladder & Full-RPD Reachability Unit Tests:**
   ```bash
   ./.fibs/dist/$(./fibs config --get)/test_level
   ```
   Confirm `ALL CORE TESTS PASSED`.
3. **Layout Fidelity Overlay Verification:**
   ```bash
   python3 tools/build_rpd_levels.py
   python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check
   ```
   Visually inspect `/tmp/re2-layout-check/overlay_{1f,2f,3f}.png` and verify every room, corridor, alcove, door, stairwell, and ladder matches `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png` accurately in layout and scale.
4. **3D Smooth-Walk & Ladder Traversal Suite:**
   ```bash
   ./tools/verify_stair_smooth.sh
   ```
   Confirm every stairwell and ladder route finishes with zero 2D jump, zero `z` jump, and zero heading snap.
5. **Visual Xvfb Screenshot Checks:**
   Capture and inspect screenshots of the running Sokol editor confirming:
   - Default all-white walls on `#040506` black background + subtle dashed blueprint grid + all white doors + zero map icons on 1F, 2F, and 3F.
   - Red (*Currently Searching*) and Blue (*Search Completed*) rooms with smooth RE2 inner wall vignette shadow + White, Blue, and Red cased doors.
   - Visibility / Loaded cell masking: dimmed/hatched in Edit mode vs pure-black masked in Play mode (including partial corridor hiding and `Block hidden nav` re-routing).
   - RE2 golden V-chevron player arrow with soft warm radial glow, edge-to-edge crosshair + hollow center ring cursor, clear stair direction/floor cues (`▲ 2F` / `▼ 1F` / `1.5F` / `2.5F`), and smooth `1.5F`/`2.5F` cross-fade with clean stacked-stairwell priority on 2F.
