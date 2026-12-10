# Full 3D RPD World, Dracula Purple Human Capsule, Orthographic 2D View & Complete 1F–3F Map — Implementation Plan

## Goal Description

Upgrade the Ink Ribbon Level Editor from flat 2D/projected wireframe plans into a unified **hardware-accelerated 3D architectural world** with a complete, fully navigable **Resident Evil 2 Remake Police Station (1F–3F, Claire A)** layout:

1. **Human-Scale Dracula Purple Capsule Player (`#bd93f9`):** Replace the flat 2D arrow sprite with a lit 3D Dracula purple capsule scaled accurately relative to the staircases and doorways, with a subtle forward heading indicator.
2. **Full 3D Floors (Corridors, Rooms, Doors & Stairs):** Extrude all walls into solid 3D corridors and rooms with real doorway cutouts, lintels, solid floor decks (with open atriums like Main Hall 2F/3F and Library 3F), and solid 3D stepped staircases + landings rendered via a real hardware Z-buffered `sokol_gfx` 3D pipeline.
3. **Walkable White Doors:** Render crisp white 3D doors inside every doorway cutout that smoothly swing open as the player capsule approaches and walks through them.
4. **Unified 2D Orthographic View:** Replace the separate 2D canvas geometry renderer with a top-down **orthographic camera projection** of the exact same 3D scene, preserving pixel-exact alignment with all 2D editing overlays, handles, grid, labels, and Play-mode floor cross-fading.
5. **Complete RPD 1F–3F Map (`mapgenie.io` Claire A):** Complete all missing walls, rooms, doors, room labels, and procedural 3D stairwells across `levels/re2-library-1f.lvl`, `levels/re2-library-2f.lvl`, and `levels/re2-library.lvl` so every room across all 3 floors is reachable by walking through doors and stairwells.

---

## Architecture Overview

### Why Hardware Z-Buffered `sokol_gfx` 3D (Instead of `ImDrawList` Painter's Sort)

With flat floor planes, bottom-to-top painter's sorting in `ImDrawList` was sufficient. Once every floor has **~150 extruded 3D corridor/room walls, ~20–30 doorway cutouts + swinging white doors, multi-flight staircases, and a 3D capsule walking through doorways**, centroid depth sorting fails whenever long corridor walls cross short perpendicular room walls or a doorway jamb.

`src/main.c` already initializes `sokol_gfx` (`SOKOL_GLCORE`) and renders `simgui_draw()` inside a single swapchain pass. Adding a compact, self-contained `src/render3d.h` / `src/render3d.c` module (~450 lines of C11) gives us:
- **Exact hardware Z-buffering** (`SG_COMPAREFUNC_LESS_EQUAL`) for corridors, rooms, doorway cutouts, swinging white doors, 3D stepped stairs, and the purple human capsule.
- **Zero new external dependencies** — uses the vendored `sokol_gfx.h` GLSL 410 / 330 Core shader API (already proven under Xvfb/Mesa in `sokol_imgui.h`).
- **One unified 3D scene for BOTH views:**
  - **3D View (`e->view_3d == true`):** Perspective `mat4 mvp` built from `e->cam3d` (`yaw`, `pitch`, `distance`, `fov_y`).
  - **2D View (`e->view_3d == false`):** Top-down **orthographic `mat4 mvp`** built from `e->camera` (`center`, `zoom`, canvas size), matching `world_to_screen` / `screen_to_world` to sub-pixel precision so all existing 2D tools, handles, snap dots, labels, and HUD continue working seamlessly in the `simgui_draw()` overlay pass right on top!

```mermaid
flowchart TD
    A["Level Data (1F, 2F, 3F)\nWalls, Doors, Stairwells,\nNavGrid Floor Masks, Player, Routes"] --> B["render3d.c\nMesh Builder + sokol_gfx Pass"]
    B --> C{"View Mode (V key)"}
    C -- "3D View" --> D["Perspective mat4 MVP\n(Camera3D orbit/pan/zoom)"]
    C -- "2D View" --> E["Top-Down Orthographic mat4 MVP\n(exact match to 2D Camera)"]
    D --> F["sg_begin_pass (Clear Color + Depth)\n-> editor_render_3d() inside canvas viewport\n-> simgui_draw() overlays/UI/handles\n-> sg_end_pass()"]
    E --> F
```

---

## Component 1 — Pure Geometry & Matrix Math (`src/geom.h`, `src/geom.c`, `src/view3d.h`, `src/view3d.c`, `src/level.h`, `src/level.c`)

### 1.1 Wall-to-Door Solid Span Helper (`src/level.h`, `src/level.c`, `src/nav.c`)
Expose the wall splitting helper currently private to `src/nav.c` (`wall_solid_spans`) as a shared `level.h` function so `nav.c` and `render3d.c` carve doorway openings identically:
```c
/* Splits wall `wall_id` around any non-hidden hosted doors, writing solid
   [t0[i], t1[i]] intervals in [0, 1]. Returns the span count. */
int level_wall_solid_spans(const Level* level, WallId wall_id,
                           float* t0, float* t1, int max);
```
Update `src/nav.c` to call `level_wall_solid_spans` (removing the duplicate private copy).

