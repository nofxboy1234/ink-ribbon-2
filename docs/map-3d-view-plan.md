# 3D Map Visualization View — Implementation Plan

## Goal Description

Add a toggleable **3D Map View** to the Ink Ribbon Level Editor (switched with a single keybind, `V`, plus a `View -> 3D View` menu entry and a `2D / 3D` canvas badge). In 3D view:

- All loaded floors (`1F`, `2F`, `3F`) render as stacked, translucent **flat horizontal planes** with their closed room fills, walls, white doors, and floor badges.
- Procedural **3D stairwells** render with true 3D stepped flights (risers + treads), sloped side rails, and suspended intermediate landing slabs (`1.5F`, `2.5F`) connecting the floor planes.
- Active **3D routes**, **hover previews**, **numbered waypoints**, and the **live walking player** render continuously in 3D across all floors and up/down the stair steps, so multi-floor routes and stairwell transitions can be inspected from any angle.
- Pressing `V` again returns immediately to the standard 2D view.

---

## Architecture Overview

The editor currently renders exclusively through Sokol + Dear ImGui (`ImDrawList`) with no custom shader pipeline or `sokol-shdc` build step (`src/main.c`). Rather than introducing platform-specific 3D shaders and a separate depth-buffered GL render pass, the 3D view projects 3D world geometry onto the existing canvas `ImDrawList`:

- **Zero new dependencies or shaders** — compiles identically with the existing `fibs` / C11 setup and works headless under Xvfb.
- **Crisp variable-width anti-aliased lines and glowing routes** — OpenGL Core profile caps `glLineWidth` at `1.0px`, whereas `ImDrawList_AddPolyline` / `ImDrawList_AddLineEx` render thick glowing routes, walls, and doors natively.
- **Native screen-space overlays** — floor tags (`1F`, `2F`, `3F`), landing tags (`1.5F`, `2.5F`), numbered waypoints, floor tabs, and the status bar align cleanly inside the clipped canvas.
- **Clean separation of math and rendering:** All 3D camera math, projection, 3D near-plane clipping, and mouse ray-plane picking live in a small, pure-C module (`src/view3d.h` / `src/view3d.c`) with zero ImGui/Sokol dependencies so it can be thoroughly unit-tested in `tests/test_level.c`.

```mermaid
flowchart LR
    A["2D Level Floors (1F, 2F, 3F)\n+ 3D Stairwells + 3D Routes"] --> B["view3d.c\nCamera3D, Orthonormal Basis,\nNear-Plane Clip, Projection"]
    B --> C["Painter's Layer Stack\n(Ground Grid -> X-Ray Route ->\nFloor f -> Sorted Stair Quads ->\nFloor f+1 -> Route & Player)"]
    C --> D["ImDrawList inside ##canvas\n(Clipped to Canvas Rect)"]
    E["3D Mouse Input\n(Orbit / Pan / Zoom /\nPlay-Mode Ray Pick)"] --> B
```

---

## Key Design Decisions

### 1. Keybind & Discoverability
- **Primary keybind:** **`V`** (when `!io->KeyCtrl && !io->KeyAlt`, so `Ctrl+V` stays Paste). Unmodified `V` is currently unused in both Edit mode and Play mode.
- Works in **both Edit mode and Play mode** (checked alongside `P` at the top of `handle_shortcuts`), so the user can toggle 3D view even while the player is actively walking up a stairwell.
- Also accessible via:
  - `View -> 3D View` menu item (shortcut label `"V"`, checked when active).
  - Compact clickable `2D` / `3D` pill button in the top-left of the canvas.
  - Documented in the `Help` modal (`H`), `README.md`, and `docs/editor-ui-spec.md`.

### 2. Coordinate System & Handedness (No Mirroring)
Ink Ribbon's 2D world uses `+X = East`, `+Y = South`, and floor elevation `+Z = Up` (`1F = 0`, `2F = 1`, `3F = 2`). World vertical height for 3D rendering is `z_world = z * floor_spacing`.

- **Default `floor_spacing = 64.0f`** (adjustable via a compact 3D HUD slider in `[24.0f, 160.0f]`).
  - Why `64.0f` instead of `STAIRWELL_STORY_HEIGHT` (`24.0f`)? The shipped RE2 floors span `~792 x 584` world units; `64` units of vertical separation makes all three stacked floor planes clearly legible in both whole-building view and close-up stairwell view while leaving underlying physics/routing `z` untouched.
