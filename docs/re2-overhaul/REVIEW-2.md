# RE2 Overhaul — Review #2 (Blocking Fixes Required)

Review of `010d746` against `docs/re2-overhaul/PLAN.md` and `docs/re2-overhaul/REVIEW.md`.

## Status: REJECTED — Instant Crash on Launch + PNG Backdrop Shortcut Must Be Removed

### What Improved (Keep)
- `src/editor.c` legacy cleanup (`10,545` → `5,724` lines): `Tool` enum reduced to `{ TOOL_ROOM_COLOR, TOOL_DOOR_COLOR, TOOL_VISIBILITY }`, right-panel `Controls` and `Inspector` stats cleaned up, visibility brush combo (`{1, 3, 5, 9}`), drag/right-drag painting, and brush footprint preview fixed.
- `map_stairwells` and `map_ladders` iterate all loaded floors, vertical stair rails check `horiz`, tread fade follows climb direction, and stacked 2F stairwells dim overlapping inactive flights.
- Non-orthogonal `detail` walls allowed in `src/level.c`; `test_level` compiles cleanly with `-std=gnu11 -Wall -Wextra -Wno-unused-parameter` and passes.

---

## Hard Blockers (All Must Be Fixed)

### Blocker 1 — Editor Aborts Immediately on Launch (`SIGABRT`)

Launching `editor` crashes inside Sokol's validation layer before frame 1:
```
[sg][error][id:280] VALIDATE_SHADERDESC_UNIFORMBLOCK_SIZE_MISMATCH:
    sg_shader_desc.uniform_blocks[].glsl_uniforms[]: size of uniform block members doesn't match uniform block size
[sg][panic][id:639] VALIDATION_FAILED: validation layer checks failed
ABORTING because of [panic]
```

**Root causes in `src/map_render.c` (fix every one):**
1. **Uniform block size mismatches:**
   - `player_shader` (`src/map_render.c:461-471`) sets `psd.uniform_blocks[0].size = sizeof bg_uniforms;` (`64` bytes = 4 `vec4`s) while declaring only **3** `vec4` uniforms (`u_canvas`, `u_player`, `u_flags` = `48` bytes). Set `.size = sizeof(float) * 12` (`48` bytes) and pass a `float[12]` buffer to `sg_apply_uniforms`!
   - `ref_shader` (`src/map_render.c:375-382`) has the same `64` vs `48` byte mismatch — **and must be deleted completely** (see Blocker 2).
2. **Missing vertex-stage uniform blocks on `mr.shader` (`VS`) and `mr.room_shader` (`ROOM_VS`):**
   - `VS` (`src/map_render.c:72-86`) and `ROOM_VS` (`src/map_render.c:173-184`) both declare `uniform vec4 u_canvas;` in the **vertex shader**, yet `sd.uniform_blocks[0]` and `rsd.uniform_blocks[0]` only register `SG_SHADERSTAGE_FRAGMENT`!
   - **Fix:** Register TWO uniform blocks on both `mr.shader` and `mr.room_shader`:
     - Slot `0`: `stage = SG_SHADERSTAGE_VERTEX`, `size = sizeof(float) * 4`, 1 uniform `u_canvas` (`SG_UNIFORMTYPE_FLOAT4`).
     - Slot `1`: `stage = SG_SHADERSTAGE_FRAGMENT`, `size = sizeof(float) * 16`, 4 uniforms `u_canvas`, `u_cam`, `u_vis`, `u_flags`.
     - Bind BOTH with `sg_apply_uniforms(0, &(sg_range){ cv, sizeof cv })` and `sg_apply_uniforms(1, &(sg_range){ frag_u, sizeof frag_u })`! (And remove unused `u_cam`/`u_vis`/`u_flags` declarations from `VS`.)
3. **Y-flipped fullscreen shaders (`BG_FS` and `PLAYER_FS`):**
   - In `BG_VS` and `PLAYER_VS`, `gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0)` maps `v_uv.y = 0` to the **bottom** of the OpenGL viewport and `v_uv.y = 1` to the **top**.
   - ImGui / `world_to_screen` uses `y = canvas.min.y` at the **top** and `y = canvas.max.y` at the **bottom**!
   - In `BG_FS` (`src/map_render.c:127`) and `PLAYER_FS` (`src/map_render.c:224`), you MUST flip Y:
     ```glsl
     vec2 screen_local = vec2(v_uv.x * u_canvas.z, (1.0 - v_uv.y) * u_canvas.w);
     vec2 screen = u_canvas.xy + screen_local;
     ```
   - Also double-check `PLAYER_FS` chevron orientation against `owner->player_heading` (`heading = 0` points **North / Up (`-y` screen)**, `heading = pi` points **South / Down (`+y` screen)**):
     ```glsl
     vec2 fwd   = vec2(sin(u_player.w), -cos(u_player.w));
     vec2 right = vec2(cos(u_player.w),  sin(u_player.w));
     vec2 q = vec2(dot(d, right), dot(d, fwd));
     ```
     Verify visually in a zoomed-in Xvfb screenshot that the chevron points in the exact heading direction and matches `docs/re2-overhaul/ref/ref_player_arrow.png`!