### 1.2 Matrix Helpers for Perspective & Orthographic Cameras (`src/view3d.h`, `src/view3d.c`)
Add a compact column-major 4×4 matrix type (`typedef struct { float m[16]; } Mat4;`) and two pure-C projection builders to `src/view3d.h` / `src/view3d.c` (unit-tested in `tests/test_level.c`):

1. **`view3d_perspective_mvp(const Camera3D* cam, Rect canvas, float near_z, float far_z, Mat4* out)`**
   - Uses the exact same left-handed `(X=East, Y=South, Z=Up)` orthonormal basis (`eye`, `right`, `up`, `forward`) already verified in `view3d_basis`, mapping:
     - `ndc_x = (cam_x / cam_z) * (2 * focal / canvas_w)` (`+X` right)
     - `ndc_y = (cam_y / cam_z) * (2 * focal / canvas_h)` (`+Y` up in OpenGL NDC)
     - `ndc_z = (A * cam_z + B) / cam_z` mapped to `[-1, +1]` (OpenGL clip space, `near_z = 2.0f`, `far_z = 4000.0f`).
   - **Important:** `view3d_project_point` and `view3d_perspective_mvp` MUST agree to `< 0.5px` so ImGui labels, hover reticles, and 3D picking align pixel-for-pixel with the GPU-rendered 3D meshes!

2. **`view3d_ortho_2d_mvp(Vec2 cam_center, float cam_zoom, Rect canvas, float z_min_world, float z_max_world, Mat4* out)`**
   - Maps world `(x, y, z_world)` directly into OpenGL NDC matching the existing 2D `world_to_screen`:
     - `half_w = (canvas_w * 0.5f) / cam_zoom`
     - `half_h = (canvas_h * 0.5f) / cam_zoom`
     - `ndc_x = (x - cam_center.x) / half_w` (`+X` = East = right)
     - `ndc_y = -(y - cam_center.y) / half_h` (`+Y` = South = down on screen, because OpenGL NDC `+Y` is top!)
     - `ndc_z = 1.0f - 2.0f * (z_world - z_min_world) / (z_max_world - z_min_world)` so higher `z_world` maps to smaller depth (`-1` = nearest to camera, `+1` = farthest)!
   - **Verification invariant:** For any world point `(x, y, z)`, transforming `(x, y, z * spacing, 1)` by `view3d_ortho_2d_mvp` and converting NDC `(ndc_x, ndc_y)` to canvas pixels MUST equal `world_to_screen(e, v2(x, y))` within `1e-3` pixels!

3. **`Vec3` transform helper for unit testing:**
   - `bool view3d_mvp_project(const Mat4* mvp, Vec3 p_world, Rect canvas, Vec2* out_screen, float* out_ndc_z);`

---

## Component 2 — Human-Scale Dimensions & Dracula Purple Capsule

### 2.1 Scale Relative to Stairs & Doorways
Measured against the RPD stairwells (`16`–`24` world units wide, `13` steps per half-story = `26` steps per full story) and doorways (`10`–`16` world units wide):