- **Exact orthonormal camera basis** (verified for left-handed `(X=East, Y=South, Z=Up)` so looking straight down at `yaw = 0` matches the 2D map orientation with East right and South down):
  ```c
  float cp = cosf(cam->pitch), sp = sinf(cam->pitch);
  float cy = cosf(cam->yaw),   sy = sinf(cam->yaw);
  Vec3 target_w = v3(cam->target.x, cam->target.y,
                     cam->target.z * cam->floor_spacing);
  Vec3 eye     = v3(target_w.x + cam->distance * cp * sy,
                    target_w.y + cam->distance * cp * cy,
                    target_w.z + cam->distance * sp);
  Vec3 forward = v3(-cp * sy, -cp * cy, -sp);
  Vec3 right   = v3(cy, -sy, 0.0f);
  Vec3 up      = v3(-sp * sy, -sp * cy, cp);
  ```
- **Perspective projection** (canvas center `(cx, cy)`, `focal = (canvas_h * 0.5f) / tanf(fov_y * 0.5f)`):
  ```c
  Vec3 d = v3(p_w.x - eye.x, p_w.y - eye.y, p_w.z - eye.z);
  float cam_x = d.x * right.x   + d.y * right.y   + d.z * right.z;
  float cam_y = d.x * up.x      + d.y * up.y      + d.z * up.z;
  float cam_z = d.x * forward.x + d.y * forward.y + d.z * forward.z;
  // Visible when cam_z >= near_z (e.g. 2.0f)
  sx = cx + (cam_x / cam_z) * focal;
  sy = cy - (cam_y / cam_z) * focal; /* minus because screen +Y is down */
  ```
- **Pitch clamping:** `pitch ∈ [0.12f, 1.50f]` (~`7°` to `86°`). Always looking downward from above prevents gimbal inversion and guarantees that floor `f + 1` is strictly closer to the camera than floor `f`.

### 3. Near-Plane Clipping (Preventing Infinity Artifacts)
When zoomed in on the stairwell (`distance ~ 60–150`), edges of the `792 x 584` floor slabs can cross behind the camera (`cam_z <= near_z`). Every projected primitive **must** be clipped in 3D camera space before perspective division:
- **Segments (`view3d_clip_segment`):** If both endpoints have `cam_z < near_z`, reject. If one is behind `near_z`, interpolate `t = (near_z - a.z) / (b.z - a.z)` and replace the behind endpoint before projecting.
- **Polygons (`view3d_clip_poly`):** Standard Sutherland-Hodgman single-plane clip against `cam_z >= near_z` before projecting to screen points.

### 4. Painter's Depth Order & Stairwell Sorting
Because `pitch > 0`, drawing layers bottom-to-top (`f = 0 -> band (0,1) -> f = 1 -> band (1,2) -> f = 2`) is exact between floors. Within each inter-floor stairwell band `(f, f + 1)`:
- Emit all 3D stairwell quads (step risers, step treads, landing top slabs, landing thickness skirts) into a flat `Quad3D` buffer (e.g., capacity `1024`), compute each quad's average `cam_z`, sort **descending by `cam_z`** (`qsort`, far-to-near), and draw them.
- This guarantees artifact-free rendering of U-switchbacks, L-turns, and stacked stairwells from every 360° orbit angle.

---

## Proposed Changes

### Component 1 — Pure 3D Camera, Projection, Clipping & Picking Module

#### [NEW] `src/view3d.h`
Define the self-contained 3D view math API (depends only on `geom.h`):
- Constants:
  - `VIEW3D_NEAR_Z 2.0f`
  - `VIEW3D_DIST_MIN 35.0f`, `VIEW3D_DIST_MAX 2400.0f`
  - `VIEW3D_PITCH_MIN 0.12f`, `VIEW3D_PITCH_MAX 1.50f`
  - `VIEW3D_SPACING_MIN 24.0f`, `VIEW3D_SPACING_MAX 160.0f`, `VIEW3D_SPACING_DEFAULT 64.0f`
  - `VIEW3D_DEFAULT_YAW -0.60f`, `VIEW3D_DEFAULT_PITCH 0.58f`, `VIEW3D_DEFAULT_FOV 0.68f`
  - `VIEW3D_MAX_CLIP_VERTS 128`
- Structs:
  - `Camera3D`: `Vec3 target` (`x, y` in world units, `z` in floor units), `float yaw`, `float pitch`, `float distance`, `float fov_y`, `float floor_spacing`, `bool initialized`.
  - `View3DBasis`: `Vec3 eye, right, up, forward`, `float focal, cx, cy, near_z, floor_spacing`.
