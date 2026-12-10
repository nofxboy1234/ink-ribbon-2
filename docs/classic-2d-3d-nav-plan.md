# Classic 2D Map Renderer on Top of 3D Navigation

## Goal

Restore the classic 2D Ink Ribbon visual aesthetic—pure `#040404` black canvas, unfilled architectural wall outlines, bright white static door bars, smooth alpha-fading 2D stair treads, clean room labels, and continuous `z`-driven floor cross-fading (`1.5F` / `2.5F`)—while keeping the entire **3D stairwell model, continuous `(x, y, player_z)` navigation/routing engine, and complete 10-stairwell RPD 1F–3F map** running behind the scenes.

### Approved Design Decisions

1. **Classic 2D only:** Remove the 3D visual view mode (`V`), perspective orbit camera, hardware 3D renderer (`src/render3d.{h,c}`), and 3D projection module (`src/view3d.{h,c}`). All 3D state lives strictly in the data/navigation layer (`Stairwell`, `player_z`, `RouteEndpoint3D`, `plan_unified_route_3d_raw`, `update_player_step`).
2. **Player marker:** Classic directional beveled chevron arrow recolored to **Dracula purple (`#bd93f9`)**.
3. **Doors in play mode:** Static bright white bars (`DOOR_WHITE_COL`); remove animated door swing state (`door_open`, `update_doors`).

> **Reference commit:** `b95a65e` is the last pure-2D commit before the 3D view/renderer was added. You can inspect `git show b95a65e:src/editor.c` whenever you want to cross-check exact classic 2D rendering helpers, colors, or UI wording.

---

## Architecture: What Stays vs. What Changes

### Keep Completely Intact (Do Not Regress)
- `levels/re2-library-1f.lvl`, `levels/re2-library-2f.lvl`, `levels/re2-library.lvl` — the complete RPD 1F–3F map with all 10 procedural 3D stairwells and single connected walkable component per floor.
- `src/level.c` and `src/level.h` — all `Stairwell` 3D structs, queries, sampling, and the shared `level_wall_solid_spans` / `level_wall_solid_spans_ex` doorway-splitting helpers.
- `src/nav.h` and `src/nav.c` — nav grid building, `level_wall_solid_spans_ex` doorway pass-through, and cross-floor stairwell routing.
- All 3D navigation & routing in `src/editor.c` — `RouteEndpoint3D`, `resolve_endpoint_3d`, `plan_unified_route_3d_raw`, `build_waypoint_path`, `smooth_route_3d`, `update_player_step`, `sync_player_floor_owner`, `announce_stair_milestone`, `current_view_z`, `crossfade_alphas`, `player_z`, `player_sw_ref`, `player_sw_s`, `draw_player_path`, `draw_waypoints`, `draw_stairwell`, `stair_treads`, `draw_door_bar`, `draw_labels_level`, and the `INK_REPRO_CROSS` / `INK_TRACE_PLAYER` test harness.
- All stairwell, `level_wall_solid_spans`, and full 3-floor RPD global reachability tests in `tests/test_level.c` (`test_stairwells`, `test_stairwell_network`).

---

## Step-by-Step Implementation Plan

### 1. Remove 3D Visual Renderer & 3D View Mode

#### Delete files
- `src/render3d.h`
- `src/render3d.c`
- `src/view3d.h`
- `src/view3d.c`

#### Update `fibs.ts`
- In target `ink-core`, remove `'view3d.c'` from `t.addSources(...)` (keep `['geom.c', 'level.c', 'nav.c']`).
- In target `editor`, remove `'render3d.c'` from `t.addSources(...)` (keep `['main.c', 'editor.c']`).

#### Update `src/main.c`
- In `init`: remove `pass_action.depth.load_action` and `pass_action.depth.clear_value` (keep `pass_action.colors[0].clear_value = (sg_color){ 0.016f, 0.016f, 0.016f, 1.0f }`).
- In `frame`: remove `if (editor) editor_render_3d(editor);` and `if (editor) editor_draw_3d(editor);`. The render pass is simply:
  ```c
  if (editor) editor_frame(editor);
  simgui_flush();
  sg_begin_pass(&(sg_pass){ .action = pass_action, .swapchain = sglue_swapchain() });
  simgui_draw();
  sg_end_pass();
  sg_commit();
  ```

#### Update `src/editor.h`
- Remove the `editor_render_3d` and `editor_draw_3d` declarations.

#### Clean up `src/level.h`
- Deduplicate the triplicate declarations of `level_wall_solid_spans` and `level_wall_solid_spans_ex` (around lines 470–498) down to one clean declaration pair.