4. **Duplicate buffer leak (`src/map_render.c:305-316`):**
   - Remove the second duplicate `mr.staging = sg_make_buffer(&bd);` block.

---

### Blocker 2 — Delete the PNG Backdrop Cheat (`010d746`) & Actually Rebuild the 1F–3F Geometry

> **HARD RULE:** Do **NOT** load or render `docs/re2-overhaul/ref/aligned_*.png` (or any other raster map PNG) inside the editor! Every wall, room fill, door, stairwell, ladder, and blueprint grid line MUST be rendered procedurally by Sokol from the `.lvl` data.

**Why `010d746` is unacceptable:**
- Displaying the video screenshot PNG bakes in all exclamation `!` icons, typewriters, item boxes, club-door icons, and pre-colored red/blue rooms & doors from the video (directly violating *"Ignore all icons"*, *"keep them all white walls on black background"*, and *"Keep all doors white"*).
- Collision, nav, room picking, and door picking still run on the **old misaligned geometry** (`184/121/85` walls copied from `tools/rpd_base/`), so the player walks right through visible PNG walls and room/door clicks miss.
- `map_render_reference` (`src/map_render.c:667`) overwrites `mr.vis_cell[floor] = px_per_world` (`3.0` instead of `8.0`), corrupting `u_vis_tex` and `u_dist_tex` scaling by `2.67×`, and `REF_FS` ignores `u_vis_tex` so hidden cells cannot hide the PNG.
- `src/editor.c:5560-5561` also inverted normal vs. detail wall colors (`w->detail ? 0xdcdcd6 : 0xb4b4ae`, `w->detail ? 1.0f : 0.62f`) — normal walls must be bright `#dcdcd6` at `1.0f * alpha`, and detail walls `#b4b4ae` at `0.72f * alpha`.

**Required fixes:**
1. **Remove all reference-PNG rendering code:**
   - Delete `map_render_reference`, `REF_VS`, `REF_FS`, `mr.ref_*`, and `#include "../vendor/stb/stb_image.h"` from `src/map_render.{h,c}`.
   - Delete `e->reference_map` and `e->show_reference_walls` from `src/editor.c` so procedural walls, doors, rooms, stairs, ladders, and labels always render natively in Sokol.
   - Fix `src/editor.c:5560-5561` so normal walls draw `#dcdcd6` at `1.0f * alpha` and `detail` walls draw `#b4b4ae` at `0.72f * alpha`.
2. **Delete `tools/rpd_base/` and write a real procedural generator in `tools/build_rpd_levels.py`:**
   - Measure and encode the real RPD 1F, 2F, and 3F walls, alcoves, corridors, stepped notches (2F Main Hall south balcony wings), bookcase islands (2F Library), angled Main Hall north V-alcove & U-desk (`detail = 1`), doors, hidden archways, 9 stairwells, West Office 1F short steps, and 2 ladders directly from `docs/re2-overhaul/ref/grid_{1f,2f,3f}.png`, `ref/aligned_{1f,2f,3f}.png`, `ref/overview_3f_f081.png`, and `docs/re2-overhaul/measurements.json` (`wx = (px - 1280.0)/3.0`, `wy = (py - 1200.0)/3.0`).
   - Every `RoomRegion` on 1F, 2F, and 3F must decompose the **exact interior footprint** of that room or corridor into tight disjoint `Rect`s (no tiny label-sized squares on 3F, no spillover past walls!).
   - All rooms default to `ROOM_COLOR_NONE` (black), all visible doors default to `DOOR_COLOR_WHITE` (white), all `VisGrid` cells default to visible (`1`).
   - Place the default player marker in `1F Main Hall` (`wx ≈ 12, wy ≈ 68`, facing South `heading = pi`), and start the 3-floor set on `1F` by default (and load the sibling 3-floor set whether launched with no args, `--level levels/re2-library.lvl`, `--level levels/re2-library-1f.lvl`, or `--level levels/re2-library-2f.lvl`).