- Functions:
  - `void view3d_init(Camera3D* cam);`
  - `void view3d_reset_angles(Camera3D* cam);`
  - `void view3d_fit_bounds(Camera3D* cam, Rect bounds_xy, float z_min, float z_max, float canvas_w, float canvas_h);`
  - `void view3d_basis(const Camera3D* cam, Rect canvas, View3DBasis* out);`
  - `void view3d_orbit(Camera3D* cam, float dx_px, float dy_px);`
  - `void view3d_pan(Camera3D* cam, const View3DBasis* basis, float dx_px, float dy_px);`
  - `void view3d_zoom(Camera3D* cam, float wheel_delta);`
  - `Vec3 view3d_world_to_cam(const View3DBasis* b, Vec3 p_floor_z);` (multiplies `p.z * b->floor_spacing` internally so callers always pass native `(x, y, floor_z)` coordinates!)
  - `bool view3d_project_point(const View3DBasis* b, Vec3 p_floor_z, Vec2* out_screen, float* out_depth);`
  - `bool view3d_clip_segment(const View3DBasis* b, Vec3 a, Vec3 b_pt, Vec2* out_a, Vec2* out_b, float* out_avg_depth);`
  - `int view3d_clip_poly(const View3DBasis* b, const Vec3* in_pts, int in_count, Vec2* out_screen, int max_out, float* out_avg_depth);`
  - `void view3d_screen_ray(const View3DBasis* b, Vec2 screen, Vec3* out_origin_world, Vec3* out_dir_world);`
  - `bool view3d_ray_plane_z(Vec3 ray_origin, Vec3 ray_dir, float plane_z_world, float near_t, Vec2* out_xy, float* out_t);`
  - `bool view3d_ray_sloped_rect(Vec3 ray_origin, Vec3 ray_dir, Rect rect, Vec2 climb_dir, float zw_low, float zw_high, float near_t, Vec2* out_xy, float* out_zw, float* out_t);`

#### [NEW] `src/view3d.c`
Implement all functions declared in `src/view3d.h`:
- `view3d_pan`: projects `basis->right` and horizontalized `basis->forward` onto the XY plane (normalized), scales by `cam->distance / basis->focal`, and shifts `cam->target.x` / `cam->target.y` so dragging the canvas tracks the pointer 1:1 at the target depth.
- `view3d_orbit`: `yaw -= dx_px * 0.007f` (wrapped cleanly to `[-pi, pi]`), `pitch = clampf(pitch + dy_px * 0.007f, VIEW3D_PITCH_MIN, VIEW3D_PITCH_MAX)`.
- `view3d_zoom`: `distance = clampf(distance * powf(0.88f, wheel_delta), VIEW3D_DIST_MIN, VIEW3D_DIST_MAX)`.
- `view3d_fit_bounds`: centers `target` at `(bounds_xy center, 0.5 * (z_min + z_max))` and computes `distance` from bounding-sphere radius / `sin(fov_y * 0.5f)` with a `1.15f` margin, clamped to `[VIEW3D_DIST_MIN, VIEW3D_DIST_MAX]`.
- `view3d_clip_segment` and `view3d_clip_poly`: exact camera-space clipping at `cam_z = b->near_z`.
- `view3d_ray_sloped_rect`: exact ray-vs-tilted-flight-plane intersection for sloped stair flights:
  - Given axis-aligned `rect`, unit axis vector `climb_dir` (`(0,-1)` North, `(1,0)` East, `(0,1)` South, `(-1,0)` West), and world heights `zw_low` -> `zw_high`, write the flight plane as `z_world(x, y) = kx * x + ky * y + k0`:
    - Horizontal flight (`|climb_dir.x| > 0.5`): `run = rect.max.x - rect.min.x`, `kx = (zw_high - zw_low) * climb_dir.x / run`, `ky = 0`, `k0 = zw_low - kx * (climb_dir.x > 0 ? rect.min.x : rect.max.x)`.
    - Vertical flight (`|climb_dir.y| > 0.5`): `run = rect.max.y - rect.min.y`, `kx = 0`, `ky = (zw_high - zw_low) * climb_dir.y / run`, `k0 = zw_low - ky * (climb_dir.y > 0 ? rect.min.y : rect.max.y)`.
  - Solve `denom = ray_dir.z - kx * ray_dir.x - ky * ray_dir.y`; reject if `fabsf(denom) < 1e-5f`.
  - Compute `t = (kx * ray_origin.x + ky * ray_origin.y + k0 - ray_origin.z) / denom`; require `t > near_t`.
  - Compute `hit_xy = (ray_origin.x + ray_dir.x * t, ray_origin.y + ray_dir.y * t)`, test containment in `rect` (padded by `0.5f` to match `stairwell_query_point`), and output `hit_zw = clampf(ray_origin.z + ray_dir.z * t, fminf(zw_low, zw_high), fmaxf(zw_low, zw_high))`.