---

### 2. Strip 3D View / GPU Scaffolding & Restore Classic 2D Renderer in `src/editor.c`

#### A. Remove 3D View & GPU Renderer Code
- Remove `#include "render3d.h"`, `#include "view3d.h"`, and the `EDITOR_UNUSED` macro.
- Remove from `struct Editor`:
  - `view_3d`, `cam3d`, `view3d_orbit_active`, `view3d_pan_active`, `view3d_pan_vertical`, `view3d_button`, `view3d_click_double`, `view3d_press_screen`, `view3d_dragged`, `view3d_floor_alpha`, `view3d_floor_hidden[FLOOR_MAX]`, `hover3d_valid`, `hover3d_ep`
  - `door_open[FLOOR_MAX][LEVEL_MAX_DOORS]` and `wall_height_frac`
- Remove forward declarations & definitions of:
  - `init_view3d_camera`, `fit_camera_3d`, `recenter_camera_3d`, `update_camera_3d`, `update_doors`, `set_view_3d`
  - `floor_hidden_3d`, `project3d`, `line3d`, `poly3d_add`, `draw_polys3d`, `collect_route_3d`, `draw_route_segment3d`, `draw_route_3d`, `draw_route_floor_3d`, `draw_route_band_3d`, `draw_floor_3d`, `draw_stairwells_3d`, `draw_waypoints_3d`, `pixels_per_world_3d`, `draw_player_3d`, `draw_hover_3d`, `pick_point_3d`, `handle_canvas_input_3d`, `draw_view3d_hud`, `draw_canvas_3d`, `draw_stairwell_selection_2d`
  - `editor_render_3d`, `editor_draw_3d`
- Remove the orphaned `typedef struct { float a, b; } DoorSpan;` (around line 4844).
- Clean up all remaining `view_3d` / `cam3d` / `render3d` / `door_open` references in:
  - `editor_create` (remove `view3d_init`, `view_3d`, `view3d_floor_alpha`, `wall_height_frac`, `view3d_floor_hidden`, `INK_START_3D`)
  - `editor_destroy` (remove `render3d_shutdown()`)
  - `editor_frame` (remove `if (e->view_3d && !e->cam3d.initialized)`, `update_camera_3d`, `update_doors`)
  - `new_level` and `open_level` (remove `view3d_floor_hidden` and `cam3d.initialized` resets)
  - `handle_play_click` / `update_player_preview` (remove `if (e->view_3d)` branches)
  - `draw_floor_selector` (restore pure 2D checks: `check_hover` only when `!e->play_mode`, `crossfading` without `!e->view_3d`, skip checkbox in play mode, `checked = e->onion_floor == i`)
  - `draw_menu` (remove `View -> 3D View`)
  - Right sidebar Controls & `draw_help_modal` (remove `V 2D/3D`, `R reset 3D angle`, `[ ] spacing`, and the `3D View` help section)
  - `handle_shortcuts` (remove `V`, `R`, `[`, `]`, and all `if (e->view_3d)` branches on `F`, `C`, `1..7`, `UpArrow`, `DownArrow`)

#### B. Restore Classic 2D `ImDrawList` Drawing Passes
Note that `stair_treads`, `stairwell_flight_style`, `draw_dir_chevron`, `draw_stairwell`, `draw_door_bar`, `draw_spans`, `draw_door_ghost`, `draw_labels_level`, `draw_labels`, `draw_image_onion`, `draw_player_path`, and `draw_waypoints` are **already present** in `src/editor.c`. Restore the missing 2D floor/geometry/player functions:

1. **`draw_stairs_level` & `draw_stairs`** (legacy 2D stairs):
   ```c
   static void draw_stairs_level(const Editor* e, const Level* level,
                                 float alpha_scale) {
       ImDrawList* dl = igGetWindowDrawList();
       for (int i = 0; i < level->stairs_count; i++) {
           const Stairs* s = &level->stairs[i];
           stair_treads(e, dl, level_stairs_rect(s), s->dir, s->steps,
                        s->bottom, s->fade, s->min_alpha * alpha_scale,
                        s->max_alpha * alpha_scale, STAIR_COL);
       }
   }

   static void draw_stairs(const Editor* e) {
       draw_stairs_level(e, &e->level, 1.0f);
   }
   ```