| Metric | Value | Physical Equivalence |
|---|---|---|
| **Default Story Height (`floor_spacing`)** | `48.0f` world units (slider `28..120`, default `48.0f`) | `~4.0 m` civic building story (`~12` units/m) |
| **Wall Height (`wall_height_frac`)** | `0.78f` of story height (`~37.4` units; slider `0.25..1.00`) | Cutaway architectural wall so rooms/corridors read clearly in 3D orbit while enclosing doorways |
| **Wall Thickness** | `1.8f` world units | Crisp solid architectural walls in both 3D and top-down ortho 2D |
| **Doorway Height (`DOOR_HEIGHT_FLOORS`)** | `0.54f` of story height (`~25.9` units at spacing `48`) | `~2.15 m` tall doorway — human capsule walks cleanly underneath the lintel! |
| **Human Capsule Radius (`PLAYER_CAPSULE_RADIUS`)** | `2.8f` world units (`diameter = 5.6` units) | `~0.47 m` shoulder width (~1/3 of a `16`-unit stair flight; fits cleanly through `10`-unit doorways) |
| **Human Capsule Total Height (`PLAYER_CAPSULE_HEIGHT`)** | `0.40f` of story height (`~19.2` units at spacing `48`, clamped to `[14.0f, 24.0f]` world units so changing spacing doesn't stretch the human!) | `~1.75 m` human (`~10.4` stair risers tall; height:diameter ≈ `3.4 : 1`) |
| **Floor Slab Thickness** | `1.6f` world units (extending downward from `z_floor`) | Solid floor deck beneath rooms/corridors without raising foot height |

> **Important scale detail:** Keep the capsule's physical proportions fixed in world units (`radius = 2.8f`, `height = 19.2f` — or gently scaled if `floor_spacing < 36.0f`) so adjusting `floor_spacing` explodes/compacts the building floors without stretching the human into a noodle!

### 2.2 Dracula Purple Capsule Mesh (`#bd93f9`)
- **Color:** Dracula purple `#bd93f9` (`r = 0.741f, g = 0.576f, b = 0.976f`).
- **Geometry:** Centered at `(player_pos.x, player_pos.y)` with bottom tangent at `z_world = player_z * floor_spacing`:
  - Bottom hemisphere (`z_world + r` down to `z_world`, `16` radial segments × `5` latitude rings).
  - Cylinder torso (`z_world + r` up to `z_world + H - r`, `16` radial segments).
  - Top hemisphere (`z_world + H - r` up to `z_world + H`, `16` radial segments × `5` latitude rings).
  - **Facing indicator:** Small crisp Dracula-foreground (`#f8f8f2`) visor/chevron nub protruding slightly (`+0.6` units) on the front upper hemisphere along `fwd = (sin(heading), -cos(heading))` — makes the player's facing direction immediately readable in **both** 3D perspective view and top-down orthographic 2D view!
- **Remove legacy flat player sprite draw:** Retire `draw_player` sprite quad rendering in favor of the 3D purple capsule in both 2D orthographic and 3D perspective views (keep a subtle translucent ground ring / X-ray halo in `ImDrawList` if the capsule is behind an upper floor in 3D view).

---

## Component 3 — Hardware Z-Buffered 3D Renderer (`src/render3d.h`, `src/render3d.c`, `src/main.c`)

#### [NEW] `src/render3d.h` & `src/render3d.c`
Self-contained `sokol_gfx` 3D renderer (~400–500 lines, C11, zero external shader tools).

### 3.1 Vertex Format & Inline GLSL 410 Shader (`SOKOL_GLCORE`)
- **Vertex struct (`Vert3D`, 28 bytes):**
  ```c
  typedef struct {
      float x, y, z;     /* world coordinates (z already scaled by floor_spacing) */
      float nx, ny, nz;  /* outward surface normal */
      uint32_t col;      /* ABGR8 color + alpha */
  } Vert3D;
  ```
- **Inline GLSL 410 shader** (matching `vendor/sokol/util/sokol_imgui.h`'s `sg_shader_desc` API):
  - **Vertex shader:** transforms `vec4(pos, 1.0)` by `mat4 u_mvp`, passes `v_normal = normal` and `v_color = color`.
  - **Fragment shader:** clean architectural hemisphere + directional key/fill lighting so rooms, corridors, stair risers, treads, white doors, and the Dracula purple capsule pop clearly against the `#040404` dark canvas:
    ```glsl
    #version 410
    in vec3 v_normal;
    in vec4 v_color;
    out vec4 frag_color;
    void main() {
        vec3 n = normalize(v_normal);
        vec3 key_dir = normalize(vec3(0.45, -0.55, 0.70));
        vec3 fill_dir = normalize(vec3(-0.60, 0.40, 0.50));
        float key_l = max(dot(n, key_dir), 0.0) * 0.52;
        float fill_l = max(dot(n, fill_dir), 0.0) * 0.22;
        float hemi = (n.z * 0.5 + 0.5) * 0.18 + 0.34;
        float lit = clamp(hemi + key_l + fill_l, 0.25, 1.15);
        frag_color = vec4(v_color.rgb * lit, v_color.a);
    }
    ```
  - **Uniform block 0 (`SG_SHADERSTAGE_VERTEX`):** `uniform vec4 u_mvp[4];` (or `SG_UNIFORMTYPE_MAT4` `u_mvp`, 64 bytes — verified against `sokol_gfx.h`).
- **Two Pipelines sharing the same shader & dynamic vertex buffer (`RENDER3D_MAX_VERTS = 196608`, `SG_USAGE_STREAM`):**
  1. **`pip_opaque`:** `depth = { .compare = SG_COMPAREFUNC_LESS_EQUAL, .write_enabled = true }`, `blend.enabled = false`, `cull_mode = SG_CULLMODE_NONE`.
  2. **`pip_alpha`:** `depth = { .compare = SG_COMPAREFUNC_LESS_EQUAL, .write_enabled = false }`, `blend = { .enabled = true, .src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA, .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA }`, `cull_mode = SG_CULLMODE_NONE`.

### 3.2 Building 3D Floors, Rooms, Corridors, Doors & Stairwells
1. **Walkable Floor Decks (with True Open Atriums!):**
   - **Critical detail:** On `1F` and `2F`, walls often form rooms across multiple open shapes (`closed == 0`), while `NavGrid` (`cached_floor_nav(e, floor)`) already knows the exact interior walkable mask (`nav->open[]`)!
   - Build the floor deck directly from `NavGrid`: run a simple **2D greedy maximal-rectangle merge** over the `nav->cols × nav->rows` boolean `open[]` grid (expands each unvisited open cell rightward then downward into maximal rectangles, taking `< 0.2 ms` and collapsing `~4,500` cells into `~120–250` crisp quads!).
   - Emit each merged rectangle as a thin 3D floor slab (`z_top = floor_z_w`, `z_bot = floor_z_w - 1.6f`) in dark architectural slate (`#1e2530` for active floor, `#161b23` for non-active floors).
   - **Bonus:** Non-walkable atriums (Main Hall 2F/3F center void, Library 3F center void) are **automatically open cutouts**, so you see straight down through the 2F/3F Main Hall atrium onto the 1F floor and grand stairs!
   - Also render a subtle outer plinth outline / grid on `z = 0` when `e->show_grid` is enabled.

2. **3D Extruded Corridor & Room Walls (with Real Doorway Cutouts & Lintels):**
   - For every `Wall` in `lv->walls`:
     - **Detail walls (`w->detail == true`, e.g., Main Hall railings/balustrades):** Extrude as low waist-high railings (`height = 0.22f * floor_spacing`, thinner `0.9f`, lighter grey `#6e7784`) so balconies look architectural while staying clearly walkable/non-blocking!
     - **Solid walls (`w->detail == false`):**
       - Split using `level_wall_solid_spans(lv, w->id, t0, t1, 16)`.
       - Extrude each solid span `[t0[k], t1[k]]` from `floor_z_w` to `floor_z_w + wall_h` as a 3D box of thickness `WALL_THICKNESS_3D = 1.8f` (5 visible faces: front, back, left cap, right cap, top cap — slightly brighter top cap `#9aa3af` so walls stay razor-sharp in top-down orthographic 2D view, shaded cool-grey sides `#5c6673`!).
       - For every non-hidden `Door` hosted on `w`: extrude the **door lintel header** across the door span `[a, b]` from `floor_z_w + door_h` (`0.54f * spacing`) up to `floor_z_w + wall_h` (`wall_h > door_h`), plus crisp side jamb accents!

3. **Walkable White 3D Doors (`#f2f2f2`) That Swing Open for the Player:**
   - Track smooth per-door open angle `float door_open[FLOOR_MAX][LEVEL_MAX_DOORS]` (`0.0f` = closed, `1.0f` = swung `90°` open) updated in `editor_frame(e)` each frame:
     - Target `want = 1.0f` when in Play mode and player is on the same floor (`|player_z - floor| <= 0.45f`) AND within `DOOR_OPEN_DIST = 18.0f` world units of `level_door_center(lv, d)` (or along the active route within `12` units ahead of the player); otherwise `want = 0.0f`.
     - Smoothly interpolate: `door_open += (want - door_open) * (1 - expf(-12.0f * dt))`.
   - Render each white door (`#f2f2f2`) as a crisp 3D panel of width `door_width - 0.6f`, thickness `1.6f`, height `door_h = 0.54f * floor_spacing`, pivoted around its hinge endpoint `a` by `angle = door_open * (M_PI * 0.48f)`!
   - When closed (`open == 0`), it fills the doorway as a bright white architectural door (matching the iconic white doors in 2D orthographic view!). As the Dracula purple capsule approaches, the white door swings smoothly open and the player walks straight through it!

4. **Solid 3D Staircases & Intermediate Landings:**
   - Render every `Stairwell` flight as true solid 3D stepped geometry (tread top quad, front riser quad, left & right solid triangular/stepped stringer cheeks, plus 3D rectangular sloped handrails along both edges!).
   - Render every `StairwellLanding` (`1.5F`, `2.5F`) as a solid 3D slab with thickness `2.0f` and warm amber trim (`#ffb86c`).
   - In 2D orthographic view, looking straight down onto these 3D stepped stairs + white top caps naturally renders crisp architectural stair treads, side rails, and landings — unifying the 2D and 3D aesthetics!

5. **3D Route Ribbons (Optional GPU or `ImDrawList` Overlay):**
   - Keep glowing route lines, numbered waypoint pins, hover reticles, floor badges (`1F`/`2F`/`3F`), landing badges (`1.5F`/`2.5F`), room labels, and 2D edit handles in `ImDrawList` drawn right after `editor_render_3d` (projected via the exact same `View3DBasis` / `world_to_screen`), OR emit a 3D ribbon strip along the route in `render3d.c` so the route is properly occluded behind solid 3D walls while also having a subtle X-ray `ImDrawList` trace!
   - **Recommended hybrid:**
     - Draw the **main 3D route** as a raised, bright 3D ribbon mesh (`width = 2.0f`, lifted `+1.2` units above floor/stair treads) inside `render3d.c` (depth-tested so the route visibly enters doorways, passes behind walls, and climbs step-by-step up the 3D stairs!).
     - Keep a faint X-ray polyline (`alpha = 55/255`) + numbered waypoint badges + room labels + hover reticle in `ImDrawList` on top so multi-floor routes remain readable even through upper floors!

### 3.3 `src/main.c` & `src/editor.h` Integration
- Add `void editor_render_3d(Editor* editor);` to `src/editor.h` (and `void editor_shutdown_gpu(Editor* editor)` called inside `editor_destroy`).
- In `src/main.c`:
  - Clear both color (`CANVAS_BG = 0x040404`) and depth (`1.0f`) in `pass_action`:
    ```c
    pass_action.colors[0].load_action = SG_LOADACTION_CLEAR;
    pass_action.colors[0].clear_value = (sg_color){ 0.016f, 0.016f, 0.016f, 1.0f };
    pass_action.depth.load_action = SG_LOADACTION_CLEAR;
    pass_action.depth.clear_value = 1.0f;
    ```
  - In `frame()`:
    ```c
    sg_begin_pass(&(sg_pass){ .action = pass_action, .swapchain = sglue_swapchain() });
    if (editor) editor_render_3d(editor);
    simgui_draw();
    sg_end_pass();
    ```
- In `src/editor.c` (`draw_canvas`):
  - **Do NOT paint an opaque `CANVAS_BG` rect** over `e->canvas` via `ImDrawList` (let the `sokol_gfx` 3D scene show through!).
  - Inside `editor_render_3d`, set `sg_apply_viewportf` and `sg_apply_scissor_rectf` to `(e->canvas.min.x * dpi, e->canvas.min.y * dpi, canvas_w * dpi, canvas_h * dpi, true)` so 3D rendering stays strictly clipped inside the canvas!
  - **2D Orthographic Mode (`!e->view_3d`):**
    - `editor_render_3d` renders with `view3d_ortho_2d_mvp(e->camera.center, e->camera.zoom, e->canvas, ...)`:
      - In **Edit mode:** renders active floor `e->floor_index` (opaque) + checked `onion_floor` (alpha pass at `e->onion_alpha`) + stairwells touching `e->floor_index` + the 3D purple capsule if on `e->floor_index`.
      - In **Play mode:** renders `f_lo` at `1 - frac` and `f_hi` at `frac` (cross-fading via `pip_alpha` when `0 < frac < 1`, or opaque single floor when `frac <= 0.001`) + active stairwell + 3D purple capsule + 3D route!
    - `draw_canvas` keeps drawing ONLY the 2D UI overlays on top via `ImDrawList`: grid (`draw_grid`), image onion skin (`draw_image_onion`), edit nav cells (`draw_nav_cells`), hover indicator, selection handles, wall spans, vertex handles, door ghost, marquee, chain/rect/stair previews, room labels, waypoints, route X-ray/glow, floor tabs, `2D | 3D` pill, status bar, and FPS! (Remove duplicate 2D `draw_walls`, `draw_doors`, `draw_stairs`, `draw_stairwell` geometry passes in 2D mode — or keep only selection handles/guides/chevrons/labels in `ImDrawList` on top of the orthographic 3D scene!)
  - **3D Perspective Mode (`e->view_3d`):**
    - `editor_render_3d` renders all non-hidden floors (`1F`, `2F`, `3F`), extruded corridors/rooms, swinging white doors, all 3D stairwells, 3D route ribbon, and the Dracula purple human capsule with `view3d_perspective_mvp`!
    - Add a `Wall height` slider (`0.25..1.00`, default `0.78`) to the compact 3D HUD panel alongside `Spacing` (`28..120`, default `48`), `Plane opacity`, `Fit`, and `Reset` so the user can inspect full-height corridors or low cutaway walls at will!
    - `draw_canvas` keeps drawing only the lightweight 3D `ImDrawList` overlays on top (floor `1F`/`2F`/`3F` tags, landing `1.5F`/`2.5F` tags, stairwell pair badges when Edit/Debug, subtle route X-ray trace, numbered waypoint badges, 3D hover reticle, player X-ray ring if behind a wall/floor, and 3D HUD)!

---

## Component 4 — Complete RE2 Remake Police Station Map (1F–3F, Claire A)

Reference: `https://mapgenie.io/resident-evil-2-remake/maps/claire-a` (and the registered in-game reference maps already matched in `tools/gen_floor_maps.py` and `levels/re2-library*.lvl`).

### 4.1 Exact Audit of Gaps in the Current Level Files

Based on `nav_build` component analysis of the current `.lvl` files:
- **`1F` (`levels/re2-library-1f.lvl`):** Currently **6 disconnected components**, `0` labels, only `1` stairwell (`East 1F<->2F`), and `2` legacy 2D stairs (`Fire Escape`).
- **`2F` (`levels/re2-library-2f.lvl`):** Currently **14 disconnected components**, `0` labels, only `1` stairwell (`East 2F<->3F`), and `8` legacy 2D stairs.
- **`3F` (`levels/re2-library.lvl`):** Currently `1` connected component, `6` labels, `0` stairwells, and `4` legacy 2D stairs.

### 4.2 Floor-by-Floor Geometry, Door & Label Fixes (Simple Clean Orthogonal Geometry)

Preserve the existing world coordinate registration (so the **East Stairwell** stays at `(312, -152)..(344, -91.1)` and all existing `verify_stair_smooth.sh` coordinates remain valid!):

#### **Floor 1F (`levels/re2-library-1f.lvl`)**
1. **Connect Boiler Room & NE Courtyard (`comp 1` & `comp 2`):**
   - Add white door on the east wall of `Boiler Room` (`x ≈ 232, y ≈ -215`) opening into the `NE Courtyard` (`(236,-252)..(444,-156)`).
   - Ensure the `NE Courtyard` connects cleanly to the **Exterior NE Stairwell (`1F <-> 2F`)** at `(352,-168)..(416,-152)` (leading up to `2F Roof`) and add a courtyard access door on the south fence/corridor if needed so `1F` has direct loop access.
2. **Connect Interrogation / Observation / Press Corridor (`comp 4` -> `comp 3`):**
   - Add the missing white door at the south/east end of the Observation/Press hallway (`x ≈ 160..312`, connecting the Observation/Interrogation corridor into the main East Hallway & East Office corridor) so `Interrogation Room`, `Observation Room`, `Press Room`, and `Main Hall` East shutter all join the single `1F` walkable component!
   - Remove the 2 tiny stray wall slivers (`comp 5` at `(-196,-44)` and `comp 6` at `(-44,36)`).
3. **Verify West Wing (`Operations Room`, `Records Room`, `Safety Deposit Room`, `Dark Room`, `West Office`, `Reception`, `Entrance`, `Main Hall`):**
   - Ensure clean doorway access into every room (including `Dark Room` corridor opening straight onto the **West Stairwell 1F<->2F** low mouth around `x ≈ -152..-64, y ≈ -168..-132`!).
4. **Verify East Wing (`East Office`, `Watchman's Room`, `Bathroom`, `Break Room`, `Fire Escape`):**
   - Ensure `Break Room`, `Bathroom`, `Watchman's Room`, `East Office`, and `Fire Escape` all have white doors into the East Hallway.
   - Remove the 2 legacy 2D `stairs` in `Fire Escape` (`(368,72)..(408,88)` and `(408,88)..(432,112)`) and replace with the procedural 3D **Fire Escape L-Turn Stairwell (`1F <-> 2F`)**.
5. **Restore 1F Room Labels:**
   - Add clean labels for all major rooms: `Main Hall`, `Entrance`, `Reception`, `West Office`, `Records Room`, `Operations Room`, `Safety Deposit Room`, `Dark Room`, `Interrogation Room`, `Observation Room`, `Press Room`, `East Office`, `Bathroom`, `Watchman's Room`, `Break Room`, `Fire Escape`, `Boiler Room`.

#### **Floor 2F (`levels/re2-library-2f.lvl`)**
1. **Connect East Wing (`Waiting Room` -> `Art Room` -> `Fire Escape` -> `Chief's Office` -> `Private Collection Room` -> `East Stairwell` -> `Roof`):**
   - Add white door from `Waiting Room` east wall (`x ≈ 208`) into the `Art Room / East Corridor`.
   - Add white door from `East Corridor` (`comp 10`) into `Fire Escape` (`x ≈ 348`) and north into the `Chief's Office / East Stairwell` corridor (`comp 3`).
   - Add white door from the `East Stairwell` / `Chief's Office` landing east onto the **`2F Roof`** (`x ≈ 344, y ≈ -110`, matching MapGenie & `2f.png`).
   - Verify `Chief's Office` <-> `Private Collection Room` <-> `Main Hall 2F` / `Waiting Room` doors are open and passable.
2. **Clean Up Stray Furniture Micro-Pockets (`comp 2, 4, 5, 7, 8, 9, 11, 12, 13, 14`):**
   - Inside `Library`, convert the closed bookshelf rectangles (currently spawning 6 tiny unreachable nav islands) into simple `detail` walls (or remove interior furniture boxes to keep geometry simple and clean so the player walks freely through the Library to the Library stairs!).
   - Add white doors into Wesker's small room inside `S.T.A.R.S. Office` (`comp 11`) and into `Linen Room` (`comp 14`) so every room on 2F West Wing is accessible.
   - Close/fill the West Stairwell central shaft pillar (`comp 2`) cleanly as non-walkable stairwell structure rather than a stray room.
3. **Replace ALL 8 Legacy 2D `stairs` on `2F` with Procedural 3D Stairwells:**
   - Remove the 2 Main Hall 2D stairs (now `1F<->2F` 3D stairwells stored on `1F`).
   - Remove the 2 Fire Escape 2D stairs (now `1F<->2F` L-turn 3D stairwell stored on `1F`).
   - Remove the 1 Exterior Roof 2D stair (now `1F<->2F` straight 3D stairwell stored on `1F`).
   - Remove the 2 West Stairwell 2D stairs (now `2F<->3F` U-switchback 3D stairwell stored on `2F`).
   - Remove the 1 Library 2D stair (now `2F<->3F` L-turn 3D stairwell stored on `2F`).
4. **Restore 2F Room Labels:**
   - `Main Hall`, `Waiting Room`, `Art Room`, `Fire Escape`, `Private Collection Room`, `Chief's Office`, `Roof`, `Library`, `Lounge`, `S.T.A.R.S. Office`, `Armory`, `Shower Room`, `Linen Room`.

#### **Floor 3F (`levels/re2-library.lvl`)**
1. **Replace ALL 4 Legacy 2D `stairs` on `3F`:**
   - Remove the 2 West Stairwell 2D stairs and 2 Library L-turn 2D stairs (now served by the `2F<->3F` procedural 3D stairwells stored on `2F`).
2. **Verify Stairwell Alignment & Mouth Clearance:**
   - Ensure `3F West Storage / Library` hallway aligns cleanly with the `2F<->3F` **West Stairwell** high mouth.
   - Ensure `3F Library` upper catwalk aligns cleanly with the `2F<->3F` **Library Interior L-Turn Stairwell** high mouth (connecting cleanly to `Clock Tower` and `West Storage Room`).
   - Ensure `3F Balcony` aligns cleanly with the `2F<->3F` **Roof ↔ Balcony Connector** high mouth and connects via its white door to `East Storage Room` and the `2F<->3F` **East Stairwell**!
   - Keep `3F` room labels (`West Storage Room`, `Library`, `Main Hall`, `East Storage Room`, `Balcony`, `Clock Tower`).

### 4.3 Complete Procedural 3D Stairwell Network (All 10 Yellow Connections from MapGenie Claire A)

| # | Stairwell | Floors | Stored On | Preset / Flights | Approximate World Box & Climb |
|---|---|---|---|---|---|
| 1 | **Main Hall West Grand Stairs** | `1F ↔ 2F` | `1F` | Straight (1 flight) | `(-16, -88)..(8, -24)`, climbs `NORTH` (`1F` Main Hall → `2F` Main Hall West) |
| 2 | **Main Hall East Grand Stairs** | `1F ↔ 2F` | `1F` | Straight (1 flight) | `(88, -88)..(112, -24)`, climbs `NORTH` (`1F` Main Hall → `2F` Main Hall East) |
| 3 | **West Stairwell (Lower)** | `1F ↔ 2F` | `1F` | U-Switchback (2 flights + `1.5F` landing) | Aligned to West shaft `(-148, -172)..(-64, -132)`, connects `1F` Dark Room Hall ↔ `2F` Shower Room / Library Hall |
| 4 | **East Stairwell (Lower)** | `1F ↔ 2F` | `1F` | U-Switchback (existing!) | `(312, -152)..(344, -91.1)` (**keep exact coords!**), `1F` East Hall ↔ `2F` East Stair Landing |
| 5 | **Fire Escape Stairs** | `1F ↔ 2F` | `1F` | L-Turn (2 flights + `1.5F` landing) | `(368, 72)..(432, 112)`, `1F` Fire Escape ↔ `2F` Fire Escape |
| 6 | **Exterior Roof / Boiler Stairs** | `1F ↔ 2F` | `1F` | Straight (1 flight) | `(352, -168)..(416, -152)`, climbs `EAST` (`1F` Boiler Courtyard → `2F` Roof) |
| 7 | **West Stairwell (Upper)** | `2F ↔ 3F` | `2F` | U-Switchback (2 flights + `2.5F` landing) | Aligned to West shaft `(-148, -172)..(-64, -132)`, `2F` Shower Room Hall ↔ `3F` West Storage / Library Hall |
| 8 | **Library Interior Stairs** | `2F ↔ 3F` | `2F` | L-Turn (2 flights + `2.5F` landing) | `(-140, 40)..(-64, 96)`, climbs `EAST` then `NORTH` (`2F` Library ↔ `3F` Library Catwalk) |
| 9 | **East Stairwell (Upper)** | `2F ↔ 3F` | `2F` | U-Switchback (existing!) | `(312, -152)..(344, -91.1)` (**keep exact coords!**), `2F` East Stair Landing ↔ `3F` East Storage / Balcony |
| 10 | **Roof ↔ Balcony Stairs** | `2F ↔ 3F` | `2F` | Straight (1 flight, compact ladder-stair) | East side `(288, -40)..(312, 8)` (aligned to open cells on `2F` Roof corridor and `3F` Balcony), `2F` Roof ↔ `3F` Balcony |

> **Critical mouth-clearance rule:** Every stairwell's low mouth (`stairwell_mouth_point(sw, false, 4.0f)`) and high mouth (`stairwell_mouth_point(sw, true, 4.0f)`) MUST land in an open nav cell on its respective floor (not blocked by a wall or pinched behind a stair rail!), verified automatically by unit tests!

---

## Component 5 — Build Configuration, Tests & Documentation

#### [MODIFY] `fibs.ts`
- Add `'render3d.c'` to the `editor` target sources (`t.addSources(['main.c', 'editor.c', 'render3d.c']);`). (Keep `ink-core` free of Sokol/GL dependencies so `test_level` links cleanly without X11/GL!)

#### [MODIFY] `tests/test_level.c`
1. **Extend `test_view3d()`:**
   - Test `view3d_perspective_mvp` matches `view3d_project_point` within `0.1px` across multiple orientations and elevations.
   - Test `view3d_ortho_2d_mvp` matches `world_to_screen` (`sx = cx + (x - cam.x) * zoom`, `sy = cy + (y - cam.y) * zoom`) within `1e-3px` AND orders higher `z` closer (`ndc_z(2F) < ndc_z(1F)`).
   - Test `level_wall_solid_spans` with 0, 1, and 2 doors (including hidden doors ignored).
2. **Extend `test_stairwell_network()` (Full RPD 1F–3F Global Connectivity Proof!):**
   - Load `re2-library-1f.lvl`, `re2-library-2f.lvl`, `re2-library.lvl`.
   - Assert `stairs_count == 0` on all 3 floors (all RPD stairs upgraded to 3D stairwells) and `stairwell_count >= 6` on 1F, `>= 4` on 2F.
   - Assert **every floor has exactly 1 connected walkable component** (or zero isolated rooms!).
   - Assert **every stairwell's low mouth and high mouth** snaps to an open cell on its respective floor (`low_floor` and `high_floor`).
   - Run a multi-floor BFS across the combined 3-floor nav+stairwell graph starting from `1F Main Hall` and assert that **every labeled room on 1F, 2F, and 3F** (`Entrance`, `Dark Room`, `Boiler Room`, `Fire Escape`, `Chief's Office`, `Roof`, `S.T.A.R.S. Office`, `Library`, `Clock Tower`, `West Storage Room`, `East Storage Room`, `Balcony`, etc.) is **reachable**!
   - Update any legacy test in `test_floors()` that checked `matching_stair(&f1, 0, &f2)` (since Fire Escape is now a 3D `Stairwell`, not legacy 2D `stairs`).

#### [MODIFY] `README.md` & `docs/editor-ui-spec.md`
Document the unified hardware 3D renderer, orthographic 2D view, Dracula purple human-scale capsule, swinging white doors, wall-height cutaway slider, and complete 10-stairwell RPD 1F–3F layout.

---

## Verification Plan

### Automated Tests
1. **Core unit tests (0 warnings, including `view3d` MVP + `level_wall_solid_spans` + full RPD 1F–3F global reachability test):**
   ```bash
   cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc \
      src/geom.c src/level.c src/nav.c src/view3d.c tests/test_level.c -lm \
      -o /tmp/test_level && /tmp/test_level && rm -f /tmp/test_level
   ```
   (Or `./fibs test`.)
2. **Editor build & existing 8-case smooth-walk regression suite (0 warnings):**
   ```bash
   ./tools/verify_stair_smooth.sh
   ```
3. **Headless Xvfb 3D + Orthographic 2D visual & route verification:**
   - Capture screenshots in BOTH **2D Orthographic View** and **3D Perspective View** (`INK_START_3D=1`) during multi-floor walks (e.g. `1F Main Hall -> 2F Main Hall -> 2F Library -> 3F Clock Tower`, and `1F Boiler Room -> 2F Roof -> 3F Balcony -> 3F East Storage -> 1F Dark Room`).
   - Visually inspect screenshots to verify:
     - Dracula purple human-scale capsule stands cleanly on floors and stair steps.
     - Extruded 3D corridors, rooms, doorway lintels, open Main Hall/Library atriums, and 3D stepped stairs render cleanly with exact Z-buffering (zero wall popping or sorting glitches).
     - White doors swing open as the capsule walks through them.
     - Pressing `V` switches seamlessly between 3D perspective and top-down orthographic 2D of the exact same 3D scene, with 2D editing handles aligned pixel-for-pixel.

### Manual Verification
- Open `levels/re2-library.lvl` in the editor.
- In **3D View (`V`)**, orbit around the full 3-floor Raccoon City Police Station: verify every floor has 3D rooms, corridors, white doors, and all 10 connecting 3D stairwells (Main Hall grand stairs, West Stairwell 1F–3F, East Stairwell 1F–3F, Library L-turn 2F–3F, Fire Escape 1F–2F, Boiler/Roof 1F–2F, Roof/Balcony 2F–3F).
- Toggle **Play Mode (`P`)**: click destinations across all 3 floors (e.g., `1F Entrance` → `1F Dark Room` → `2F Shower Room` → `3F West Storage` → `3F Clock Tower` → `2F Library` → `2F Chief's Office` → `2F Roof` → `1F Boiler Room`) and watch the Dracula purple human capsule walk through swinging white doors and traverse the stairwells across all 3 floors.
- Toggle **`V`** mid-walk to confirm 2D View is an exact orthographic top-down view of the 3D world with smooth cross-fading between floors, and toggle back to Edit mode (`P`) to verify 2D editing tools (`Select`, `Line`, `Rect`, `Door`, `Stairs`) still snap and edit accurately.