#### [MODIFY] `fibs.ts`
Add `'view3d.c'` to `ink-core`:
```ts
b.addTarget('ink-core', 'lib', (t) => {
    t.setDir('src');
    t.addSources(['geom.c', 'level.c', 'nav.c', 'view3d.c']);
    t.addIncludeDirectories({ dirs: ['.'], scope: 'public' });
    cWarnings(t);
});
```

---

### Component 2 — Editor State, Toggle, Shortcuts & 3D Camera Controls

#### [MODIFY] `src/editor.c`
1. **Include & Editor fields:**
   - `#include "view3d.h"`
   - Add to `struct Editor`:
     ```c
     bool view_3d;
     Camera3D cam3d;
     bool view3d_orbit_active;
     bool view3d_pan_active;
     Vec2 view3d_press_screen;
     bool view3d_dragged;
     float view3d_floor_alpha;      /* default 0.16f (subtle translucent planes) */
     bool view3d_floor_hidden[FLOOR_MAX]; /* optional per-floor visibility in 3D */
     bool hover3d_valid;
     RouteEndpoint3D hover3d_ep;
     ```
   - Initialize in `editor_create`: `e->view_3d = false`, `view3d_init(&e->cam3d)`, `e->view3d_floor_alpha = 0.16f`, zero `view3d_floor_hidden`. Also support `INK_START_3D` env var for headless testing.