3. **Verify tight visual overlay alignment:**
   - Run `python3 tools/build_rpd_levels.py` and `python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check`.
   - Visually inspect `/tmp/re2-layout-check/overlay_{1f,2f,3f}.png` and refine coordinates in `tools/build_rpd_levels.py` until EVERY outer wall, room wall, corridor width, door, stairwell, ladder, and `RoomRegion` aligns closely with `docs/re2-overhaul/ref/aligned_{1f,2f,3f}.png`.
4. **Update `tools/verify_stair_smooth.sh` coordinates** to match the new pixel-accurate layout and verify every stairwell and ladder case passes.

---

### Blocker 3 — Per-Floor Visibility & Room Cross-Fade in Play Mode

- In `src/editor.c:5628-5634` and `src/map_render.c`, Play mode currently only renders rooms for `bg_floor` at `1.0f` and binds a single `vis_view[mr.bg_floor]` for all floors.
- **Fix:** During Play-mode cross-fade (`frac > 0.001f`), render `f_lo` (rooms + walls/doors) with `lo_a` bound to `vis_view[f_lo]` & `dist_view[f_lo]`, and `f_hi` (rooms + walls/doors) with `hi_a` bound to `vis_view[f_hi]` & `dist_view[f_hi]`, so both floors cross-fade smoothly AND respect each floor's own visibility grid!
- Also ensure `BG_FS` renders RE2's **dashed** blueprint grid with `+` intersection ticks (not solid continuous grid lines).

---

### Blocker 4 — Clean Up Stale Help Modal & Remaining Dead Onion Code

- Update `draw_help_modal` (`src/editor.c:4778-4861`) to document ONLY the streamlined editor (`1 Room Color`, `2 Door Color`, `3 Visibility`, `P Play mode`, `F Fit`, `C Recenter`, `Space Pause`, `Up/Down Floors`, `Ctrl+Z/Shift+Z Undo/Redo`, `Ctrl+S Save`, `Middle/Space+Drag Pan`, `Wheel Zoom`) — remove all references to `1 Select 2 Line 3 Rectangle 4 Door 5 Stairs 6 Label`, `Ctrl+C/V`, and `Onion skins`.
- Remove remaining dead `image_onion_*`, `MODAL_IMAGE`, `onion_floor`, `onion_alpha`, `store_onion_state`, `restore_onion_state`, and unused `player_image`/`player_view`/`player_sampler`/`player_sprite.h` plumbing from `src/editor.c`.

---

## Mandatory Verification Gate (Do NOT Skip!)

Before reporting completion, you MUST actually execute EVERY command below and visually inspect all outputs:

1. **Zero-warning builds** (`-std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter`) for both `test_level` and `editor`.
2. **Core unit tests:** `test_level` exits `0` with `ALL CORE TESTS PASSED` (including full 3-floor RPD global reachability across all rooms, all 9 stairwells, and both ladders).
3. **Layout fidelity check:**
   ```bash
   python3 tools/build_rpd_levels.py
   python3 docs/re2-overhaul/verify_rpd_layout.py /tmp/re2-layout-check
   ```
   Confirm `overlay_1f.png`, `overlay_2f.png`, and `overlay_3f.png` show tight procedural alignment to `aligned_{1f,2f,3f}.png` on every room, corridor, door, stairwell, and ladder.
4. **Smooth-walk + ladder verification:** `./tools/verify_stair_smooth.sh` exits `0` with all stairwell and ladder cases passing.
5. **Live Xvfb launch & visual screenshot check (MANDATORY — must NOT crash!):**
   - Launch `editor` under Xvfb (`tools/xvfb.sh`), verify **zero Sokol errors/panics/aborts**, and capture + inspect screenshots of:
     - **1F, 2F, and 3F default Edit mode:** crisp procedural white walls on `#040506` black, faint RE2 dashed blueprint grid, all doors white, **zero video icons**, stairs & ladders visible on 1F/2F/3F with proper side rails and climbing tread fade, clean non-overlapping floor cues, clean Left/Right panels.
     - **Colored rooms & doors:** Red (*Currently Searching*) and Blue (*Search Completed*) rooms with smooth Chamfer inner wall shadow vignette + White, Blue, and Red cased doors + live room hover highlight on uncolored rooms.
     - **Visibility masking:** Hidden cells dimmed & hatched immediately in Edit mode; pure-black clipped in Play mode (hiding grid, walls, rooms, doors, labels, and stair cues cleanly).
     - **Play mode close-up:** Crisp right-side-up RE2 golden V-chevron player arrow with `#181006` outline + smooth warm radial glow (matching `ref/ref_player_arrow.png`), clean RE2 crosshair + hollow ring cursor, visible room labels, and smooth `1.5F`/`2.5F` cross-fade.