2. **`draw_stairwells_for_floor`**:
   ```c
   static void draw_stairwells_for_floor(const Editor* e, int floor,
                                         float alpha_scale, bool selected_ok) {
       for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
           const Level* lv = level_for_floor_const(e, f);
           if (!lv) continue;
           for (int i = 0; i < lv->stairwell_count; i++) {
               const Stairwell* sw = &lv->stairwells[i];
               if (!stairwell_visible_on(sw, floor)) continue;
               int ref = sw_ref(f, i);
               bool selected =
                   selected_ok && sel_has(&e->selection, SEL_STAIRWELL, ref);
               bool guides = e->play_mode ? e->play_debug : true;
               draw_stairwell(e, sw, alpha_scale, selected, guides);
           }
       }
   }
   ```

3. **`draw_wall_segment`, `draw_walls_level`, & `draw_walls`** (using the shared `level_wall_solid_spans_ex` from `src/level.h` with `radius = 0.0f` and `include_hidden = true`, so both visible doors and hidden archways as well as collinear adjacent room walls are cleanly cut):
   ```c
   static void draw_wall_segment(const Editor* e, ImDrawList* dl,
                                 const Wall* wall, float t0, float t1,
                                 ImU32 col, float thickness) {
       if (t1 - t0 <= 0.00001f) return;
       Vec2 a = segment_point(wall->a, wall->b, t0);
       Vec2 b = segment_point(wall->a, wall->b, t1);
       ImDrawList_AddLineEx(dl, world_to_screen(e, a), world_to_screen(e, b),
                            col, thickness, 0);
   }

   static void draw_walls_level(const Editor* e, const Level* level,
                                float alpha_scale) {
       ImDrawList* dl = igGetWindowDrawList();
       float wall_px = 2.0f;
       bool nav_on = level == &e->level && !e->play_mode && e->show_nav_cells;
       unsigned rgb = nav_on ? WALL_NAV_COL : WALL_COL;
       unsigned alpha = (unsigned)(
           WALL_ALPHA * alpha_scale * (nav_on ? 2.0f : 1.0f) + 0.5f);
       ImU32 wall_col = col32a(rgb, alpha);
       for (int i = 0; i < level->wall_count; i++) {
           const Wall* w = &level->walls[i];
           float t0[LEVEL_MAX_DOORS + 1];
           float t1[LEVEL_MAX_DOORS + 1];
           int n = level_wall_solid_spans_ex(level, w->id, 0.0f, true, t0, t1,
                                             LEVEL_MAX_DOORS + 1);
           for (int k = 0; k < n; k++) {
               draw_wall_segment(e, dl, w, t0[k], t1[k], wall_col, wall_px);
           }
       }
   }

   static void draw_walls(const Editor* e) {
       draw_walls_level(e, &e->level, 1.0f);
   }
   ```

4. **`draw_doors_level` & `draw_doors`** (static bright white bars):
   ```c
   static void draw_doors_level(const Editor* e, const Level* level,
                                float alpha_scale) {
       ImDrawList* dl = igGetWindowDrawList();
       unsigned alpha = (unsigned)(255.0f * alpha_scale + 0.5f);
       for (int i = 0; i < level->door_count; i++) {
           const Door* d = &level->doors[i];
           if (d->hidden) continue;
           const Wall* w = level_wall_by_id_const(level, d->wall);
           if (!w) continue;
           Vec2 a, b;
           level_door_span(level, d, &a, &b);
           draw_door_bar(dl, e, w, a, b, col32a(DOOR_WHITE_COL, alpha), 0.0f);
       }
   }

   static void draw_doors(const Editor* e) {
       draw_doors_level(e, &e->level, 1.0f);
   }
   ```

5. **`draw_onion_skin`**:
   ```c
   static void draw_onion_skin(const Editor* e) {
       if (e->play_mode || e->floor_count <= 1) return;
       if (e->onion_floor < 0 || e->onion_floor >= e->floor_count ||
           e->onion_floor == e->floor_index) {
           return;
       }
       const Level* skin = &e->floor_levels[e->onion_floor];
       if (!e->floor_loaded[e->onion_floor]) return;
       float a = clampf(e->onion_alpha, 0.0f, 1.0f);
       if (a <= 0.0f) return;
       draw_stairs_level(e, skin, a);
       draw_walls_level(e, skin, a);
       draw_doors_level(e, skin, a);
       draw_labels_level(e, skin, a);
   }
   ```