2. **Toggle helper `set_view_3d(Editor* e, bool on)`:**
   - When switching `2D -> 3D`:
     - Cancel any active 2D edit gesture (`cancel_transient(e)` / `cancel_gesture(e)`).
     - Reset `view3d_orbit_active = false`, `view3d_pan_active = false`.
     - If `!e->cam3d.initialized`:
       - Compute union `Rect` of all loaded floors via `level_bounds`, initialize `cam3d.target` to `(e->camera.center.x, e->camera.center.y, current_view_z(e))` (or player's 3D position if `e->play_mode`), and set initial `distance` matching the current 2D zoom (`clampf(focal / e->camera.zoom, 90.0f, 1400.0f)`) so switching from 2D to 3D stays focused right on the area the user was viewing.
       - Set `e->cam3d.initialized = true`.
     - Set status: `"3D view (drag: orbit, middle-drag: pan, wheel: zoom, V: 2D)"`.
   - When switching `3D -> 2D`:
     - Clear `view3d_orbit_active`, `view3d_pan_active`.
     - Set status: `"2D view"`.

3. **Keyboard shortcuts (`handle_shortcuts`):**
   - Right after `ImGuiKey_P` (works in **both** Play mode and Edit mode):
     ```c
     if (!io->KeyCtrl && !io->KeyAlt && igIsKeyPressedEx(ImGuiKey_V, false)) {
         set_view_3d(e, !e->view_3d);
         return;
     }
     ```
   - When `e->view_3d` is true:
     - **`F`**: fit the combined multi-floor bounds in 3D (`fit_camera_3d(e)`).
     - **`C`**: recenter `e->cam3d.target` on the player's 3D position `(player_pos.x, player_pos.y, player_z)` and set `e->follow_player = true`.
     - **`R`**: reset 3D camera angles (`view3d_reset_angles(&e->cam3d)`).
     - **`[` / `]`** (optional convenience): decrease/increase `floor_spacing` by `8.0f`.
     - **`UpArrow` / `DownArrow`** (in Edit mode, and optionally in Play mode): step `e->floor_index` and shift `e->cam3d.target.z = (float)e->floor_index`.
     - **`G`**: toggles 3D ground reference grid (`e->show_grid`).
     - **`P`**, **`Space`** (pause in Play mode), **`Esc`** (stop player in Play mode), **`D`** (debug stairwell guides in Play mode), **`H`** (Help), **`Ctrl+S`** (Save) all continue working identically!
     - Block 2D drawing tool switches (`1..6`) or switch back to 2D automatically if a user chooses a drawing tool? Best UX: keep `1..6` disabled in 3D view with a brief status hint `"Switch to 2D view (V) to edit"` so accidental key presses never mutate geometry blindly in 3D.

4. **3D Canvas Input (`handle_canvas_input_3d`):**
   - **Mouse Wheel:** `view3d_zoom(&e->cam3d, io->MouseWheel)`.
   - **Orbit:**
     - **Right-drag** always orbits (both Edit & Play mode).
     - **Left-drag** (after moving `>= DRAG_START_PX`) also orbits, so touchpad / single-button users can orbit naturally!
   - **Pan:**
     - **Middle-drag** or **Shift+Right-drag** (or `Space+Left-drag` in Edit mode) pans `cam3d.target` horizontally via `view3d_pan`.
     - **Shift+Middle-drag** shifts `cam3d.target.z` vertically (clamped to `[0, floor_count - 1]`).
   - **Play-mode 3D Hover, Reticle & Click-to-Walk:**
     - Add `pick_point_3d(Editor* e, const View3DBasis* basis, ImVec2 mouse, RouteEndpoint3D* out)`:
       - Cast ray with `view3d_screen_ray(basis, v2(mouse.x, mouse.y), &ro, &rd)`.
       - Collect candidate hits along the ray and keep the closest valid walkable hit (smallest positive ray `t > VIEW3D_NEAR_Z`):
         1. **Stairwell landings:** For each stairwell whose `low_floor` and `high_floor` are not both hidden, intersect each landing `ld->z * floor_spacing` via `view3d_ray_plane_z`, check containment in `ld->rect` (padded `0.5f`), and resolve via `resolve_endpoint_3d(e, ld->z, xy, false, &ep)`.
         2. **Exact sloped stairwell flights:** For each flight `fl`, intersect its exact tilted 3D plane via `view3d_ray_sloped_rect(ro, rd, fl->rect, stairwell_flight_dir_vec(fl->dir), fl->z_low * spacing, fl->z_high * spacing, VIEW3D_NEAR_Z, &xy, &zw, &t)` and resolve via `resolve_endpoint_3d(e, zw / spacing, xy, false, &ep)`. This lets the user click any exact step elevation along a sloped flight.
         3. **Flat floor planes:** For each non-hidden floor `f = floor_count - 1` down to `0`, intersect `f * floor_spacing` via `view3d_ray_plane_z` and resolve via `resolve_endpoint_3d(e, (float)f, xy, false, &ep)`.
       - Return the closest hit with smallest `t`.
     - When hovering in Play mode (not orbiting/panning), store `e->hover3d_valid` / `e->hover3d_ep` from `pick_point_3d`. Update `update_player_preview` so that when `e->view_3d` is active it uses `e->hover3d_ep` directly (instead of 2D `e->cursor_world` + `current_view_z(e)`), updating the live 3D route preview dynamically as you move across `1F`, sloped flights, `1.5F`, `2F`, `2.5F`, and `3F`.
     - On Left-mouse release with `!e->view3d_dragged` (plain click / double-click in Play mode): pass the resolved `RouteEndpoint3D` into a shared helper extracted from `player_click_play` (`player_click_endpoint_3d(Editor* e, RouteEndpoint3D ep, bool double_click)`) so single-click queues a waypoint on any floor, landing, or sloped flight (with reachability validation) and double-click walks it live in 3D!
   - **3D Player Follow:**
     - In `update_player_step` / `editor_frame`, when `e->view_3d && e->play_mode && e->follow_player && !e->view3d_orbit_active && !e->view3d_pan_active`: smoothly lerp `e->cam3d.target` toward `(owner->player_pos.x, owner->player_pos.y, e->player_z)` so the 3D camera glides up the stairs with the player!

---

### Component 3 — 3D Scene Renderer (`ImDrawList`)

#### [MODIFY] `src/editor.c`
Inside `draw_canvas`, when `e->view_3d` is true, dispatch to `handle_canvas_input_3d` and `draw_canvas_3d(e, mouse, have_pointer)` (keeping the canvas background fill, clip rect, floor selector tabs, status strip, and FPS counter!).

#### Rendering Passes in `draw_canvas_3d`

1. **Ground Grid Pass (when `e->show_grid`):**
   - Compute union bounds of all loaded floors, draw subtle grid lines on `z = 0` spaced at `e->grid_size * 4` (or `64` world units) clipped via `view3d_clip_segment` at very low alpha (`26/255`).

2. **Subtle Full-Route X-Ray Under-Pass (Play Mode):**
   - Collect the active 3D route polyline (`player_path` + `player_path_z` when moving, or `preview_path` + `preview_z` when idle), lifted by `ROUTE_Z_LIFT = 0.03f` floors.
   - Draw all segments at faint alpha (`55/255`, `2.0px`) before floor slabs so occluded lower-floor segments stay subtly readable through upper floors.

3. **Bottom-to-Top Floor & Inter-Floor Stairwell Loop (`for (int f = 0; f < e->floor_count; f++)`):**
   - **3a. Flat Floor Plane `f`** (unless `e->view3d_floor_hidden[f]`):
     - Determine emphasis: `bool active = (e->play_mode ? (fabsf(current_view_z(e) - (float)f) < 0.6f) : (f == e->floor_index))`.
     - **Floor Plate:** Compute `Rect b = level_bounds(lv)` inflated by `12.0f`. Clip & project the 4-corner quad at `z = (float)f` via `view3d_clip_poly`. Fill with very faint translucent dark blue-grey (`col32a(0x2a3442, (unsigned)(e->view3d_floor_alpha * 110.0f))`) and outline with a subtle `1.0px` border (`col32a(active ? ACCENT_COL : WALL_COL, active ? 95 : 42)`).
     - **Floor Elevation Badge:** Project the front/left corner of `b` at `z = (float)f` and draw `"1F"` / `"2F"` / `"3F"` cleanly beside the plane.
     - **Closed Room Fills:** For each closed `Shape` in `lv`: extract polygon with `level_shape_polygon`, lift vertices to `z = (float)f`, clip with `view3d_clip_poly`, and fill via `ImDrawList_AddConcavePolyFilled` at `col32a(active ? 0x263242 : 0x1a202a, (unsigned)(e->view3d_floor_alpha * (active ? 255.0f : 180.0f)))`.
     - **Legacy 2D Stairs (`lv->stairs`):** Project flat rectangle + tread lines at `z = (float)f` at dim alpha (`70/255`) so they don't compete with 3D stairwells.
     - **Walls (`lv->walls`):** Clip & project every wall segment `(a, b)` at `z = (float)f` via `view3d_clip_segment`. Draw with `WALL_COL` (`alpha = active ? 185 : 105`, `thickness = active ? 1.5f : 1.0f`).
     - **Doors (`lv->doors`):** For each non-hidden door, get `level_door_span`, clip & project at `z = (float)f`, draw in `DOOR_WHITE_COL` (`alpha = active ? 235 : 140`, `thickness = active ? 2.6f : 1.8f`).
     - **Floor `f` Route Segments:** Draw route segments whose midpoint `z` satisfies `fabsf(seg_z - (float)f) <= 0.08f` (glow `5.0px` at alpha `80`, core `2.4px` at alpha `240`, colored by per-waypoint Dracula leg color!).
     - **Floor `f` Waypoints, Hover Reticle & Player:** Draw waypoints with `fabsf(wp_z - (float)f) <= 0.08f`, the 3D hover reticle (`draw_nav_hover_3d`) if `e->hover3d_valid && e->hover3d_ep.sw_ref < 0 && fabsf(e->hover3d_ep.pos.z - (float)f) <= 0.08f`, and the player marker if `fabsf(player_z - (float)f) <= 0.08f`.

   - **3b. Inter-Floor 3D Stairwell Band `(f, f + 1)`** (when `f + 1 < e->floor_count`):
     - Collect all 3D stair geometry from all loaded stairwells whose flight midpoint `0.5 * (z_low + z_high)` or landing `ld->z` falls in `(f, f + 1]` into a `Quad3D` array:
       ```c
       typedef struct {
           ImVec2 pts[8];
           int count;
           float depth;
           ImU32 fill;
           ImU32 edge;
           float edge_px;
       } Poly3D;
       ```
     - **For each `StairwellFlight` in band:**
       - Subdivide into `steps` individual 3D steps (`i = 0 .. fl->steps - 1`, clamped to e.g. `<= 24` for perf):
         - Compute step sub-rect `[t0, t1]` along `fl->dir`, `z0 = lerpf(fl->z_low, fl->z_high, t0)`, `z1 = lerpf(fl->z_low, fl->z_high, t1)`.
         - **Riser quad** (vertical face at `t0` from `z0` to `z1`): darker shade (`0x3a4350`, `alpha = 215`), subtle edge.
         - **Tread quad** (horizontal face at `z1` from `t0` to `t1`): lighter shade (`0x6f7b8a`, or brighter `0x8ab8d8` when selected/active, `alpha = 230`), crisp edge (`STAIR_COL`, `1.0px`).
       - **Two side stringer skirts** (optional thin vertical side strip or sloped rail line along both outer sides from `z_low` to `z_high`): crisp `2.0px` sloped rail lines (`STAIR_COL` or `ACCENT_COL` when selected/traversed).
     - **For each `StairwellLanding` in band:**
       - **Landing top slab** at `z = ld->z`: warm-tinted slate fill (`0x4b4a56`, `alpha = 225`) with crisp amber outline (`0xffb86c`, `1.6px`).
       - **Landing thickness skirt** (4 vertical side quads dropping by `0.06f` floors below `ld->z`): dark shade (`0x282b34`, `alpha = 220`) so the `1.5F` / `2.5F` landing reads as a real floating platform!
     - **Depth-sort `Poly3D` array** descending by `depth` (`qsort`) and emit via `ImDrawList_AddConvexPolyFilled` (all stair quads clipped against a single plane remain convex!) + `ImDrawList_AddPolyline(..., ImDrawFlags_Closed)`.
     - **Stairwell Labels & Guides:**
       - Project landing center `(cx, cy, ld->z + 0.04f)` and draw `"1.5F"` / `"2.5F"` in `#ffb86c`.
       - When `e->play_debug || !e->play_mode`, draw the stairwell pair badge (`1F<->2F`) at the stairwell's midpoint.
     - **Stairwell Route Segments in `(f, f + 1)`:**
       - Draw all route segments whose midpoint `z` lies in `(f + 0.08f, f + 1.0f - 0.08f)` lifted by `+0.04f` floors above the steps/landings, with full glow (`5.5px` alpha `95`) + crisp core (`2.6px` alpha `250`)!
       - Draw any mid-stair waypoints, the mid-stair hover reticle if `e->hover3d_valid && e->hover3d_ep.sw_ref >= 0` with `pos.z` in `(f + 0.08f, f + 1.0f - 0.08f)`, and the 3D player marker if `player_z` is in `(f + 0.08f, f + 1.0f - 0.08f)`.

4. **3D Hover Reticle (`draw_nav_hover_3d`):**
   - Only drawn in Play mode when `e->hover3d_valid` and not dragging.
   - **On a flat floor (`hover3d_ep.sw_ref < 0`):** Project the hovered nav cell square `[cx ± cell/2, cy ± cell/2]` at `z = hover3d_ep.pos.z + 0.02f` with a translucent green fill (`col32a(0x2f8f5a, 70)`) and crisp `#58d68d` outline (`1.8px`), plus a small dark-backed pill tag (`"1F"`, `"2F"`, or `"3F"`) just above the cell so it is unambiguous which floor will receive the click.
   - **On a stairwell landing or sloped flight (`hover3d_ep.sw_ref >= 0`):** Project a small 3D diamond/ring centered at `(pos.x, pos.y, pos.z + 0.03f)` in bright cyan/green (`#8be9fd` fill alpha `90`, `#58d68d` border `2.0px`), plus a compact elevation tag (`"1.5F"`, `"1.3F"`, `"2.5F"`, etc.) so the exact step/landing elevation is visible before clicking.

5. **3D Player Marker (`draw_player_3d`):**
   - Project a 3D oriented arrow/chevron lying on plane `z = player_z + 0.03f` pointing along `heading` (plus a subtle vertical pin/ring beneath it on `player_z`) so you clearly see both the player's exact 3D elevation on the steps and its facing direction as it turns around the `1.5F` / `2.5F` U-switchback!
   - Also draw a faint X-ray ring in the top pass if another floor exists above `player_z`, so the player is always easy to spot.

6. **3D Waypoint Marker (`draw_waypoint_3d`):**
   - Short vertical stem from `(wp.x, wp.y, wp_z)` up to `(wp.x, wp.y, wp_z + 0.10f)`, topped with the existing numbered Dracula-colored square badge.

7. **3D HUD Overlay & Menu/Panel Wiring:**
   - **Top-left canvas pill:** Clickable `2D` | `3D` toggle button right in the top-left corner of the canvas (always visible in both 2D and 3D views!).
   - **Compact 3D Controls Bar** (only when `e->view_3d` is true, tucked cleanly under the `2D | 3D` pill):
     - Small `Spacing` slider (`24..160`), `Plane opacity` slider (`0.05..0.50`), and `Fit` / `Reset` buttons.
   - **Floor Tabs in 3D View:**
     - Clicking a floor tab (`1F` / `2F` / `3F`) focuses `e->cam3d.target.z` on that floor and sets `e->floor_index` (and `e->view_manual_floor = true` in Play mode if desired).
     - The checkbox beside each floor tab toggles `e->view3d_floor_hidden[i]` (visibility of that floor plane in 3D view) instead of 2D onion-skinning!
   - **View Menu (`draw_menu`):** Add `if (igMenuItemEx("3D View", "V", e->view_3d, true)) set_view_3d(e, !e->view_3d);` right under `View`.
   - **Help Modal (`draw_help_modal`):** Add a brief `3D View` bullet (`V toggles 2D/3D view; drag orbits, middle-drag pans, wheel zooms, R resets angle, F fits all floors`).

---

### Component 4 — Documentation & Tests

#### [MODIFY] `tests/test_level.c`
Add `test_view3d()` and call it from `main()`:
1. Orthonormal basis verification across multiple `(yaw, pitch)` combinations (unit lengths and pairwise dot products `== 0`).
2. Handedness verification:
   - At `yaw = 0, pitch = 1.50f` (near top-down): East (`+X`) projects to `sx > cx`, South (`+Y`) projects to `sy > cy`.
   - At `yaw = 0, pitch = 0.58f`: higher floor (`z = 1.0`) projects strictly higher on screen (`sy_2f < sy_1f`) than `z = 0.0`.
3. Round-trip picking accuracy:
   - Horizontal planes: project arbitrary points on `1F (z=0)`, `1.5F (z=0.5)`, `2F (z=1)`, and `3F (z=2)` -> cast `view3d_screen_ray` -> intersect `view3d_ray_plane_z` -> verify recovered `(x, y)` matches within `0.01f`.
   - Sloped stair flights: project a mid-flight point on a North-, East-, South-, and West-climbing flight (`z` interpolated along the ramp) -> cast `view3d_screen_ray` -> intersect `view3d_ray_sloped_rect` -> verify recovered `(x, y)` and `zw / floor_spacing` match within `0.01f`, and verify rays hitting outside the flight rect return `false`.
4. Near-plane segment clipping:
   - Segment crossing `cam_z = near_z` returns `true` with finite screen coordinates.
   - Segment completely behind camera returns `false`.
5. Near-plane polygon clipping:
   - Large floor quad partially behind the camera clips to `3..5` finite screen vertices.
   - Quad completely behind camera returns `0`.
6. Orbit/pan/zoom clamping and `view3d_fit_bounds` invariants (all 8 corners of the multi-floor bounding box project inside the canvas).

#### [MODIFY] `README.md` & `docs/editor-ui-spec.md`
Document the `V` keybind, 3D view camera controls, floor-plane + stepped-stairwell rendering, and live 3D route visualization.

---

## Verification Plan

### Automated Tests
1. **Core unit tests (including `test_view3d`, zero warnings):**
   ```bash
   cc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc \
      src/geom.c src/level.c src/nav.c src/view3d.c tests/test_level.c -lm \
      -o /tmp/test_level && /tmp/test_level && rm -f /tmp/test_level
   ```
   (Or `./fibs test`.)
2. **Full editor build & existing 2D/3D walk regression suite (zero warnings):**
   ```bash
   ./tools/verify_stair_smooth.sh
   ```
3. **Headless 3D view runtime smoke test (Xvfb):**
   Run the editor with `INK_START_3D=1 INK_REPRO_CROSS=forward INK_TRACE_PLAYER=1` under Xvfb to confirm that an entire `1F -> 1.5F -> 2F -> 2.5F -> 3F` walk renders every frame in 3D view cleanly with zero crashes, zero NaN projections, and reaches `Target reached`.

### Manual Verification
1. Open the RE2 library 3-floor set (`levels/re2-library.lvl`).
2. Press `V` in Edit mode:
   - Verify all 3 floors (`1F`, `2F`, `3F`) render as stacked flat translucent planes with walls, doors, and floor badges.
   - Verify both 3D U-switchback stairwells (`1F<->2F` and `2F<->3F`) render with distinct 3D steps, rails, and `1.5F`/`2.5F` landings bridging the planes cleanly from every 360° orbit angle.
   - Test orbit (left/right drag), pan (middle drag), zoom (wheel), `F` (fit), `R` (reset angle), `G` (grid), and the `Spacing` / `Opacity` sliders.
   - Toggle floor visibility checkboxes beside `1F`/`2F`/`3F` tabs to hide/show individual floors.
3. Press `P` (Play mode) while in 3D view (or press `V` while walking in Play mode):
   - Hover over `1F`, `1.5F`, `2F`, and `3F` in 3D and verify the glowing 3D route preview snakes up the 3D stairs between floors.
   - Queue waypoints across floors and double-click to walk; verify the 3D player marker smoothly climbs the 3D steps and rounds the `1.5F` and `2.5F` landings in real time.
   - Press `C` to follow the player in 3D, `Space` to pause/resume, and `V` to toggle back and forth between 3D and 2D seamlessly mid-walk.