6. **`draw_play_floors_crossfade`** (with clean stacked-stairwell priority on 2F):
   - Compute `view_z = current_view_z(e)`, `f_lo`, `f_hi`, `frac` identically to `b95a65e`.
   - If `frac <= 0.001f`, draw `f_lo` (stairs, walls, doors, labels) at `1.0f`.
   - Otherwise draw `f_lo` at `1.0f - frac` and `f_hi` at `frac`.
   - For stairwells:
     - Locate the active stairwell (`const Stairwell* active_sw`) when `crossfading && e->player_sw_ref >= 0`.
     - Pass 1: draw every non-active spanning stairwell. Compute `alpha = clampf(1.0f - dist, 0.0f, 1.0f)` where `dist` is distance from `view_z` to `[sw->low_floor, sw->high_floor]`. If `active_sw` is present and `rect_overlaps(stairwell_bounds(sw), stairwell_bounds(active_sw))` (e.g., stacked East or West stairwells on 2F), multiply `alpha *= 0.45f` so the inactive stacked flight does not visually clash with the active flight.
     - Pass 2: if `active_sw` is present, draw it last at `alpha = 1.0f` so the stairwell under the player always sits crisply on top.

7. **`draw_player`** (classic rotated sprite quad):
   ```c
   static void draw_player(const Editor* e) {
       if (!e->player_texture) return;
       const Level* owner =
           e->player_floor >= 0 ? level_for_floor_const(e, e->player_floor) : NULL;
       if (!owner || !owner->player_present) return;
       if (fabsf(e->player_z - current_view_z(e)) >= 0.99f) return;
       ImDrawList* dl = igGetWindowDrawList();
       Vec2 pos = owner->player_pos;
       float heading = owner->player_heading;
       Vec2 fwd = v2(sinf(heading), -cosf(heading));
       Vec2 right = v2(cosf(heading), sinf(heading));
       float half = PLAYER_SPRITE_WORLD * ZOOM_MAX * 0.5f;
       ImVec2 c = world_to_screen(e, pos);
       ImVec2 sf = { fwd.x, fwd.y };
       ImVec2 sr = { right.x, right.y };
       ImVec2 p[4] = {
           { c.x + sf.x * half - sr.x * half, c.y + sf.y * half - sr.y * half },
           { c.x + sf.x * half + sr.x * half, c.y + sf.y * half + sr.y * half },
           { c.x - sf.x * half + sr.x * half, c.y - sf.y * half + sr.y * half },
           { c.x - sf.x * half - sr.x * half, c.y - sf.y * half - sr.y * half },
       };
       ImTextureRef tex = { 0 };
       tex._TexID = e->player_texture;
       ImDrawList_AddImageQuadEx(dl, tex, p[0], p[1], p[2], p[3],
                                 (ImVec2){ 0, 0 }, (ImVec2){ 1, 0 },
                                 (ImVec2){ 1, 1 }, (ImVec2){ 0, 1 },
                                 IM_COL32_WHITE);
   }
   ```

8. **`draw_canvas`** — restore the pure-2D paint order:
   - Remove `over_hud` / `draw_view3d_hud` / `if (e->view_3d)` branches.
   - Fill canvas with `ImDrawList_AddRectFilledEx(dl, v2_to_im(e->canvas.min), v2_to_im(e->canvas.max), col32(CANVAS_BG), 0.0f, 0)`.
   - Draw order:
     1. `draw_grid(e)`
     2. `draw_image_onion(e)`
     3. `draw_onion_skin(e)`
     4. `draw_nav_cells(e)`, `draw_nav_hover(e)`, `draw_shape_preview(e)`
     5. If `e->play_mode`: `draw_play_floors_crossfade(e)`; else: `draw_stairs(e)`, `draw_walls(e)`, `draw_doors(e)`, `draw_stairwells_for_floor(e, e->floor_index, 1.0f, true)`
     6. `draw_spans(e)`, `draw_vertex_handles(e)`
     7. `if (e->tool == TOOL_DOOR && e->cursor_valid && !gesture_active(e)) draw_door_ghost(e);`
     8. `if (!e->play_mode) draw_labels(e);`
     9. `draw_player_path(e)`, `draw_waypoints(e)`, `draw_player(e)`, `draw_snap_indicator(e)`
     10. `if (have_pointer && e->gesture.kind == GESTURE_CHAIN) draw_chain_preview(e, mouse);`
     11. `draw_selection(e)`, `draw_marquee(e)`, `draw_floor_selector(e, mouse, have_pointer)`, `draw_status_strip(e)`, FPS counter.

---

### 3. Recolor Classic Directional Arrow Player to Dracula Purple (`#bd93f9`)

`assets/player.svg` is currently a gold-tinted beveled chevron (`#fff0ae` → `#a97824`), so vertex-tinting it purple would produce muddy colors. Recolor the SVG directly and regenerate the PNG and C header:

#### Update `assets/player.svg`
Keep the exact 96×96 chevron geometry, drop shadow, bevel, and highlight, changing the palette to Dracula purple:
```xml
<svg xmlns="http://www.w3.org/2000/svg" width="96" height="96" viewBox="0 0 96 96">
  <defs>
    <linearGradient id="purple" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#e4d1ff"/>
      <stop offset="0.32" stop-color="#bd93f9"/>
      <stop offset="0.72" stop-color="#9a6af0"/>
      <stop offset="1" stop-color="#6c3ec7"/>
    </linearGradient>
    <linearGradient id="shine" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#f5eeff" stop-opacity="0.75"/>
      <stop offset="1" stop-color="#f5eeff" stop-opacity="0"/>
    </linearGradient>
  </defs>
  <path d="M48 14 L88 58 L76 68 L48 46 L20 68 L8 58 Z"
        fill="#0e0718" opacity="0.55" transform="translate(2.5,3.5)"/>
  <path d="M48 14 L88 58 L76 68 L48 46 L20 68 L8 58 Z"
        fill="url(#purple)" stroke="#221238" stroke-width="3.2"
        stroke-linejoin="round" stroke-linecap="round"/>
  <path d="M48 20 L79 55 L73 59 L48 42 L23 59 L17 55 Z"
        fill="url(#shine)" opacity="0.55"/>
  <path d="M48 27 L69 51" stroke="#f5eeff" stroke-width="1.4"
        stroke-linecap="round" opacity="0.55"/>
</svg>
```

#### Regenerate `assets/player.png` and `src/player_sprite.h`
```bash
magick -background none -density 384 assets/player.svg -resize 96x96 assets/player.png
python3 tools/gen_player_sprite.py
```

---

### 4. Tests & Documentation

#### Update `tests/test_level.c`
- Remove `#include "view3d.h"`, `test_view3d(void)`, and its invocation in `main()`.
- Keep every `level_wall_solid_spans` / `level_wall_solid_spans_ex` test, every `test_stairwells()` test, and the entire `test_stairwell_network()` full-RPD 1F–3F global reachability test intact.

#### Update `README.md`
- Replace the `3D View` feature bullet and `INK_START_3D=1` smoke-test note with a description of the classic 2D architectural renderer backed by the 3D stairwell navigation engine, Dracula purple directional arrow player, static white doors, and full 10-stairwell RPD 1F–3F map.
- Remove `src/view3d.c`, `view3d.h` and `src/render3d.c`, `render3d.h` from the source layout table.

#### Update `docs/editor-ui-spec.md`
- Update the 3D View section to reflect that the canvas renders purely in classic 2D (`ImDrawList`) while 3D stairwell geometry and continuous `player_z` elevation drive cross-floor navigation, routing, and smooth floor cross-fading behind the scenes.

---

## Verification Checklist

1. **Clean zero-warning builds:**
   - `./fibs build --rebuild` (or direct `cc`/`c++` build with `-Wall -Wextra -Wno-unused-parameter`) succeeds for both `test_level` and `editor` with **0 warnings and 0 errors**.
   - Confirm zero remaining references to `render3d`, `view3d`, `view_3d`, `door_open`, or `INK_START_3D` in `src/`, `tests/`, and `fibs.ts`.
2. **Core & RPD navigation unit tests:**
   - Run `test_level` and confirm `ALL CORE TESTS PASSED` (including `level_wall_solid_spans` and all 10 RPD stairwells reaching every walkable cell across 1F–3F).
3. **Smooth 3D stairwell walk suite:**
   - Run `./tools/verify_stair_smooth.sh` and confirm all 8 cases pass (`forward`, `reverse`, `interactive_forward`, `landing_stop`, `mid_flight_stop`, `landing_up`, `landing_down`, `upper_landing_down`) with zero 2D jumps, zero `z` jumps, zero heading snaps, and exact milestone statuses.
   - Run an additional multi-floor walk across the full RPD (e.g. 1F West Hallway → 3F Clock Tower / East Storage) to verify smooth traversal across the newer stairwells as well.
4. **Classic 2D visual & editor checks:**
   - Run `./tools/verify.sh` (or verify the empty-look assertions: `#040404` unfilled room interiors, faint wall luminance in `0.05..0.45`, bright white static doors `>= 0.85`).
   - Capture Xvfb screenshots in 2D Edit mode (1F, 2F, 3F) and 2D Play mode (on-floor + mid-stair `1.5F` / `2.5F` cross-fade) and verify:
     - Classic black `#040404` empty-blueprint look with faint architectural lines and bright white static doors
     - Crisp Dracula purple (`#bd93f9`) directional arrow player
     - Smooth 50/50 floor cross-fade with `1.5F`/`2.5F` pill and non-clashing stacked stairwells on 2F.
