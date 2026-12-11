#include "editor.h"

#include "cimgui.h"
#include "geom.h"
#include "level.h"
#include "map_render.h"
#include "nav.h"
#include "player_sprite.h"
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_imgui.h"

#include <dirent.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <string.h>
#include <sys/stat.h>

/* PNG, JPEG, BMP, TGA, GIF, and the other stb formats are decoded in-process
   so the onion-skin image needs no external tool. */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "../vendor/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define PANEL_LEFT_W 190.0f
#define PANEL_RIGHT_W 300.0f
#define FLOOR_MAX 3
#define FLOOR_DEFAULT 2
static const char* FLOOR_LABELS[FLOOR_MAX] = { "1F", "2F", "3F" };
#define STATUS_H 24.0f
#define FIT_MARGIN 40.0f
#define HIT_TOL_PX 7.0f
/* The Door tool answers from farther away than a Select click, so hovering a
   wall is easy without pixel-perfect aim. */
#define DOOR_HOVER_PX 22.0f
#define CLOSE_TOL_PX 12.0f
#define DRAG_END_PX 8.0f
/* A click may wobble by a pixel or two. A drag gesture only starts applying
   snapped positions once the pointer has actually travelled this far, so a
   plain Select click never moves an off-grid object. */
#define DRAG_START_PX 4.0f
/* How close, in screen pixels, a dragged edge or vertex must come to another
   wall line or endpoint before it snaps to it. */
#define OBJECT_SNAP_PX 8.0f
/* A wall corner is a small target, so it answers a press from this close. */
#define SPAN_END_GRAB_PX 9.0f
#define VERTEX_GRAB_PX 7.0f
#define PLAYER_SPEED 55.0f
#define PLAYER_TURN_RATE 10.0f
#define PLAYER_RADIUS 3.2f
#define PLAYER_SPRITE_WORLD 5.5f
#define PLAYER_MAX_WAYPOINTS 32
/* Zoom 5.0 is the new 100 percent (the old 500 percent); the wheel can still
   move between ZOOM_MIN and ZOOM_MAX. */
#define ZOOM_MIN 0.15f
#define ZOOM_MAX 6.0f
#define ZOOM_100 5.0f
#define ZOOM_PERCENT_SCALE (100.0f / ZOOM_100)
/* With Snap off a rectangle only has to be big enough to make four real
   walls; the one-cell rule applies only when the grid is active. */
#define RECT_MIN_SIZE 1.0f
/* One look means a near-black canvas and white lines. A wall and a stair
   tread draw at the same faint alpha, and nothing is ever filled. */
#define CANVAS_BG 0x040404
#define WALL_COL 0x8b9097
#define WALL_NAV_COL 0xff79c6
#define WALL_ALPHA 70
#define PIVOT_COL 0xff79c6
#define DOOR_WHITE_COL 0xf2f2f2
#define LABEL_COL 0xe6e6e6
#define STAIR_COL 0xc8ccd2
#define ACCENT_COL 0x5aa0c8
#define SELECT_COL 0x5aa0c8
#define VERTEX_SELECT_COL 0xe0a33c
/* Dracula purple marks the live snap point while a tool draws. */
#define SNAP_DOT_COL 0xbd93f9
#define STAIR_FLIGHT_ENTRY_COL 0x8be9fd
/* A stairwell badge draws in Dracula green. */
#define STAIR_FLIGHT_LINE_COL 0x50fa7b
#define TEXT_COL 0xd9dadd
#define MUTED_COL 0x7f868e
#define ERROR_COL 0xd07373
#define PANEL_BG 0x16181c
#define WINDOW_BG 0x101114
#define FRAME_BG 0x1d2025
#define BORDER_COL 0x2a2e34
#define ACCENT_UI 0x4e7f9e

/* Six tools own the mouse, in this order and on keys 1 to 6. Select edits what
   is there, Line draws walls, Rectangle unions rectangles into outlines, Door
   places a door on a hovered wall, Stairs builds a procedural 3D stairwell, and
   Label places text. The tool is the only owner of which gesture a press
   starts, so there is no second mode flag to keep in sync. */
typedef enum {
    TOOL_ROOM_COLOR = 0,
    TOOL_DOOR_COLOR,
    TOOL_VISIBILITY,
    TOOL_COUNT,
} Tool;

/* Dormant legacy identifiers keep the not-yet-deleted gesture implementation
   compiling without being valid Editor.tool values. */

typedef enum {
    MODAL_NONE = 0,
    MODAL_OPEN,
    MODAL_SAVE_AS,
    MODAL_HELP,
    MODAL_IMAGE,
} Modal;

/* Which edge of a stair footprint a resize drag moves. The opposite edge stays
   fixed, so the drag only ever changes one extent. */
/* A play-mode destination on a floor that may not own the player. The marker
   is drawn on that floor only; the player still exists in exactly one Level. */
typedef struct {
    bool present;
    int floor;
    Vec2 pos;
    float z;
} CrossTarget;

/* A resolved start or goal endpoint in 3D: either on a walkable flat nav cell,
   or mid-stair along a procedural stairwell. */
typedef struct {
    Vec3 pos;      /* (x, y, z) */
    int floor;     /* nearest integer floor */
    int sw_ref;    /* -1 on flat floor, else owner_floor * LEVEL_MAX_STAIRWELLS + idx */
    float sw_s;    /* normalized progress [0, 1] when sw_ref >= 0 */
    int nav_cell;  /* open nav cell on floor, or -1 */
} RouteEndpoint3D;

/* Active cross-floor walk state. Floor switches happen deterministically from
   the per-point floor tags stored in Editor.player_path_floor[]. */
typedef struct {
    bool active;
    int transition_count;
    int transitions_done;
} CrossRoute;



typedef struct {
    Vec2 center;
    float zoom;
} Camera;

#define STAIRWELL_REF_MAX (FLOOR_MAX * LEVEL_MAX_STAIRWELLS)

struct Editor {
    Level level;
    /* The three reference floors live side by side. The active floor is
       e->level so every editing path keeps using one document; switching
       copies it into its slot and loads the target slot. History is kept per
       floor, so undo never crosses a floor. */
    Level floor_levels[FLOOR_MAX];
    History floor_history[FLOOR_MAX];
    char floor_paths[FLOOR_MAX][512];
    bool floor_loaded[FLOOR_MAX];
    int floor_count;
    int floor_index;
    /* Detached copies of selected objects. The clipboard owns no floor
       document, player, or onion state, so switching floors leaves it intact
       and paste can land on any floor. */
    Level clipboard;
    int clipboard_floor;
    /* The floor drawn as an onion skin under the active level. One at most;
       -1 hides it. onion_alpha scales every onion line's opacity. */
    int onion_floor;
    float onion_alpha;
    /* One external image can be skinned under the active floor at the same
       time as the floor skin. The image is fitted to the floor bounds. */
    bool image_onion_on;
    float image_onion_alpha;
    /* Transform relative to the aspect-fit rectangle: world offset and a
       uniform scale about the image centre. */
    Rect image_onion_fit;
    Vec2 image_onion_offset;
    float image_onion_scale;
    bool image_onion_edit;
    bool image_onion_dragging;
    Vec2 image_onion_drag_last;
    bool image_onion_scaling;
    int image_onion_scale_corner;
    Vec2 image_onion_scale_anchor;
    Vec2 image_onion_scale_center;
    float image_onion_scale_start;
    Vec2 image_onion_pivot;
    bool image_onion_pivot_custom;
    bool image_onion_pivot_dragging;
    char image_onion_path[512];
    int image_onion_w;
    int image_onion_h;
    sg_image image_onion_image;
    sg_view image_onion_view;
    sg_sampler image_onion_sampler;
    ImTextureID image_onion_texture;
    /* A replaced texture stays alive until the next frame, after the draw
       list recorded with it has been submitted. */
    sg_image image_onion_retired_image;
    sg_view image_onion_retired_view;
    /* Which floor owns the single player marker. The marker lives only in
       that floor's Level, so viewing another floor never shows the player. */
    int player_floor;
    /* Continuous 3D elevation of the player and, when on a stairwell, which
       one and how far along it. view_manual_floor says the user clicked a
       floor tab in play mode, so the camera shows that floor cleanly instead
       of following the player's cross-fade. */
    float player_z;
    int player_sw_ref;
    float player_sw_s;
    /* Last whole floor announced by a stair milestone, or -1 while the
       player is mid-stair and the next whole floor should announce. */
    int player_announced_floor;
    bool view_manual_floor;
    Camera camera;
    Rect canvas;
    float menu_height;
    float display_w;
    float display_h;

    Tool tool;
    RoomColor room_brush;
    DoorColor door_brush;
    bool vis_show_cells;
    int vis_brush;
    int vis_mode; /* 0 brush, 1 room */
    bool preview_hidden;
    bool block_hidden_nav;
    bool show_reference_walls;
    bool reference_map;
    bool vis_box_active;
    bool vis_box_inverse;
    bool vis_paint_active;
    bool vis_paint_inverse;
    bool vis_paint_dirty;
    Vec2 vis_box_start;
    Vec2 vis_box_cur;
    /* The wall sections Select marked to cut. It sits beside the selection
       instead of inside it, so selecting, reshaping, and cutting never share
       a flag. Per wall the intervals are ordered and disjoint, so Delete cuts
       each marked piece once. */
    bool fit_pending;
    bool pan_active;

    float grid_size;
    float grid_alpha;
    float grid_color[3];
    bool snap;
    bool snap_objects;
    bool show_grid;
    /* Creation settings for the next object, shown only by the tool that
       uses them. */
    float door_width;
    float label_size;
    bool tool_locked;
    StairsDir stair_dir;
    int stair_steps;
    bool stair_flip;
    StairFade stair_fade;
    float stair_min_alpha;
    float stair_max_alpha;
    /* Procedural Stairs tool settings. */
    bool stair_chain_mode;
    int stair_from_floor;
    int stair_to_floor;
    StairwellPreset stair_preset;
    StairClimbDir stair_climb;
    bool stair_turn_right;
    int stair_well_steps;
    float stair_landing_depth;

    char current_path[512];
    char path_buf[512];
    char image_path_buf[512];
    char status[512];
    bool status_error;
    Modal modal;
    Modal request_modal;
    bool path_focus;
    char modal_error[512];

    char label_buf[LEVEL_LABEL_LEN];
    bool label_buf_ready;
    bool focus_label_input;

    Vec2 cursor_world;
    bool cursor_valid;

    /* Runtime player state: one marker in the level, an A* grid over the
       walls, and the current path. */
    bool play_mode;
    /* Play-mode debugging reveals the editor-only stair flight guides. D
       toggles it while play mode is active. */
    bool play_debug;
    /* Space freezes the player and any cross-floor route without clearing the
       path, target, or waypoints. */
    bool paused;
    bool player_place_pending;
    bool nav_ready;
    NavGrid nav;
    /* Per-floor nav cache. Building a grid walks every wall, so a tab switch
       or a Link handoff copies a built grid instead of rebuilding the map.
       The cache is geometry-only: the player seed is cleared while building,
       so it does not churn as the marker moves. Edits invalidate the floor. */
    NavGrid floor_nav[FLOOR_MAX];
    bool floor_nav_valid[FLOOR_MAX];
    Vec2 player_path[NAV_MAX_PATH];
    /* Parallel elevation and stairwell reference per player_path point, so a
       cross-floor route carries continuous z and knows which 3D volume each
       point belongs to. */
    float player_path_z[NAV_MAX_PATH];
    int player_path_floor[NAV_MAX_PATH];
    int player_path_sw[NAV_MAX_PATH];
    int player_path_count;
    CrossTarget cross_target;
    CrossRoute cross_route;
    Vec2 player_waypoints[PLAYER_MAX_WAYPOINTS];
    float player_waypoint_z[PLAYER_MAX_WAYPOINTS];
    int player_waypoint_floors[PLAYER_MAX_WAYPOINTS];
    unsigned player_waypoint_colors[PLAYER_MAX_WAYPOINTS];
    unsigned waypoint_rng;
    bool show_nav_cells;
    int player_waypoint_count;
    int player_path_index;
    bool player_moving;
    bool player_pivot;
    bool follow_player;
    bool camera_pan_active;
    Vec2 camera_pan_target;
    bool camera_zoom_active;
    float camera_zoom_target;
    Vec2 preview_path[NAV_MAX_PATH];
    float preview_z[NAV_MAX_PATH];
    int preview_floors[NAV_MAX_PATH];
    int preview_count;
    int preview_start;
    int preview_goal;
    int preview_wp_count;
    /* Cross-floor hover preview: the viewed floor and its target cell. */
    bool preview_cross;
    int preview_floor;
    Vec2 preview_target;
    sg_image player_image;
    sg_view player_view;
    sg_sampler player_sampler;
    ImTextureID player_texture;
};

static const char* TOOL_NAMES[TOOL_COUNT] = {
    "Room Color", "Door Color", "Visibility",
};

static const char* TOOL_HINTS[TOOL_COUNT] = {
    "click a room to set its color; right-click resets",
    "click a door to set its color; right-click cycles",
    "paint hidden/loaded cells; brush, box, or room mode",
};
static bool save_all_floors(Editor* e);
static bool enter_floor(Editor* e, int index);
static Level* player_move_level(Editor* e);
static Level* level_for_floor(Editor* e, int floor);
static const Level* level_for_floor_const(const Editor* e, int floor);
static void clear_cross_route(Editor* e);
static void clear_cross_target(Editor* e);
static bool start_cross_route(Editor* e);
static bool resolve_endpoint_3d(Editor* e, float view_z, Vec2 world,
                                bool is_start, RouteEndpoint3D* out);
static bool plan_route_between(Editor* e, RouteEndpoint3D start,
                               RouteEndpoint3D goal, Vec2* points, float* zs,
                               int* sws, int* out_count);
static bool plan_route_to(Editor* e, RouteEndpoint3D start,
                          RouteEndpoint3D goal, Vec2* points, float* zs,
                          int* out_sw, int* out_count, int* out_transitions);
static int build_waypoint_path(Editor* e, bool has_extra, Vec3 extra_pos,
                               Vec2* out, float* out_z, int* out_sw, int max,
                               bool* out_cross);
static void enforce_single_player(Editor* e, int keep_floor);
static float screen_dist(ImVec2 a, ImVec2 b);
static void stair_transition_message(char* out, size_t cap, int from_floor,
                                     int to_floor);
static int sw_ref(int owner_floor, int idx);
static ImU32 col32(unsigned rgb) {
    return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
}
static ImU32 col32a(unsigned rgb, unsigned alpha) {
    return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, alpha);
}

static ImVec4 v4c(unsigned rgb, float alpha) {
    return (ImVec4){
        ((rgb >> 16) & 0xff) / 255.0f,
        ((rgb >> 8) & 0xff) / 255.0f,
        (rgb & 0xff) / 255.0f,
        alpha,
    };
}

/* The runtime trace is test-only. tools/verify_stair_smooth.sh sets
   INK_TRACE_PLAYER to read the player state from stderr, and INK_REPRO_CROSS
   to start one fixed cross-floor walk without a mouse click.
   INK_REPRO_TARGET and INK_REPRO_ZOOM override that walk for the path harness
   and the video. All of them are off in a normal run. */
static bool trace_player_on(void) {
    static int on = -1;
    if (on < 0) {
        const char* v = getenv("INK_TRACE_PLAYER");
        on = v && v[0] ? 1 : 0;
    }
    return on == 1;
}

static void set_status(Editor* e, bool error, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->status, sizeof e->status, fmt, ap);
    va_end(ap);
    e->status_error = error;
    if (trace_player_on()) fprintf(stderr, "STATUS %s\n", e->status);
}

static Level* level_for_floor(Editor* e, int floor);

/* Build or reuse the nav grid for one loaded floor. The grid is cached because
   a build walks every wall and span; switching floors or handing the player
   through a Link only copies the finished grid. The player marker is cleared
   for the build, so one cache entry serves every player position.
   nav_build snaps each floor's origin to a cell multiple, so every floor uses
   the same world cell centres while a smaller floor keeps a smaller, faster
   grid. */
/* Rails for every stairwell flight that crosses the given floor elevation,
   including flights owned by a stairwell stored on another floor's Level.
   This is what keeps flat-floor A* from cutting sideways across an open-plan
   upper flight. */
static int stairwell_floor_rails(const Editor* e, int floor, Vec2 rails[][2],
                                 int n, int max) {
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (sw->low_floor > floor || sw->high_floor < floor) continue;
            for (int k = 0; k < sw->flight_count && n + 2 <= max; k++) {
                /* nav's stair_rails() already adds the entry flight's rails
                   for records stored on this floor. */
                if (f == floor && k == 0) continue;
                const StairwellFlight* fl = &sw->flights[k];
                if ((float)floor + 1e-3f < fl->z_low ||
                    (float)floor - 1e-3f > fl->z_high) {
                    continue;
                }
                Rect r = fl->rect;
                if (stairwell_flight_is_horizontal(fl->dir)) {
                    rails[n][0] = v2(r.min.x, r.min.y);
                    rails[n][1] = v2(r.max.x, r.min.y);
                    n++;
                    rails[n][0] = v2(r.min.x, r.max.y);
                    rails[n][1] = v2(r.max.x, r.max.y);
                    n++;
                } else {
                    rails[n][0] = v2(r.min.x, r.min.y);
                    rails[n][1] = v2(r.min.x, r.max.y);
                    n++;
                    rails[n][0] = v2(r.max.x, r.min.y);
                    rails[n][1] = v2(r.max.x, r.max.y);
                    n++;
                }
            }
        }
    }
    return n;
}

static NavGrid* cached_floor_nav(Editor* e, int floor) {
    if (floor < 0 || floor >= FLOOR_MAX || floor >= e->floor_count) return NULL;
    Level* level = level_for_floor(e, floor);
    if (!level) return NULL;
    if (!e->floor_nav_valid[floor]) {
        Vec2 extra[NAV_MAX_EXTRA_RAILS][2];
        int extra_count = stairwell_floor_rails(e, floor, extra, 0,
                                                NAV_MAX_EXTRA_RAILS);
        bool player_present = level->player_present;
        level->player_present = false;
        bool ok = nav_build_with_rails_ex(
            &e->floor_nav[floor], level, NAV_CELL_SIZE, PLAYER_RADIUS, extra,
            extra_count, e->block_hidden_nav);
        level->player_present = player_present;
        e->floor_nav_valid[floor] = ok;
    }
    if (!e->floor_nav_valid[floor]) return NULL;
    /* The active Level lives in e->level and is swapped on a floor change, so
     refresh the grid's document pointer before every use. */
    e->floor_nav[floor].level = level;
    return &e->floor_nav[floor];
}

/* Make e->nav match the active floor without rebuilding a cached grid. */
static bool ensure_nav(Editor* e) {
    if (e->nav_ready) return true;
    const NavGrid* nav = cached_floor_nav(e, e->floor_index);
    if (!nav) return false;
    e->nav = *nav;
    e->nav_ready = true;
    return true;
}

static void invalidate_nav(Editor* e, int floor) {
    if (floor >= 0 && floor < FLOOR_MAX) e->floor_nav_valid[floor] = false;
    if (floor == e->floor_index) e->nav_ready = false;
}

/* A stairwell contributes rails to every floor it spans, even though the
   record lives on its low floor. Invalidate the whole range after edits. */
static void invalidate_stairwell_range(Editor* e, int low, int high) {
    for (int f = low; f <= high && f < FLOOR_MAX; f++) {
        if (f >= 0 && f < e->floor_count && e->floor_loaded[f]) {
            invalidate_nav(e, f);
        }
    }
}

static void invalidate_floor_stairwell_nav(Editor* e, int floor) {
    const Level* lv = level_for_floor_const(e, floor);
    if (!lv) return;
    for (int i = 0; i < lv->stairwell_count; i++) {
        invalidate_stairwell_range(e, lv->stairwells[i].low_floor,
                                   lv->stairwells[i].high_floor);
    }
}

static void invalidate_all_nav(Editor* e) {
    for (int i = 0; i < FLOOR_MAX; i++) e->floor_nav_valid[i] = false;
    e->nav_ready = false;
}

static void commit(Editor* e, const char* message) {
    invalidate_nav(e, e->floor_index);
    invalidate_floor_stairwell_nav(e, e->floor_index);
    history_commit(&e->floor_history[e->floor_index], &e->level);
    if (message && message[0]) set_status(e, false, "%s", message);
}

/* Restore every loaded floor to its committed snapshot. A drag can mutate an
   off-floor stairwell while another floor is viewed, so Esc and a tool switch
   must roll back all of them, not just the active document. */
#define sel_clear(e) ((void)0)
#define sel_prune(e) ((void)0)
#define span_clear(e) ((void)0)

static int sw_ref(int owner_floor, int idx) {
    return owner_floor * LEVEL_MAX_STAIRWELLS + idx;
}

static float screen_dist(ImVec2 a, ImVec2 b) {
    float dx = a.x - b.x, dy = a.y - b.y;
    return sqrtf(dx * dx + dy * dy);
}

static int sw_ref_floor(int ref) {
    return ref / LEVEL_MAX_STAIRWELLS;
}

static int sw_ref_index(int ref) {
    return ref % LEVEL_MAX_STAIRWELLS;
}

static const Level* level_for_floor_const(const Editor* e, int floor) {
    if (floor < 0 || floor >= e->floor_count || floor >= FLOOR_MAX ||
        !e->floor_loaded[floor]) {
        return NULL;
    }
    return floor == e->floor_index ? &e->level : &e->floor_levels[floor];
}

/* The floor document for an absolute floor index. The active floor lives in
   Editor.level, so that one must be returned by its live pointer. */
static Level* level_for_floor(Editor* e, int floor) {
    if (floor < 0 || floor >= e->floor_count || floor >= FLOOR_MAX ||
        !e->floor_loaded[floor]) {
        return NULL;
    }
    return floor == e->floor_index ? &e->level : &e->floor_levels[floor];
}

static const Stairwell* stairwell_by_ref_const(const Editor* e, int ref) {
    if (ref < 0 || ref >= STAIRWELL_REF_MAX) return NULL;
    int f = sw_ref_floor(ref);
    int idx = sw_ref_index(ref);
    const Level* lv = level_for_floor_const(e, f);
    if (!lv || idx < 0 || idx >= lv->stairwell_count) return NULL;
    return &lv->stairwells[idx];
}

static bool stairwell_visible_on(const Stairwell* sw, int floor) {
    return sw && sw->low_floor <= floor && floor <= sw->high_floor;
}

static Rect stairwell_bounds(const Stairwell* sw) {
    Rect b = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    bool has = false;
    for (int k = 0; k < sw->flight_count; k++) {
        Rect r = sw->flights[k].rect;
        if (!has) {
            b = r;
            has = true;
        } else {
            b.min.x = fminf(b.min.x, r.min.x);
            b.min.y = fminf(b.min.y, r.min.y);
            b.max.x = fmaxf(b.max.x, r.max.x);
            b.max.y = fmaxf(b.max.y, r.max.y);
        }
    }
    for (int k = 0; k < sw->landing_count; k++) {
        Rect r = sw->landings[k].rect;
        if (!has) {
            b = r;
            has = true;
        } else {
            b.min.x = fminf(b.min.x, r.min.x);
            b.min.y = fminf(b.min.y, r.min.y);
            b.max.x = fmaxf(b.max.x, r.max.x);
            b.max.y = fmaxf(b.max.y, r.max.y);
        }
    }
    return b;
}

/* Nearest integer floor for a continuous elevation. */
static int floor_of_z(const Editor* e, float z) {
    int floor = (int)floorf(z + 0.5f);
    int hi = e->floor_count > 0 ? e->floor_count - 1 : 0;
    if (floor < 0) floor = 0;
    if (floor > hi) floor = hi;
    return floor;
}

/* The elevation the canvas is actually showing. While the view follows the
   player this is the continuous player_z, not the nearest whole floor. */
static float current_view_z(const Editor* e) {
    if (e->play_mode && !e->view_manual_floor && e->player_floor >= 0 &&
        e->floor_index == e->player_floor) {
        return e->player_z;
    }
    return (float)e->floor_index;
}

static bool file_exists(const char* path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static Vec2 screen_to_world(const Editor* e, ImVec2 p) {
    float cx = (e->canvas.min.x + e->canvas.max.x) * 0.5f;
    float cy = (e->canvas.min.y + e->canvas.max.y) * 0.5f;
    float z = e->camera.zoom > 0.0001f ? e->camera.zoom : 1.0f;
    return v2(e->camera.center.x + (p.x - cx) / z,
              e->camera.center.y + (p.y - cy) / z);
}

static ImVec2 world_to_screen(const Editor* e, Vec2 p) {
    float cx = (e->canvas.min.x + e->canvas.max.x) * 0.5f;
    float cy = (e->canvas.min.y + e->canvas.max.y) * 0.5f;
    return (ImVec2){
        cx + (p.x - e->camera.center.x) * e->camera.zoom,
        cy + (p.y - e->camera.center.y) * e->camera.zoom,
    };
}

/* ImGui reports the pointer as -FLT_MAX when it has none, which is what a focus
   loss does. That is not a world position, so treat it as "no pointer". */
static bool mouse_available(ImVec2 p) {
    return isfinite(p.x) && isfinite(p.y) &&
           p.x > -0.5f * FLT_MAX && p.y > -0.5f * FLT_MAX;
}

/* Capture the aspect-fit rectangle once, when the image is loaded. Recomputing
   it from live level bounds would move the skin whenever drawing expands the
   map. */
static Rect compute_image_onion_fit(const Editor* e, int iw, int ih) {
    float fw = (float)iw;
    float fh = (float)ih;
    Rect b = level_bounds(&e->level);
    float bw = b.max.x - b.min.x;
    float bh = b.max.y - b.min.y;
    if (bw < 1.0f || bh < 1.0f) {
        /* An empty level has no bounds to fit into; show native pixels. */
        Vec2 c = e->camera.center;
        return (Rect){ v2(c.x - fw * 0.5f, c.y - fh * 0.5f),
                       v2(c.x + fw * 0.5f, c.y + fh * 0.5f) };
    }
    float aspect = fw / fh;
    float dw = bw;
    float dh = bh;
    if (bw / bh > aspect) {
        dw = bh * aspect;
    } else {
        dh = bw / aspect;
    }
    Vec2 c = v2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f);
    return (Rect){ v2(c.x - dw * 0.5f, c.y - dh * 0.5f),
                   v2(c.x + dw * 0.5f, c.y + dh * 0.5f) };
}

static Rect image_onion_rect(const Editor* e) {
    return e->image_onion_fit;
}

/* The transformed image rectangle after offset and uniform scale. */
static Rect image_onion_visible_rect(const Editor* e) {
    Rect base = image_onion_rect(e);
    float scale = e->image_onion_scale;
    Vec2 base_center = v2((base.min.x + base.max.x) * 0.5f,
                          (base.min.y + base.max.y) * 0.5f);
    Vec2 center = v2_add(base_center, e->image_onion_offset);
    float hw = (base.max.x - base.min.x) * 0.5f * scale;
    float hh = (base.max.y - base.min.y) * 0.5f * scale;
    return (Rect){ v2(center.x - hw, center.y - hh),
                   v2(center.x + hw, center.y + hh) };
}

/* Corner order: top-left, top-right, bottom-right, bottom-left. */
static const int IMAGE_CORNER_SX[4] = { -1, 1, 1, -1 };
static const int IMAGE_CORNER_SY[4] = { -1, -1, 1, 1 };

static int image_onion_corner_at(const Editor* e, ImVec2 mouse, float tol) {
    Rect r = image_onion_visible_rect(e);
    ImVec2 corners[4] = {
        world_to_screen(e, r.min),
        world_to_screen(e, v2(r.max.x, r.min.y)),
        world_to_screen(e, r.max),
        world_to_screen(e, v2(r.min.x, r.max.y)),
    };
    int best = -1;
    float best_dist = tol;
    for (int i = 0; i < 4; i++) {
        float d = screen_dist(mouse, corners[i]);
        if (d <= best_dist) {
            best = i;
            best_dist = d;
        }
    }
    return best;
}

static Vec2 image_onion_center(const Editor* e) {
    Rect r = image_onion_visible_rect(e);
    return v2((r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f);
}

/* The pivot is attached to the image centre until the user Ctrl-drags it. */
static Vec2 image_onion_pivot_point(const Editor* e) {
    return e->image_onion_pivot_custom ? e->image_onion_pivot
                                       : image_onion_center(e);
}

static void begin_image_onion_scale(Editor* e, int corner) {
    Rect r = image_onion_visible_rect(e);
    Vec2 center = v2((r.min.x + r.max.x) * 0.5f,
                     (r.min.y + r.max.y) * 0.5f);
    float hw = (r.max.x - r.min.x) * 0.5f;
    float hh = (r.max.y - r.min.y) * 0.5f;
    Vec2 corner_pos =
        v2(center.x + IMAGE_CORNER_SX[corner] * hw,
           center.y + IMAGE_CORNER_SY[corner] * hh);
    Vec2 from_pivot = v2_sub(corner_pos, image_onion_pivot_point(e));
    if (v2_len(from_pivot) < 0.001f) {
        set_status(e, true, "Move the pivot away from the corner to scale");
        return;
    }
    e->image_onion_scale_corner = corner;
    e->image_onion_scale_center = center;
    e->image_onion_scale_anchor = from_pivot;
    e->image_onion_scale_start = e->image_onion_scale;
    e->image_onion_scaling = true;
    e->image_onion_dragging = false;
    set_status(e, false, "Drag the corner to scale around the pivot");
}

static void update_image_onion_scale(Editor* e, Vec2 pointer) {
    if (!e->image_onion_scaling) return;
    Vec2 arm = e->image_onion_scale_anchor;
    float len2 = v2_dot(arm, arm);
    if (len2 < 0.000001f) return;
    Vec2 pivot = image_onion_pivot_point(e);
    Vec2 from_pivot = v2_sub(pointer, pivot);
    float ratio = v2_dot(from_pivot, arm) / len2;
    if (!isfinite(ratio) || ratio <= 0.001f) return;
    float scale = clampf(e->image_onion_scale_start * ratio, 0.05f, 20.0f);
    float applied = scale / e->image_onion_scale_start;
    Vec2 center = v2_add(
        pivot, v2_scale(v2_sub(e->image_onion_scale_center, pivot),
                        applied));
    Rect base = image_onion_rect(e);
    Vec2 base_center = v2((base.min.x + base.max.x) * 0.5f,
                          (base.min.y + base.max.y) * 0.5f);
    e->image_onion_scale = scale;
    e->image_onion_offset = v2_sub(center, base_center);
}

static void scale_image_onion_about(Editor* e, Vec2 pivot, float factor) {
    float old_scale = e->image_onion_scale;
    float next_scale = clampf(old_scale * factor, 0.05f, 20.0f);
    if (fabsf(next_scale - old_scale) < 0.00001f) return;
    Rect base = image_onion_rect(e);
    Vec2 base_center = v2((base.min.x + base.max.x) * 0.5f,
                          (base.min.y + base.max.y) * 0.5f);
    Vec2 center = v2_add(base_center, e->image_onion_offset);
    float ratio = next_scale / old_scale;
    e->image_onion_offset = v2_add(
        e->image_onion_offset,
        v2_scale(v2_sub(pivot, center), 1.0f - ratio));
    e->image_onion_scale = next_scale;
}

static const char* path_leaf(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static void flush_retired_image_onion(Editor* e) {
    if (e->image_onion_retired_view.id) {
        sg_destroy_view(e->image_onion_retired_view);
        e->image_onion_retired_view = (sg_view){ 0 };
    }
    if (e->image_onion_retired_image.id) {
        sg_destroy_image(e->image_onion_retired_image);
        e->image_onion_retired_image = (sg_image){ 0 };
    }
}

static void retire_image_onion(Editor* e) {
    flush_retired_image_onion(e);
    e->image_onion_retired_view = e->image_onion_view;
    e->image_onion_retired_image = e->image_onion_image;
    e->image_onion_view = (sg_view){ 0 };
    e->image_onion_image = (sg_image){ 0 };
    e->image_onion_texture = 0;
}

static void release_image_onion(Editor* e) {
    retire_image_onion(e);
    flush_retired_image_onion(e);
    e->image_onion_w = 0;
    e->image_onion_h = 0;
    e->image_onion_path[0] = '\0';
    e->image_onion_on = false;
    e->image_onion_edit = false;
    e->image_onion_dragging = false;
    e->image_onion_scaling = false;
    e->image_onion_pivot_dragging = false;
    e->image_onion_pivot = v2(0.0f, 0.0f);
    e->image_onion_pivot_custom = false;
    e->image_onion_offset = v2(0.0f, 0.0f);
    e->image_onion_scale = 1.0f;
    e->image_onion_fit = (Rect){ v2(0.0f, 0.0f), v2(0.0f, 0.0f) };
}

static void reset_onion_editor(Editor* e) {
    /* New and Open run after the frame has recorded its draw list, so defer
       the old texture by one frame instead of deleting it immediately. */
    retire_image_onion(e);
    e->image_onion_texture = 0;
    e->image_onion_w = 0;
    e->image_onion_h = 0;
    e->image_onion_path[0] = '\0';
    e->image_onion_on = false;
    e->image_onion_edit = false;
    e->image_onion_dragging = false;
    e->image_onion_scaling = false;
    e->image_onion_pivot_dragging = false;
    e->image_onion_pivot = v2(0.0f, 0.0f);
    e->image_onion_pivot_custom = false;
    e->image_onion_offset = v2(0.0f, 0.0f);
    e->image_onion_scale = 1.0f;
    e->image_onion_fit = (Rect){ v2(0.0f, 0.0f), v2(0.0f, 0.0f) };
    e->image_onion_alpha = 0.35f;
    e->onion_floor = -1;
    e->onion_alpha = 0.25f;
    e->image_path_buf[0] = '\0';
    e->modal_error[0] = '\0';
}

/* Decode a file and add its texture. The caller decides when to retire the
   previous image, so loading a saved floor does not keep stale resources. */
static bool upload_image_texture(Editor* e, const char* path, sg_image* out_image,
                                 sg_view* out_view, int* out_width,
                                 int* out_height) {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* pixels = stbi_load(path, &width, &height, &channels, 4);
    if (!pixels) {
        const char* why = stbi_failure_reason();
        snprintf(e->modal_error, sizeof e->modal_error, "Could not load %s: %s",
                 path, why ? why : "unknown image error");
        set_status(e, true, "%s", e->modal_error);
        return false;
    }
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192) {
        stbi_image_free(pixels);
        snprintf(e->modal_error, sizeof e->modal_error,
                 "Image is too large (maximum 8192 by 8192)");
        set_status(e, true, "%s", e->modal_error);
        return false;
    }

    sg_image_desc image_desc = { 0 };
    image_desc.width = width;
    image_desc.height = height;
    image_desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    image_desc.data.ptr = pixels;
    image_desc.data.size = (size_t)width * (size_t)height * 4u;
    sg_image image = sg_make_image(&image_desc);
    stbi_image_free(pixels);
    if (!image.id || sg_query_image_state(image) == SG_RESOURCESTATE_FAILED) {
        if (image.id) sg_destroy_image(image);
        snprintf(e->modal_error, sizeof e->modal_error,
                 "Could not upload the image texture");
        set_status(e, true, "%s", e->modal_error);
        return false;
    }
    sg_view_desc view_desc = { 0 };
    view_desc.texture.image = image;
    sg_view view = sg_make_view(&view_desc);
    if (!view.id) {
        sg_destroy_image(image);
        snprintf(e->modal_error, sizeof e->modal_error,
                 "Could not create the image texture view");
        set_status(e, true, "%s", e->modal_error);
        return false;
    }
    *out_image = image;
    *out_view = view;
    *out_width = width;
    *out_height = height;
    return true;
}

static void apply_texture(Editor* e, sg_image image, sg_view view, int width,
                          int height) {
    e->image_onion_image = image;
    e->image_onion_view = view;
    e->image_onion_texture = (ImTextureID)simgui_imtextureid_with_sampler(
        e->image_onion_view, e->image_onion_sampler);
    e->image_onion_w = width;
    e->image_onion_h = height;
}

/* Copy the live editor fields into the active floor document. Called before a
   save and before another floor's document replaces it. */
static void store_onion_state(Editor* e) {
    OnionSkin* o = &e->level.onion;
    o->image_present = e->image_onion_path[0] != '\0';
    snprintf(o->image_path, sizeof o->image_path, "%s", e->image_onion_path);
    o->image_show = e->image_onion_on;
    o->image_alpha = e->image_onion_alpha;
    o->image_offset = e->image_onion_offset;
    o->image_scale = e->image_onion_scale;
    o->image_fit = e->image_onion_fit;
    o->image_pivot = e->image_onion_pivot;
    o->image_pivot_set = e->image_onion_pivot_custom;
    o->floor_index = e->onion_floor;
    o->floor_alpha = e->onion_alpha;
}

/* Load the active floor's overlay fields, replacing any image texture. */
static void restore_onion_state(Editor* e) {
    OnionSkin* o = &e->level.onion;
    retire_image_onion(e);
    e->image_onion_texture = 0;
    e->image_onion_w = 0;
    e->image_onion_h = 0;
    e->image_onion_path[0] = '\0';
    e->image_onion_on = o->image_show;
    e->image_onion_alpha = clampf(o->image_alpha, 0.05f, 1.0f);
    e->image_onion_offset = o->image_offset;
    e->image_onion_scale = clampf(o->image_scale, 0.05f, 20.0f);
    e->image_onion_fit = o->image_fit;
    e->onion_floor = o->floor_index;
    if (e->onion_floor < 0 || e->onion_floor >= e->floor_count) {
        e->onion_floor = -1;
    }
    e->onion_alpha = clampf(o->floor_alpha, 0.05f, 1.0f);
    e->image_onion_dragging = false;
    e->image_onion_scaling = false;
    e->image_onion_pivot_dragging = false;
    e->image_onion_edit = false;
    if (o->image_pivot_set) {
        e->image_onion_pivot = o->image_pivot;
        e->image_onion_pivot_custom = true;
    } else {
        e->image_onion_pivot = image_onion_center(e);
        e->image_onion_pivot_custom = false;
    }
    if (!o->image_present || !o->image_path[0]) return;
    snprintf(e->image_onion_path, sizeof e->image_onion_path, "%s",
             o->image_path);
    sg_image image;
    sg_view view;
    int width = 0;
    int height = 0;
    if (upload_image_texture(e, o->image_path, &image, &view, &width, &height)) {
        apply_texture(e, image, view, width, height);
    } else {
        /* Keep the saved path so the state can be saved again, but there is
           no texture to draw. */
        e->modal_error[0] = '\0';
    }
}

bool editor_load_onion_image(Editor* e, const char* path) {
    if (!e || !path || !path[0]) return false;
    sg_image image;
    sg_view view;
    int width = 0;
    int height = 0;
    if (!upload_image_texture(e, path, &image, &view, &width, &height)) {
        return false;
    }
    retire_image_onion(e);
    apply_texture(e, image, view, width, height);
    e->image_onion_fit = compute_image_onion_fit(e, width, height);
    e->image_onion_offset = v2(0.0f, 0.0f);
    e->image_onion_scale = 1.0f;
    e->image_onion_dragging = false;
    e->image_onion_scaling = false;
    e->image_onion_pivot_dragging = false;
    e->image_onion_pivot =
        v2((e->image_onion_fit.min.x + e->image_onion_fit.max.x) * 0.5f,
           (e->image_onion_fit.min.y + e->image_onion_fit.max.y) * 0.5f);
    e->image_onion_pivot_custom = false;
    snprintf(e->image_onion_path, sizeof e->image_onion_path, "%s", path);
    e->image_onion_on = true;
    e->image_path_buf[0] = '\0';
    snprintf(e->image_path_buf, sizeof e->image_path_buf, "%s", path);
    e->modal_error[0] = '\0';
    set_status(e, false, "Image onion %s (%d x %d)", path_leaf(path), width,
               height);
    return true;
}

/* A native picker is optional; the path field in the modal always works. */
static bool pick_image_path(char* out, size_t cap) {
#if defined(__linux__)
    const char* command =
        "zenity --file-selection --title='Choose an onion-skin image' "
        "--file-filter='Images | *.png *.jpg *.jpeg *.bmp *.tga *.gif *.psd *.hdr' "
        "2>/dev/null";
    FILE* pipe = popen(command, "r");
    if (!pipe) return false;
    char buffer[512];
    size_t n = fread(buffer, 1, sizeof buffer - 1, pipe);
    int status = pclose(pipe);
    if (status != 0 || n == 0) return false;
    buffer[n] = '\0';
    while (n > 0 && (buffer[n - 1] == '\n' || buffer[n - 1] == '\r')) {
        buffer[--n] = '\0';
    }
    if (n == 0 || n >= cap) return false;
    memcpy(out, buffer, n + 1);
    return true;
#else
    (void)out;
    (void)cap;
    return false;
#endif
}

static bool gesture_active(const Editor* e) { (void)e; return false; }
static bool gesture_is_drag(const Editor* e) { (void)e; return false; }
static void cancel_gesture(Editor* e) { (void)e; }
/* Ctrl+A and Edit > Select All take every object on the active floor as a
   whole. Locked objects stay selectable so they can be unlocked again. */
/* A press that never moved is a click: narrow a multi-selection to the object
   under the pointer, while a real drag keeps the group it started on. */
/* The whole shape selected means a rigid move; any other wall set reshapes. */

static void switch_tool(Editor* e, Tool tool) {
    if (e->tool == tool) return;
    e->tool = tool;
    set_status(e, false, "%s tool", TOOL_NAMES[tool]);
}

/* Q toggles the lock that keeps the active drawing tool after an action
   instead of handing back to Select. Typing Q into a label field is not a
   lock. The toggle lives on the Editor so it survives between actions. */
/* Called once a drawing action has committed and its gesture is cancelled. It
   assigns the tool directly, like a switch, but keeps the action's message in
   the status strip. */
static void fit_camera(Editor* e) {
    float cw = e->canvas.max.x - e->canvas.min.x;
    float ch = e->canvas.max.y - e->canvas.min.y;
    if (cw < 40.0f) cw = 40.0f;
    if (ch < 40.0f) ch = 40.0f;

    if (level_is_empty(&e->level)) {
        e->camera.center = v2(0.0f, 0.0f);
        e->camera.zoom = ZOOM_100;
        return;
    }

    Rect b = level_bounds(&e->level);
    /* With several floors loaded, fit their union so every floor keeps the
       same on-screen scale and the floor selector never has to hide a wing. */
    if (e->floor_count > 1) {
        for (int i = 0; i < e->floor_count; i++) {
            if (i == e->floor_index || !e->floor_loaded[i]) continue;
            Rect r = level_bounds(&e->floor_levels[i]);
            if (r.min.x < b.min.x) b.min.x = r.min.x;
            if (r.min.y < b.min.y) b.min.y = r.min.y;
            if (r.max.x > b.max.x) b.max.x = r.max.x;
            if (r.max.y > b.max.y) b.max.y = r.max.y;
        }
    }
    float w = b.max.x - b.min.x;
    float h = b.max.y - b.min.y;
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;
    float margin_l = FIT_MARGIN;
    float margin_r = FIT_MARGIN;
    if (e->floor_count > 1) margin_r = 96.0f;
    float zx = (cw - margin_l - margin_r) / w;
    float zy = (ch - FIT_MARGIN * 2.0f) / h;
    float z = zx < zy ? zx : zy;
    e->camera.zoom = clampf(z, ZOOM_MIN, ZOOM_MAX);
    e->camera.center = v2(
        (b.min.x + b.max.x) * 0.5f + (margin_r - margin_l) * 0.5f / e->camera.zoom,
        (b.min.y + b.max.y) * 0.5f);
}

static float angle_delta(float from, float to) {
    return atan2f(sinf(to - from), cosf(to - from));
}

static void start_camera_pan_to_player(Editor* e) {
    if (!e->level.player_present) return;
    e->follow_player = true;
    e->camera_pan_target = e->level.player_pos;
    e->camera_pan_active =
        v2_dist(e->camera.center, e->camera_pan_target) > 0.01f;
    if (!e->camera_pan_active) e->camera.center = e->camera_pan_target;
}

static void recenter_player_camera(Editor* e) {
    e->view_manual_floor = false;
    if (e->player_floor < 0) {
        set_status(e, true, "No player to center on");
        return;
    }
    /* C always returns to the floor that owns the player, even when another
       floor is currently viewed. */
    if (e->floor_index != e->player_floor &&
        !enter_floor(e, e->player_floor)) {
        set_status(e, true, "No player to center on");
        return;
    }
    if (!e->level.player_present) {
        set_status(e, true, "No player to center on");
        return;
    }
    e->camera_zoom_target = ZOOM_100;
    e->camera_zoom_active = true;
    start_camera_pan_to_player(e);
    if (e->paused) {
        /* Pause freezes the camera animation, but an explicit C should still
           land on the player at 100% immediately. */
        e->camera.center = e->level.player_pos;
        e->camera.zoom = ZOOM_100;
        e->camera_zoom_active = false;
        e->camera_pan_active = false;
    }
    set_status(e, false, "Centering on player at 100%%");
}

/* Re-anchors milestone reporting at a new starting elevation. A player who
   starts on a whole floor does not re-announce it; one who starts mid-stair
   announces the next whole floor reached. */
static void sync_announced_floor(Editor* e) {
    float r = roundf(e->player_z);
    e->player_announced_floor =
        fabsf(e->player_z - r) <= 0.05f ? (int)r : -1;
}

/* Announce a whole-floor milestone only when the player actually reaches it,
   not when the owned-floor index flips over at the half landing. */
static void announce_stair_milestone(Editor* e, float prev_z, float z) {
    float r = roundf(z);
    if (fabsf(z - r) > 0.05f) return;
    int whole = (int)r;
    if (whole < 0 || whole >= e->floor_count) return;
    if (whole == e->player_announced_floor) return;
    char message[96];
    if (e->player_sw_ref < 0) {
        if (z < prev_z) {
            snprintf(message, sizeof message, "Ladder down to %s",
                     FLOOR_LABELS[whole]);
        } else {
            snprintf(message, sizeof message, "Ladder up to %s",
                     FLOOR_LABELS[whole]);
        }
    } else if (z < prev_z) {
        stair_transition_message(message, sizeof message, whole + 1, whole);
    } else {
        stair_transition_message(message, sizeof message, whole - 1, whole);
    }
    e->player_announced_floor = whole;
    set_status(e, false, "%s", message);
}


/* Re-derives the stairwell reference and progress from the player's current
   position and elevation. */
static void update_player_sw_state(Editor* e) {
    Level* owner = player_move_level(e);
    if (!owner || !owner->player_present) {
        e->player_sw_ref = -1;
        e->player_sw_s = 0.0f;
        return;
    }
    Vec2 pos = owner->player_pos;
    if (e->player_sw_ref >= 0) {
        const Stairwell* sw = stairwell_by_ref_const(e, e->player_sw_ref);
        Vec3 p;
        float s = 0.0f;
        if (sw && stairwell_query_point(sw, pos, e->player_z,
                                        0.55f, &p, &s, NULL, NULL)) {
            e->player_sw_s = s;
            return;
        }
    }
    e->player_sw_ref = -1;
    e->player_sw_s = 0.0f;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            Vec3 p;
            float s = 0.0f;
            if (stairwell_query_point(sw, pos, e->player_z, 0.55f, &p, &s,
                                      NULL, NULL)) {
                e->player_sw_ref = sw_ref(f, i);
                e->player_sw_s = s;
                return;
            }
        }
    }
}

static void set_play_mode(Editor* e, bool on) {
    if (e->play_mode == on) return;
    e->play_mode = on;
    e->play_debug = false;
    e->paused = false;
    e->player_place_pending = false;
    e->player_moving = false;
    e->player_pivot = false;
    e->player_path_count = 0;
    e->player_path_index = 0;
    e->player_waypoint_count = 0;
    e->camera_pan_active = false;
    e->camera_zoom_active = false;
    e->preview_count = 0;
    e->player_sw_ref = -1;
    e->player_sw_s = 0.0f;
    e->view_manual_floor = false;
    cancel_gesture(e);
    sel_clear(e);
    span_clear(e);
    if (on) {
        /* Build every loaded floor once so a cross-floor route later copies a
           finished grid instead of rebuilding the map mid-walk. */
        for (int i = 0; i < e->floor_count; i++) {
            if (e->floor_loaded[i]) (void)cached_floor_nav(e, i);
        }
        e->nav_ready = false;
        ensure_nav(e);
        Level* pdoc = e->player_floor >= 0 ? player_move_level(e) : NULL;
        if (pdoc && pdoc->player_present) {
            e->player_z = pdoc->player_z_set ? pdoc->player_z
                                             : (float)e->player_floor;
            bool on_stair = pdoc->player_z_set &&
                            fabsf(e->player_z - roundf(e->player_z)) > 0.001f;
            if (!on_stair && e->player_floor == e->floor_index) {
                int cell = nav_cell_at_world(&e->nav, pdoc->player_pos);
                int open = nav_nearest_open_cell_clear(
                    &e->nav, pdoc->player_pos, 3, 0);
                if (open >= 0 && open != cell) {
                    pdoc->player_pos = nav_cell_center(&e->nav, open);
                }
            }
            /* An explicit mid-stair player record can belong to the next
               floor's document. Move the single marker without a jump. */
            int want_floor = floor_of_z(e, e->player_z);
            if (want_floor != e->player_floor && want_floor >= 0) {
                Level* src = player_move_level(e);
                Level* dst = level_for_floor(e, want_floor);
                if (src && dst) {
                    Vec2 keep = src->player_pos;
                    float heading = src->player_heading;
                    src->player_present = false;
                    dst->player_present = true;
                    dst->player_pos = keep;
                    dst->player_heading = heading;
                    dst->player_z = e->player_z;
                    dst->player_z_set = true;
                    e->player_floor = want_floor;
                    enforce_single_player(e, want_floor);
                }
            }
            update_player_sw_state(e);
            sync_announced_floor(e);
            /* Entering play mode keeps the current pan. The camera pans to
               the player only when a path starts or C is pressed. */
            e->follow_player = false;
            set_status(e, false, "Play mode: click waypoints; double-click to walk; stair landings change floors");
        } else if (e->player_floor >= 0 && e->player_floor != e->floor_index) {
            set_status(e, false,
                       "Player on %s; click a cell here to set a target",
                       FLOOR_LABELS[e->player_floor]);
        } else {
            set_status(e, false, "Play mode: click to place the player");
        }
    } else {
        e->follow_player = false;
        clear_cross_target(e);
        set_status(e, false, "Edit mode");
    }
}

/* The first smoothed point is the start cell's centre. When a walk begins
   near a cell edge that centre can sit behind the player, and pivoting to it
   first would turn the sprite the wrong way. Drop leading points the player
   can already walk past. Never trim a stairwell point or a floor change. */
static int trim_path_start(Editor* e, int limit) {
    int dropped = 0;
    while (dropped < limit && e->player_path_count > 1 &&
           e->player_path_floor[0] == e->player_floor &&
           e->player_path_floor[0] == e->player_path_floor[1] &&
           e->player_path_sw[0] < 0 && e->player_path_sw[1] < 0 &&
           fabsf(e->player_path_z[0] - e->player_z) < 0.01f &&
           v2_dist(e->level.player_pos, e->player_path[0]) <= NAV_CELL_SIZE &&
           !(e->player_waypoint_count > 0 &&
             e->player_waypoint_floors[0] == e->player_path_floor[0] &&
             v2_dist(e->player_path[0], e->player_waypoints[0]) <= 2.2f) &&
           nav_line_clear(&e->nav, e->level.player_pos,
                          e->player_path[1])) {
        for (int i = 1; i < e->player_path_count; i++) {
            e->player_path[i - 1] = e->player_path[i];
            e->player_path_z[i - 1] = e->player_path_z[i];
            e->player_path_floor[i - 1] = e->player_path_floor[i];
            e->player_path_sw[i - 1] = e->player_path_sw[i];
        }
        e->player_path_count--;
        dropped++;
    }
    e->player_path_index = 0;
    while (e->player_path_index < e->player_path_count - 1 &&
           e->player_path_floor[e->player_path_index] == e->player_floor &&
           e->player_path_floor[e->player_path_index + 1] == e->player_floor &&
           e->player_path_sw[e->player_path_index] < 0 &&
           e->player_path_sw[e->player_path_index + 1] < 0 &&
           v2_dist(e->level.player_pos,
                   e->player_path[e->player_path_index]) < 0.75f) {
        e->player_path_index++;
    }
    return dropped;
}

static bool start_player_vec_path(Editor* e, const Vec2* pts, const float* zs,
                                  const int* sws, int count) {
    if (!e->level.player_present || count <= 0) return false;
    e->player_path_count = count < NAV_MAX_PATH ? count : NAV_MAX_PATH;
    for (int i = 0; i < e->player_path_count; i++) {
        e->player_path[i] = pts[i];
        e->player_path_z[i] = zs ? zs[i] : (float)e->floor_index;
        e->player_path_floor[i] = floor_of_z(e, e->player_path_z[i]);
        e->player_path_sw[i] = sws ? sws[i] : -1;
    }
    e->player_path_index = 0;
    while (e->player_path_index < e->player_path_count - 1 &&
           e->player_path_floor[e->player_path_index] == e->player_floor &&
           e->player_path_floor[e->player_path_index + 1] == e->player_floor &&
           e->player_path_sw[e->player_path_index] < 0 &&
           e->player_path_sw[e->player_path_index + 1] < 0 &&
           v2_dist(e->level.player_pos,
                   e->player_path[e->player_path_index]) < 0.75f) {
        e->player_path_index++;
    }
    e->player_moving = true;
    e->preview_count = 0;
    sync_announced_floor(e);
    Vec2 first = e->player_path[e->player_path_index];
    int look = e->player_path_index;
    while (look + 1 < e->player_path_count &&
           v2_dist(e->player_path[look], e->level.player_pos) < 0.05f &&
           fabsf(e->player_path_z[look] - e->player_z) < 0.05f) {
        look++;
    }
    first = e->player_path[look];
    Vec2 d = v2_sub(first, e->level.player_pos);
    float desired = atan2f(d.x, -d.y);
    float err = angle_delta(e->level.player_heading, desired);
    e->player_pivot = v2_len(d) > 0.05f && fabsf(err) > 0.35f;
    start_camera_pan_to_player(e);
    return true;
}

static void clear_waypoints(Editor* e) {
    e->player_waypoint_count = 0;
    e->preview_count = 0;
}

static unsigned next_waypoint_color(Editor* e) {
    static const unsigned palette[] = {
        0xbd93f9, 0x8be9fd, 0x50fa7b, 0xffb86c,
        0xff79c6, 0xf1fa8c, 0xff5555, 0x6272a4,
    };
    const int count = (int)(sizeof palette / sizeof palette[0]);
    unsigned color = 0;
    for (int tries = 0; tries < 6; tries++) {
        e->waypoint_rng = e->waypoint_rng * 1664525u + 1013904223u;
        color = palette[(e->waypoint_rng >> 16) % count];
        if (e->player_waypoint_count == 0 ||
            color != e->player_waypoint_colors[e->player_waypoint_count - 1]) {
            break;
        }
    }
    return color;
}

/* Store one 3D waypoint without a reachability check. */
static bool append_waypoint(Editor* e, Vec3 p) {
    if (e->player_waypoint_count >= PLAYER_MAX_WAYPOINTS) {
        set_status(e, true, "Waypoint limit reached");
        return false;
    }
    int floor = floor_of_z(e, p.z);
    int index = e->player_waypoint_count;
    e->player_waypoint_colors[index] = next_waypoint_color(e);
    e->player_waypoints[index] = v3_xy(p);
    e->player_waypoint_z[index] = p.z;
    e->player_waypoint_floors[index] = floor;
    e->player_waypoint_count++;
    e->preview_count = 0;
    set_status(e, false, "%d waypoint%s queued; double-click to walk",
               e->player_waypoint_count,
               e->player_waypoint_count == 1 ? "" : "s");
    return true;
}

/* Resolve a world point at a viewing elevation to either a mid-stair 3D point
   on a visible stairwell or a walkable flat NavGrid cell. */
static bool resolve_endpoint_3d(Editor* e, float view_z, Vec2 world,
                                bool is_start, RouteEndpoint3D* out) {
    if (!out) return false;
    int best_ref = -1;
    float best_s = 0.0f;
    Vec3 best_pos = v3(world.x, world.y, view_z);
    float best_dz = FLT_MAX;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (sw->low_floor < 0 || sw->high_floor >= e->floor_count) continue;
            Vec3 p;
            float s = 0.0f;
            if (!stairwell_query_point(sw, world, view_z, 0.55f, &p, &s, NULL,
                                       NULL)) {
                continue;
            }
            if (s <= 0.02f || s >= 0.98f) continue;
            int ref = sw_ref(f, i);
            float dz = fabsf(p.z - view_z);
            bool prefer = dz < best_dz - 0.001f ||
                          (is_start && ref == e->player_sw_ref &&
                           dz <= best_dz + 0.05f);
            if (prefer) {
                best_dz = dz;
                best_ref = ref;
                best_s = s;
                best_pos = p;
            }
        }
    }
    if (best_ref >= 0) {
        out->pos = best_pos;
        out->floor = floor_of_z(e, best_pos.z);
        out->sw_ref = best_ref;
        out->sw_s = clampf(best_s, 0.0f, 1.0f);
        out->nav_cell = -1;
        return true;
    }

    int fl = floor_of_z(e, view_z);
    const NavGrid* nav = cached_floor_nav(e, fl);
    if (!nav) return false;
    int cell = nav_cell_at_world(nav, world);
    bool open = nav_cell_is_open(nav, cell);
    if (is_start && !open) {
        cell = nav_nearest_open_cell_clear(nav, world, 3, 0);
        open = cell >= 0;
    }
    if (!open) return false;
    Vec2 center = nav_cell_center(nav, cell);
    out->pos = is_start ? v3(world.x, world.y, (float)fl)
                        : v3(center.x, center.y, (float)fl);
    out->floor = fl;
    out->sw_ref = -1;
    out->sw_s = 0.0f;
    out->nav_cell = cell;
    return true;
}

/* True when the next queued point can actually be reached from the end of the
   queue (or from the player when the queue is empty). */
static bool waypoint_reachable(Editor* e, Vec3 p) {
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return false;
    Vec3 start_pos;
    bool from_player = e->player_waypoint_count == 0;
    if (from_player) {
        start_pos = v3(owner->player_pos.x, owner->player_pos.y, e->player_z);
    } else {
        int last = e->player_waypoint_count - 1;
        start_pos = v3(e->player_waypoints[last].x, e->player_waypoints[last].y,
                       e->player_waypoint_z[last]);
    }
    RouteEndpoint3D start;
    if (!resolve_endpoint_3d(e, start_pos.z, v3_xy(start_pos), from_player,
                             &start)) {
        return false;
    }
    start.pos.z = start_pos.z;
    if (from_player) {
        start.sw_ref = e->player_sw_ref;
        start.sw_s = e->player_sw_s;
    }
    RouteEndpoint3D goal;
    if (!resolve_endpoint_3d(e, p.z, v3_xy(p), false, &goal)) return false;
    goal.pos.z = p.z;
    Vec2 pts[NAV_MAX_PATH];
    float zs[NAV_MAX_PATH];
    int sws[NAV_MAX_PATH];
    int n = 0;
    return plan_route_between(e, start, goal, pts, zs, sws, &n) && n > 0;
}

static bool add_waypoint_pos(Editor* e, Vec3 p) {
    int floor = floor_of_z(e, p.z);
    if (e->player_waypoint_count > 0) {
        int last = e->player_waypoint_count - 1;
        if (e->player_waypoint_floors[last] == floor &&
            fabsf(e->player_waypoint_z[last] - p.z) < 0.01f &&
            v2_dist(e->player_waypoints[last], v3_xy(p)) < 0.01f) {
            return true;
        }
    }
    if (!waypoint_reachable(e, p)) {
        set_status(e, true, "No path to that point");
        return false;
    }
    return append_waypoint(e, p);
}

static bool add_waypoint(Editor* e, Vec3 p) {
    return add_waypoint_pos(e, p);
}

/* One leg's polyline: A* cells, line-of-sight filter, then door centring.
   Corner rounding is deliberately left to the caller so concatenated legs are
   rounded exactly once. */
static int nav_leg_points(const NavGrid* nav, int from_cell, int to_cell,
                          Vec2* leg, bool* pinned, int max) {
    int cells[NAV_MAX_PATH];
    int raw = nav_find_path(nav, from_cell, to_cell, cells, NAV_MAX_PATH);
    if (raw <= 0) return 0;
    Vec2 filtered[NAV_MAX_PATH];
    int fn = nav_filter_path(nav, cells, raw, filtered, NAV_MAX_PATH);
    if (fn <= 0) return 0;
    bool leg_pin[NAV_MAX_PATH];
    int ln = nav_center_doors(nav, filtered, fn, leg, leg_pin, max);
    if (ln <= 0) return 0;
    if (pinned) {
        for (int i = 0; i < ln; i++) pinned[i] = leg_pin[i];
    }
    return ln;
}

/* Length of the A* route between two cells in world units, or -1 when the
   two are not connected. Used to cost the flat-floor graph edges. */
static float nav_path_length(const NavGrid* nav, int from, int to) {
    if (from == to) return 0.0f;
    int cells[NAV_MAX_PATH];
    int n = nav_find_path(nav, from, to, cells, NAV_MAX_PATH);
    if (n <= 0) return -1.0f;
    float len = 0.0f;
    for (int i = 1; i < n; i++) {
        len += v2_dist(nav_cell_center(nav, cells[i - 1]),
                       nav_cell_center(nav, cells[i]));
    }
    return len;
}

/* Append one exact 3D point with stairwell reference and pin flag. */
static bool append_route_point(Vec3 p, int sw, bool pin, Vec3* points,
                               int* sws, bool* pinned, int* count) {
    if (*count > 0) {
        Vec3 last = points[*count - 1];
        if (sws[*count - 1] == sw && v3_dist_2d(last, p) <= 0.01f &&
            fabsf(last.z - p.z) <= 0.01f) {
            if (pin) pinned[*count - 1] = true;
            return true;
        }
    }
    if (*count >= NAV_MAX_PATH) return false;
    points[*count] = p;
    sws[*count] = sw;
    pinned[*count] = pin;
    (*count)++;
    return true;
}

/* Append one filtered, door-centred flat-floor leg at constant z. */
static bool append_filtered_leg(const NavGrid* nav, int from_cell, int to_cell,
                                float z, Vec3* points, int* sws, bool* pinned,
                                int* count) {
    Vec2 leg[NAV_MAX_PATH];
    bool leg_pin[NAV_MAX_PATH];
    int n = nav_leg_points(nav, from_cell, to_cell, leg, leg_pin,
                           NAV_MAX_PATH);
    if (n <= 0) return false;
    int first = 0;
    if (*count > 0 && sws[*count - 1] < 0 && n >= 2 &&
        nav_line_clear(nav, v3_xy(points[*count - 1]), leg[1])) {
        first = 1;
    }
    for (int i = first; i < n; i++) {
        if (!append_route_point(v3(leg[i].x, leg[i].y, z), -1, leg_pin[i],
                                points, sws, pinned, count)) {
            return false;
        }
    }
    return true;
}

/* Round each contiguous flat-floor run of a route exactly once. Stairwell
   points already lie on a smooth 3D arc and stay verbatim. */
static void smooth_route_3d(Editor* e, Vec3* points, int* sws,
                            bool* pinned, const bool* tight, int* count) {
    Vec3 out[NAV_MAX_PATH];
    int out_sw[NAV_MAX_PATH];
    int new_count = 0;
    int start = 0;
    while (start < *count) {
        if (sws[start] >= 0) {
            if (new_count < NAV_MAX_PATH) {
                out[new_count] = points[start];
                out_sw[new_count] = sws[start];
                new_count++;
            }
            start++;
            continue;
        }
        float run_z = points[start].z;
        int end = start;
        while (end + 1 < *count && sws[end + 1] < 0 &&
               fabsf(points[end + 1].z - run_z) < 1e-4f) {
            end++;
        }
        int len = end - start + 1;
        int floor = floor_of_z(e, run_z);
        const NavGrid* nav = cached_floor_nav(e, floor);
        Vec2 in[NAV_MAX_PATH];
        Vec2 smoothed[NAV_MAX_PATH];
        bool pin[NAV_MAX_PATH];
        bool tight_flag[NAV_MAX_PATH];
        for (int i = 0; i < len; i++) {
            in[i] = v3_xy(points[start + i]);
            pin[i] = pinned[start + i];
            tight_flag[i] = tight ? tight[start + i] : false;
        }
        /* Stairwell mouths carry their own pin flag from the raw route, so
           the approach point in front of a mouth can still be rounded. */
        int m = 0;
        if (nav && len >= 3) {
            m = nav_round_polyline_ex(nav, in, len, 10.0f, 5.0f, 1.8f, pin,
                                      tight_flag, smoothed, NAV_MAX_PATH);
            if (m < 2 || v2_dist(smoothed[0], in[0]) > 0.02f ||
                v2_dist(smoothed[m - 1], in[len - 1]) > 0.02f) {
                m = 0;
            }
        }
        if (m >= 2) {
            for (int i = 0; i < m && new_count < NAV_MAX_PATH; i++) {
                out[new_count] = v3(smoothed[i].x, smoothed[i].y, run_z);
                out_sw[new_count] = -1;
                new_count++;
            }
        } else {
            for (int i = start; i <= end && new_count < NAV_MAX_PATH; i++) {
                out[new_count] = points[i];
                out_sw[new_count] = -1;
                new_count++;
            }
        }
        start = end + 1;
    }
    if (new_count <= 0) return;
    for (int i = 0; i < new_count; i++) {
        points[i] = out[i];
        sws[i] = out_sw[i];
    }
    *count = new_count;
}

typedef struct {
    const Stairwell* sw;
    int ref;
    int low_floor;
    int high_floor;
    Vec3 low_mouth;
    Vec3 high_mouth;
    int low_cell;
    int high_cell;
    float length_3d;
} RouteStair;

typedef struct {
    const Ladder* ladder;
    int low_floor;
    int high_floor;
    int low_cell;
    int high_cell;
} RouteLadder;

static float stairwell_length_3d(const Stairwell* sw) {
    Vec3 pts[STAIRWELL_CENTERLINE_MAX];
    int n = stairwell_centerline_3d(sw, pts, STAIRWELL_CENTERLINE_MAX);
    float len = 0.0f;
    for (int i = 1; i < n; i++) {
        len += v3_dist_scaled(pts[i - 1], pts[i], STAIRWELL_STORY_HEIGHT);
    }
    return len;
}

static float stairwell_range_3d(const Stairwell* sw, float s0, float s1) {
    Vec3 pts[STAIRWELL_CENTERLINE_MAX];
    int n = stairwell_sample_range_3d(sw, s0, s1, pts,
                                      STAIRWELL_CENTERLINE_MAX);
    float len = 0.0f;
    for (int i = 1; i < n; i++) {
        len += v3_dist_scaled(pts[i - 1], pts[i], STAIRWELL_STORY_HEIGHT);
    }
    return len;
}

/* Project a flat point onto the mouth axis of a stairwell flight. The last
   flat segment then lines up with the climb direction, so the flat-to-stair
   joint has no hook or sideways overshoot. */
static Vec3 stairwell_axis_point(const Stairwell* sw, bool high_end, Vec3 p) {
    const StairwellFlight* fl =
        high_end ? &sw->flights[sw->flight_count - 1] : &sw->flights[0];
    Vec2 dir = stairwell_flight_dir_vec(fl->dir);
    Vec3 mouth = stairwell_mouth_point(sw, high_end, 4.0f);
    float t = v2_dot(v2_sub(v3_xy(p), v3_xy(mouth)), dir);
    return v3(mouth.x + dir.x * t, mouth.y + dir.y * t, p.z);
}

typedef enum {
    ROUTE_EDGE_NONE = 0,
    ROUTE_EDGE_NAV,
    ROUTE_EDGE_SW,
    ROUTE_EDGE_LADDER,
} RouteEdgeKind;

/* Shortest path over the flat-floor NavGrids plus the 3D stairwell graph.
   Outputs raw 3D points with stairwell references and pin flags. */
static bool plan_unified_route_3d_raw(Editor* e, RouteEndpoint3D start,
                                     RouteEndpoint3D goal, Vec3* raw_pts,
                                     int* raw_sw, bool* raw_pinned,
                                     int* out_count) {
    enum { GRAPH_MAX_NODES = 2 + 2 * (FLOOR_MAX * LEVEL_MAX_STAIRWELLS) +
                            2 * (FLOOR_MAX * LEVEL_MAX_LADDERS) };
    RouteStair stairs[FLOOR_MAX * LEVEL_MAX_STAIRWELLS];
    int stair_count = 0;
    RouteLadder ladders[FLOOR_MAX * LEVEL_MAX_LADDERS];
    int ladder_count = 0;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (sw->low_floor < 0 || sw->high_floor >= e->floor_count ||
                sw->high_floor >= FLOOR_MAX ||
                !e->floor_loaded[sw->low_floor] ||
                !e->floor_loaded[sw->high_floor]) {
                continue;
            }
            if (stair_count >= FLOOR_MAX * LEVEL_MAX_STAIRWELLS) break;
            RouteStair* rs = &stairs[stair_count];
            rs->sw = sw;
            rs->ref = sw_ref(f, i);
            rs->low_floor = sw->low_floor;
            rs->high_floor = sw->high_floor;
            rs->low_mouth = stairwell_mouth_point(sw, false, 4.0f);
            rs->high_mouth = stairwell_mouth_point(sw, true, 4.0f);
            const NavGrid* lnav = cached_floor_nav(e, sw->low_floor);
            const NavGrid* hnav = cached_floor_nav(e, sw->high_floor);
            rs->low_cell = lnav ? nav_nearest_open_cell_clear(
                                      lnav, v3_xy(rs->low_mouth), 3, 0)
                                : -1;
            rs->high_cell = hnav ? nav_nearest_open_cell_clear(
                                       hnav, v3_xy(rs->high_mouth), 3, 0)
                                 : -1;
            rs->length_3d = stairwell_length_3d(sw);
            stair_count++;
        }
    }

    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->ladder_count; i++) {
            const Ladder* ld = &lv->ladders[i];
            if (ld->low_floor < 0 || ld->high_floor >= e->floor_count ||
                ld->high_floor >= FLOOR_MAX ||
                !e->floor_loaded[ld->low_floor] ||
                !e->floor_loaded[ld->high_floor]) {
                continue;
            }
            if (ladder_count >= FLOOR_MAX * LEVEL_MAX_LADDERS) break;
            RouteLadder* rl = &ladders[ladder_count++];
            rl->ladder = ld;
            rl->low_floor = ld->low_floor;
            rl->high_floor = ld->high_floor;
            const NavGrid* lnav = cached_floor_nav(e, ld->low_floor);
            const NavGrid* hnav = cached_floor_nav(e, ld->high_floor);
            rl->low_cell = lnav
                               ? nav_nearest_open_cell_clear(
                                     lnav, ld->entry_low, 3, 0)
                               : -1;
            rl->high_cell = hnav
                                ? nav_nearest_open_cell_clear(
                                      hnav, ld->entry_high, 3, 0)
                                : -1;
        }
    }

    int start_si = -1;
    int goal_si = -1;
    for (int i = 0; i < stair_count; i++) {
        if (stairs[i].ref == start.sw_ref) start_si = i;
        if (stairs[i].ref == goal.sw_ref) goal_si = i;
    }

    int stair_base = 2;
    int ladder_base = stair_base + 2 * stair_count;
    int node_count = ladder_base + 2 * ladder_count;
    int node_floor[GRAPH_MAX_NODES];
    Vec3 node_pos[GRAPH_MAX_NODES];
    int node_cell[GRAPH_MAX_NODES];
    float dist[GRAPH_MAX_NODES];
    int prev[GRAPH_MAX_NODES];
    RouteEdgeKind prev_kind[GRAPH_MAX_NODES];
    int prev_si[GRAPH_MAX_NODES];
    float prev_s0[GRAPH_MAX_NODES];
    float prev_s1[GRAPH_MAX_NODES];
    bool seen[GRAPH_MAX_NODES];

    node_floor[0] = start.floor;
    node_pos[0] = start.pos;
    node_cell[0] = start.nav_cell;
    node_floor[1] = goal.floor;
    node_pos[1] = goal.pos;
    node_cell[1] = goal.nav_cell;
    for (int si = 0; si < stair_count; si++) {
        int lo = 2 + 2 * si;
        int hi = lo + 1;
        node_floor[lo] = stairs[si].low_floor;
        node_pos[lo] = stairs[si].low_mouth;
        node_cell[lo] = stairs[si].low_cell;
        node_floor[hi] = stairs[si].high_floor;
        node_pos[hi] = stairs[si].high_mouth;
        node_cell[hi] = stairs[si].high_cell;
    }

    for (int li = 0; li < ladder_count; li++) {
        int lo = ladder_base + 2 * li;
        int hi = lo + 1;
        const RouteLadder* rl = &ladders[li];
        node_floor[lo] = rl->low_floor;
        node_pos[lo] = v3(rl->ladder->entry_low.x, rl->ladder->entry_low.y,
                          (float)rl->low_floor);
        node_cell[lo] = rl->low_cell;
        node_floor[hi] = rl->high_floor;
        node_pos[hi] = v3(rl->ladder->entry_high.x, rl->ladder->entry_high.y,
                          (float)rl->high_floor);
        node_cell[hi] = rl->high_cell;
    }

    for (int i = 0; i < node_count; i++) {
        dist[i] = INFINITY;
        prev[i] = -1;
        prev_kind[i] = ROUTE_EDGE_NONE;
        prev_si[i] = -1;
        prev_s0[i] = 0.0f;
        prev_s1[i] = 0.0f;
        seen[i] = false;
    }
    dist[0] = 0.0f;
    const float hop_penalty = 8.0f;

    for (;;) {
        int u = -1;
        float best = INFINITY;
        for (int i = 0; i < node_count; i++) {
            if (!seen[i] && dist[i] < best) {
                best = dist[i];
                u = i;
            }
        }
        if (u < 0 || u == 1) break;
        seen[u] = true;

        if (u == 0 && start_si >= 0) {
            const RouteStair* rs = &stairs[start_si];
            if (goal_si == start_si) {
                float cost = dist[u] +
                             stairwell_range_3d(rs->sw, start.sw_s, goal.sw_s);
                if (cost < dist[1]) {
                    dist[1] = cost;
                    prev[1] = u;
                    prev_kind[1] = ROUTE_EDGE_SW;
                    prev_si[1] = start_si;
                    prev_s0[1] = start.sw_s;
                    prev_s1[1] = goal.sw_s;
                }
            }
            int lo = 2 + 2 * start_si;
            int hi = lo + 1;
            float cost_lo = dist[u] + stairwell_range_3d(rs->sw, start.sw_s, 0.0f) +
                            (start.sw_s > 0.02f ? hop_penalty : 0.0f);
            if (cost_lo < dist[lo]) {
                dist[lo] = cost_lo;
                prev[lo] = u;
                prev_kind[lo] = ROUTE_EDGE_SW;
                prev_si[lo] = start_si;
                prev_s0[lo] = start.sw_s;
                prev_s1[lo] = 0.0f;
            }
            float cost_hi = dist[u] + stairwell_range_3d(rs->sw, start.sw_s, 1.0f) +
                            (start.sw_s < 0.98f ? hop_penalty : 0.0f);
            if (cost_hi < dist[hi]) {
                dist[hi] = cost_hi;
                prev[hi] = u;
                prev_kind[hi] = ROUTE_EDGE_SW;
                prev_si[hi] = start_si;
                prev_s0[hi] = start.sw_s;
                prev_s1[hi] = 1.0f;
            }
            continue;
        }

        if (u >= 2 && u < ladder_base) {
            int si = (u - 2) / 2;
            bool is_low = ((u - 2) % 2) == 0;
            int opp = is_low ? u + 1 : u - 1;
            const RouteStair* rs = &stairs[si];
            float s0 = is_low ? 0.0f : 1.0f;
            float s1 = is_low ? 1.0f : 0.0f;
            float opp_cost = dist[u] + rs->length_3d + hop_penalty;
            if (opp_cost < dist[opp]) {
                dist[opp] = opp_cost;
                prev[opp] = u;
                prev_kind[opp] = ROUTE_EDGE_SW;
                prev_si[opp] = si;
                prev_s0[opp] = s0;
                prev_s1[opp] = s1;
            }
            if (goal_si == si) {
                float gcost = dist[u] +
                              stairwell_range_3d(rs->sw, s0, goal.sw_s) +
                              (goal.sw_s > 0.02f && goal.sw_s < 0.98f
                                   ? hop_penalty
                                   : 0.0f);
                if (gcost < dist[1]) {
                    dist[1] = gcost;
                    prev[1] = u;
                    prev_kind[1] = ROUTE_EDGE_SW;
                    prev_si[1] = si;
                    prev_s0[1] = s0;
                    prev_s1[1] = goal.sw_s;
                }
            }
        }

        if (u >= ladder_base) {
            int li = (u - ladder_base) / 2;
            bool is_low = ((u - ladder_base) % 2) == 0;
            int opp = is_low ? u + 1 : u - 1;
            const RouteLadder* rl = &ladders[li];
            float cost = dist[u] + STAIRWELL_STORY_HEIGHT * 1.15f + hop_penalty;
            if (cost < dist[opp]) {
                dist[opp] = cost;
                prev[opp] = u;
                prev_kind[opp] = ROUTE_EDGE_LADDER;
                prev_si[opp] = li;
            }
            (void)rl;
        }

        int u_floor = node_floor[u];
        int u_cell = node_cell[u];
        const NavGrid* nav = cached_floor_nav(e, u_floor);
        if (!nav || u_cell < 0) continue;

        if (goal.sw_ref < 0 && goal.floor == u_floor && node_cell[1] >= 0 &&
            !seen[1] && nav_cells_connected(nav, u_cell, node_cell[1])) {
            float lb = v3_dist_2d(node_pos[u], node_pos[1]);
            if (dist[u] + lb < dist[1]) {
                float plen = nav_path_length(nav, u_cell, node_cell[1]);
                if (plen >= 0.0f && dist[u] + plen < dist[1]) {
                    dist[1] = dist[u] + plen;
                    prev[1] = u;
                    prev_kind[1] = ROUTE_EDGE_NAV;
                    prev_si[1] = -1;
                }
            }
        }

        for (int v = 2; v < node_count; v++) {
            if (v == u || seen[v] || node_floor[v] != u_floor) continue;
            if (node_cell[v] < 0) continue;
            if (!nav_cells_connected(nav, u_cell, node_cell[v])) continue;
            float lb = v3_dist_2d(node_pos[u], node_pos[v]);
            if (dist[u] + lb >= dist[v]) continue;
            float plen = nav_path_length(nav, u_cell, node_cell[v]);
            if (plen >= 0.0f && dist[u] + plen < dist[v]) {
                dist[v] = dist[u] + plen;
                prev[v] = u;
                prev_kind[v] = ROUTE_EDGE_NAV;
                prev_si[v] = -1;
            }
        }
    }

    if (prev[1] < 0) return false;

    int chain[GRAPH_MAX_NODES];
    int chain_len = 0;
    int walk = 1;
    while (walk > 0 && chain_len < GRAPH_MAX_NODES) {
        chain[chain_len++] = walk;
        walk = prev[walk];
    }
    if (chain_len <= 0 || walk != 0) return false;
    for (int i = 0; i < chain_len / 2; i++) {
        int j = chain_len - 1 - i;
        int tmp = chain[i];
        chain[i] = chain[j];
        chain[j] = tmp;
    }

    int count = 0;
    int u = 0;
    for (int k = 0; k < chain_len; k++) {
        int v = chain[k];
        if (prev_kind[v] == ROUTE_EDGE_NAV) {
            int fl = node_floor[u];
            const NavGrid* nav = cached_floor_nav(e, fl);
            if (!nav || node_cell[u] < 0 || node_cell[v] < 0) return false;
            if (count == 0 && u == 0 &&
                v2_dist(v3_xy(start.pos),
                        nav_cell_center(nav, node_cell[u])) > 0.01f) {
                if (!append_route_point(start.pos, -1, false, raw_pts, raw_sw,
                                        raw_pinned, &count)) {
                    return false;
                }
            }
            int source_cell = node_cell[u];
            int target_cell = node_cell[v];
            if (u >= 2 && u < ladder_base) {
                int si = (u - 2) / 2;
                bool high_end = ((u - 2) % 2) != 0;
                Vec3 first = v3(nav_cell_center(nav, source_cell).x,
                                nav_cell_center(nav, source_cell).y,
                                (float)fl);
                Vec3 aligned = stairwell_axis_point(stairs[si].sw, high_end,
                                                    first);
                if (v3_dist_2d(aligned, first) > 0.01f &&
                    (count == 0 ||
                     nav_line_clear(nav, v3_xy(raw_pts[count - 1]),
                                    v3_xy(aligned)))) {
                    if (!append_route_point(aligned, -1, false, raw_pts,
                                            raw_sw, raw_pinned, &count)) {
                        return false;
                    }
                }
            }
            if (!append_filtered_leg(nav, source_cell, target_cell, (float)fl,
                                     raw_pts, raw_sw, raw_pinned, &count)) {
                return false;
            }
            if (v >= 2 && v < ladder_base) {
                int si = (v - 2) / 2;
                bool high_end = ((v - 2) % 2) != 0;
                Vec3 last = raw_pts[count - 1];
                Vec3 aligned = stairwell_axis_point(stairs[si].sw, high_end,
                                                    last);
                if (v3_dist_2d(aligned, last) > 0.01f) {
                    if (count > 1 &&
                        nav_line_clear(nav, v3_xy(raw_pts[count - 2]),
                                       v3_xy(aligned))) {
                        raw_pts[count - 1] = aligned;
                        raw_sw[count - 1] = -1;
                        raw_pinned[count - 1] = false;
                    } else if (!append_route_point(aligned, -1, false, raw_pts,
                                                   raw_sw, raw_pinned,
                                                   &count)) {
                        return false;
                    }
                }
                if (!append_route_point(node_pos[v], -1, true, raw_pts, raw_sw,
                                        raw_pinned, &count)) {
                    return false;
                }
            } else if (v == 1) {
                if (!append_route_point(goal.pos, goal.sw_ref, true, raw_pts,
                                        raw_sw, raw_pinned, &count)) {
                    return false;
                }
            }
        } else if (prev_kind[v] == ROUTE_EDGE_SW) {
            int si = prev_si[v];
            if (si < 0 || si >= stair_count) return false;
            const RouteStair* rs = &stairs[si];
            Vec3 spts[STAIRWELL_CENTERLINE_MAX];
            int sn = stairwell_sample_range_3d(rs->sw, prev_s0[v], prev_s1[v],
                                               spts,
                                               STAIRWELL_CENTERLINE_MAX);
            if (sn <= 0) return false;
            if (u == 0 && start.sw_ref == rs->ref &&
                v3_dist_2d(start.pos, spts[0]) > 0.01f) {
                if (!append_route_point(start.pos, rs->ref, false, raw_pts,
                                        raw_sw, raw_pinned, &count)) {
                    return false;
                }
            }
            for (int j = 0; j < sn; j++) {
                if (!append_route_point(spts[j], rs->ref, false, raw_pts,
                                        raw_sw, raw_pinned, &count)) {
                    return false;
                }
            }
            if (v == 1) {
                if (!append_route_point(goal.pos, rs->ref, true, raw_pts,
                                        raw_sw, raw_pinned, &count)) {
                    return false;
                }
            } else if (v >= 2) {
                if (!append_route_point(node_pos[v], -1, true, raw_pts, raw_sw,
                                        raw_pinned, &count)) {
                    return false;
                }
            }
        } else if (prev_kind[v] == ROUTE_EDGE_LADDER) {
            int li = prev_si[v];
            if (li < 0 || li >= ladder_count) return false;
            const RouteLadder* rl = &ladders[li];
            Vec3 from = node_pos[u];
            Vec3 to = node_pos[v];
            float z_from = (float)node_floor[u];
            float z_to = (float)node_floor[v];
            Vec2 lpos = rl->ladder->pos;
            if (count == 0 || v2_dist(v3_xy(raw_pts[count - 1]), v3_xy(from)) >
                                  0.01f ||
                fabsf(raw_pts[count - 1].z - from.z) > 0.01f) {
                if (!append_route_point(from, -1, false, raw_pts, raw_sw,
                                        raw_pinned, &count)) {
                    return false;
                }
            }
            if (!append_route_point(v3(lpos.x, lpos.y, z_from), -1, true,
                                    raw_pts, raw_sw, raw_pinned, &count) ||
                !append_route_point(v3(lpos.x, lpos.y, z_to), -1, true,
                                    raw_pts, raw_sw, raw_pinned, &count) ||
                !append_route_point(to, -1, true, raw_pts, raw_sw,
                                    raw_pinned, &count)) {
                return false;
            }
        }
        u = v;
    }

    if (count <= 0) return false;
    *out_count = count;
    return true;
}

/* Plans one 3D route and smooths its flat pieces while leaving the stairwell
   arcs verbatim. */
static bool plan_route_between(Editor* e, RouteEndpoint3D start,
                               RouteEndpoint3D goal, Vec2* points, float* zs,
                               int* sws, int* out_count) {
    Vec3 raw[NAV_MAX_PATH];
    int raw_sw[NAV_MAX_PATH];
    bool pinned[NAV_MAX_PATH];
    for (int i = 0; i < NAV_MAX_PATH; i++) {
        pinned[i] = false;
        raw_sw[i] = -1;
    }
    int count = 0;
    if (!plan_unified_route_3d_raw(e, start, goal, raw, raw_sw, pinned,
                                   &count) ||
        count <= 0) {
        return false;
    }
    smooth_route_3d(e, raw, raw_sw, pinned, NULL, &count);
    for (int i = 0; i < count; i++) {
        points[i] = v3_xy(raw[i]);
        zs[i] = raw[i].z;
        sws[i] = raw_sw[i];
    }
    *out_count = count;
    return true;
}

static bool plan_route_to(Editor* e, RouteEndpoint3D start,
                          RouteEndpoint3D goal, Vec2* points, float* zs,
                          int* out_sw, int* out_count, int* out_transitions) {
    int count = 0;
    if (!plan_route_between(e, start, goal, points, zs, out_sw, &count)) {
        return false;
    }
    int transitions = 0;
    for (int i = 1; i < count; i++) {
        if (floor_of_z(e, zs[i]) != floor_of_z(e, zs[i - 1])) transitions++;
    }
    *out_count = count;
    if (out_transitions) *out_transitions = transitions;
    return true;
}

/* The route through every queued waypoint plus an optional hovered endpoint.
   All legs are assembled into one raw polyline and smoothed once, so the joints
   at intermediate waypoints keep a gentle arc instead of a per-leg kink. */
static int build_waypoint_path(Editor* e, bool has_extra, Vec3 extra_pos,
                               Vec2* out, float* out_z, int* out_sw, int max,
                               bool* out_cross) {
    int targets = e->player_waypoint_count + (has_extra ? 1 : 0);
    if (targets <= 0 || e->player_floor < 0 || max <= 0) return 0;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return 0;

    RouteEndpoint3D cur;
    if (!resolve_endpoint_3d(e, e->player_z, owner->player_pos, true, &cur)) {
        return 0;
    }
    cur.pos.z = e->player_z;
    cur.sw_ref = e->player_sw_ref;
    cur.sw_s = e->player_sw_s;

    Vec3 raw[NAV_MAX_PATH];
    int raw_sw[NAV_MAX_PATH];
    bool raw_pin[NAV_MAX_PATH];
    bool raw_tight[NAV_MAX_PATH];
    for (int i = 0; i < NAV_MAX_PATH; i++) {
        raw_sw[i] = -1;
        raw_pin[i] = false;
        raw_tight[i] = false;
    }

    int n = 0;
    bool cross = false;
    for (int i = 0; i < targets; i++) {
        Vec3 tpos = i < e->player_waypoint_count
                        ? v3(e->player_waypoints[i].x,
                             e->player_waypoints[i].y,
                             e->player_waypoint_z[i])
                        : extra_pos;
        RouteEndpoint3D next;
        if (!resolve_endpoint_3d(e, tpos.z, v3_xy(tpos), false, &next)) {
            return 0;
        }
        next.pos.z = tpos.z;
        if (floor_of_z(e, next.pos.z) != floor_of_z(e, cur.pos.z)) cross = true;

        Vec3 leg[NAV_MAX_PATH];
        int leg_sw[NAV_MAX_PATH];
        bool leg_pin[NAV_MAX_PATH];
        for (int k = 0; k < NAV_MAX_PATH; k++) {
            leg_sw[k] = -1;
            leg_pin[k] = false;
        }
        int ln = 0;
        if (!plan_unified_route_3d_raw(e, cur, next, leg, leg_sw, leg_pin,
                                       &ln) ||
            ln <= 0) {
            return 0;
        }
        /* A waypoint that is not the final target is a passing joint, not a
           stop: unpin it and let the shared smoothing pass curve through it. */
        bool intermediate = i + 1 < targets;
        for (int k = 0; k < ln && n < max; k++) {
            bool duplicate =
                n > 0 && raw_sw[n - 1] == leg_sw[k] &&
                fabsf(raw[n - 1].z - leg[k].z) < 1e-6f &&
                v3_dist_2d(raw[n - 1], leg[k]) <= 0.01f;
            if (duplicate) {
                if (k == ln - 1 && intermediate) {
                    raw_pin[n - 1] = false;
                    raw_tight[n - 1] = true;
                }
                continue;
            }
            raw[n] = leg[k];
            raw_sw[n] = leg_sw[k];
            raw_pin[n] = leg_pin[k];
            raw_tight[n] = false;
            if (k == ln - 1 && intermediate) {
                raw_pin[n] = false;
                raw_tight[n] = true;
            }
            n++;
        }
        for (int k = 1; k < ln; k++) {
            if (floor_of_z(e, leg[k].z) != floor_of_z(e, leg[k - 1].z)) {
                cross = true;
            }
        }
        cur = next;
        if (n >= max) break;
    }
    if (n <= 0) return 0;
    smooth_route_3d(e, raw, raw_sw, raw_pin, raw_tight, &n);
    int outn = n < max ? n : max;
    for (int i = 0; i < outn; i++) {
        out[i] = v3_xy(raw[i]);
        out_z[i] = raw[i].z;
        out_sw[i] = raw_sw[i];
    }
    if (out_cross) *out_cross = cross;
    if (trace_player_on()) {
        fprintf(stderr, "WAYPOINT_PATH targets=%d points=%d exact=%d\n",
                targets, outn, cross ? 1 : 0);
    }
    return outn;
}

static void execute_waypoints(Editor* e) {
    if (e->player_floor < 0 || e->player_waypoint_count <= 0) {
        set_status(e, true, "No waypoints queued");
        return;
    }
    if (e->floor_index != e->player_floor &&
        !enter_floor(e, e->player_floor)) {
        set_status(e, true, "No path through those waypoints");
        return;
    }
    Vec2 pts[NAV_MAX_PATH];
    float zs[NAV_MAX_PATH];
    int sws[NAV_MAX_PATH];
    bool cross = false;
    int n = build_waypoint_path(e, false, v3(0.0f, 0.0f, 0.0f), pts, zs, sws,
                                NAV_MAX_PATH, &cross);
    if (n <= 0 || !start_player_vec_path(e, pts, zs, sws, n)) {
        set_status(e, true, "No path through those waypoints");
        return;
    }
    e->view_manual_floor = false;
    clear_cross_route(e);
    int transitions = 0;
    for (int i = 1; i < n; i++) {
        if (floor_of_z(e, zs[i]) != floor_of_z(e, zs[i - 1])) transitions++;
    }
    if (cross && transitions > 0) {
        e->cross_route.active = true;
        e->cross_route.transition_count = transitions;
        e->cross_route.transitions_done = 0;
    }
    if (trace_player_on()) {
        fprintf(stderr, "GOAL floor=%d pos=(%.3f,%.3f) z=%.4f\n",
                floor_of_z(e, zs[n - 1]), pts[n - 1].x, pts[n - 1].y,
                zs[n - 1]);
    }
    trim_path_start(e, NAV_MAX_PATH);
    if (trace_player_on()) {
        fprintf(stderr,
                "WALK count=%d first=(%.3f,%.3f) last=(%.3f,%.3f) z=%.4f\n",
                e->player_path_count, e->player_path[0].x,
                e->player_path[0].y,
                e->player_path[e->player_path_count - 1].x,
                e->player_path[e->player_path_count - 1].y,
                e->player_path_z[e->player_path_count - 1]);
    }
    int waypoints = e->player_waypoint_count;
    set_status(e, false, "Walking %d waypoint%s", waypoints,
               waypoints == 1 ? "" : "s");
}

/* A target on a floor the player does not stand on. One click marks it and a
   double-click plans the route and starts the walk. */
static void cross_target_click(Editor* e, Vec2 world, bool double_click) {
    ensure_nav(e);
    if (!e->nav_ready) {
        set_status(e, true, "No navigation grid for this level");
        return;
    }
    RouteEndpoint3D ep;
    if (!resolve_endpoint_3d(e, current_view_z(e), world, false, &ep)) {
        set_status(e, true, "Click a walkable nav cell");
        return;
    }
    if (e->player_moving) {
        e->player_moving = false;
        e->player_pivot = false;
        e->player_path_count = 0;
        e->player_path_index = 0;
    }
    clear_waypoints(e);
    clear_cross_route(e);
    e->cross_target.present = true;
    e->cross_target.floor = floor_of_z(e, ep.pos.z);
    e->cross_target.pos = v3_xy(ep.pos);
    e->cross_target.z = ep.pos.z;
    if (trace_player_on()) {
        fprintf(stderr, "TARGET floor=%d pos=(%.3f,%.3f) z=%.4f\n",
                e->cross_target.floor, e->cross_target.pos.x,
                e->cross_target.pos.y, e->cross_target.z);
    }
    if (double_click) {
        if (!start_cross_route(e)) {
            set_status(e, true, "No cross-floor route to that target");
        }
        return;
    }
    set_status(e, false, "Target set on %s; double-click to walk",
               FLOOR_LABELS[e->floor_index]);
}

static bool editor_has_player(const Editor* e) {
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (lv && lv->player_present) return true;
    }
    return false;
}

static void place_player_endpoint_3d(Editor* e, RouteEndpoint3D ep) {
    int owner_floor = floor_of_z(e, ep.pos.z);
    Level* doc = level_for_floor(e, owner_floor);
    if (!doc || !level_place_player(doc, v3_xy(ep.pos), 0.0f)) {
        set_status(e, true, "Could not place the player");
        return;
    }
    doc->player_z = ep.pos.z;
    doc->player_z_set = true;
    enforce_single_player(e, owner_floor);
    e->player_z = ep.pos.z;
    e->player_sw_ref = ep.sw_ref;
    e->player_sw_s = ep.sw_s;
    sync_announced_floor(e);
    e->view_manual_floor = false;
    e->follow_player = true;
    e->camera.center = v3_xy(ep.pos);
    set_status(e, false, "Player placed");
}

/* Shared click handling for the 2D canvas and the 3D picker. The endpoint has
   already been resolved and nav is ready. */
static void player_click_endpoint_3d(Editor* e, RouteEndpoint3D ep,
                                     bool double_click) {
    if (!editor_has_player(e)) {
        place_player_endpoint_3d(e, ep);
        return;
    }
    if (e->player_moving) {
        e->player_moving = false;
        e->player_pivot = false;
        e->player_path_count = 0;
        clear_waypoints(e);
    }
    int target_floor = floor_of_z(e, ep.pos.z);
    bool same_floor = target_floor == e->player_floor;
    int last = e->player_waypoint_count - 1;
    bool matches_last =
        last >= 0 && e->player_waypoint_floors[last] == target_floor &&
        fabsf(e->player_waypoint_z[last] - ep.pos.z) <= 0.01f &&
        v2_dist(e->player_waypoints[last], v3_xy(ep.pos)) <= 0.01f;

    if (same_floor) {
        /* A same-floor click is a plain queued waypoint, not a target. */
        clear_cross_target(e);
    } else {
        e->cross_target.present = true;
        e->cross_target.floor = target_floor;
        e->cross_target.pos = v3_xy(ep.pos);
        e->cross_target.z = ep.pos.z;
    }
    if (trace_player_on()) {
        fprintf(stderr, "TARGET floor=%d pos=(%.3f,%.3f) z=%.4f\n",
                target_floor, ep.pos.x, ep.pos.y, ep.pos.z);
    }

    if (double_click) {
        /* A single cross-floor or mid-stair target uses the cross-route
           start so it reports the stairwell chain and reaches the same
           "Target reached" end state as a double-clicked floor-cell target. */
        bool single_cross =
            !same_floor &&
            (e->player_waypoint_count == 0 ||
             (e->player_waypoint_count == 1 && matches_last));
        if (single_cross) {
            if (!start_cross_route(e)) {
                set_status(e, true, "No cross-floor route to that target");
            }
            return;
        }
        if (!matches_last && !add_waypoint(e, ep.pos)) return;
        execute_waypoints(e);
        return;
    }
    if (!add_waypoint(e, ep.pos) && !same_floor) {
        clear_cross_target(e);
    }
}

static void player_click_play(Editor* e, Vec2 world, bool double_click) {
    if (trace_player_on()) {
        fprintf(stderr, "CLICK world=(%.3f,%.3f) double=%d\n", world.x, world.y,
                double_click ? 1 : 0);
    }
    ensure_nav(e);
    RouteEndpoint3D ep;
    if (!resolve_endpoint_3d(e, current_view_z(e), world, false, &ep)) {
        set_status(e, true, "Click a walkable nav cell");
        return;
    }
    player_click_endpoint_3d(e, ep, double_click);
}

/* The editor keeps at most one player marker across the floor set. */
static void enforce_single_player(Editor* e, int keep_floor) {
    for (int i = 0; i < e->floor_count; i++) {
        if (i == keep_floor) continue;
        Level* level = i == e->floor_index ? &e->level : &e->floor_levels[i];
        level->player_present = false;
    }
    e->player_floor = keep_floor;
}

static void place_player_click(Editor* e, Vec2 world) {
    ensure_nav(e);
    RouteEndpoint3D ep;
    if (!resolve_endpoint_3d(e, current_view_z(e), world, false, &ep)) {
        set_status(e, true, "Click a walkable nav cell");
        return;
    }
    int owner_floor = floor_of_z(e, ep.pos.z);
    Level* doc = level_for_floor(e, owner_floor);
    if (!doc || !level_place_player(doc, v3_xy(ep.pos), 0.0f)) {
        set_status(e, true, "Could not place the player");
        return;
    }
    doc->player_z = ep.pos.z;
    doc->player_z_set = true;
    enforce_single_player(e, owner_floor);
    e->player_z = ep.pos.z;
    e->player_sw_ref = ep.sw_ref;
    e->player_sw_s = ep.sw_s;
    sync_announced_floor(e);
    e->player_place_pending = false;
    e->follow_player = false;
    commit(e, "Player placed");
    set_status(e, false, "Player placed");
}

/* The player keeps moving on the floor that owns it, even while another floor
   is being viewed. The active document is only used when it is that floor. */
static Level* player_move_level(Editor* e) {
    if (e->player_floor >= 0 && e->player_floor < e->floor_count &&
        e->player_floor != e->floor_index) {
        return &e->floor_levels[e->player_floor];
    }
    return &e->level;
}

static void stair_transition_message(char* out, size_t cap, int from_floor,
                                     int to_floor) {
    if (to_floor > from_floor) {
        snprintf(out, cap, "Stairs up to %s", FLOOR_LABELS[to_floor]);
    } else {
        snprintf(out, cap, "Stairs down to %s", FLOOR_LABELS[to_floor]);
    }
}

static void clear_cross_route(Editor* e) {
    e->cross_route.active = false;
    e->cross_route.transition_count = 0;
    e->cross_route.transitions_done = 0;
}

/* The marker and the route are separate: reaching the target clears the route
   but keeps the marker on the target floor. */
static void clear_cross_target(Editor* e) {
    e->cross_target.present = false;
    e->cross_target.floor = -1;
    e->cross_target.z = 0.0f;
    clear_cross_route(e);
}

/* Moves the single player marker into the document that owns its current
   elevation, without changing its world position or heading. */
/* True when the stairwell the player is traversing owns a landing at this
   elevation. This distinguishes a real 1.5F / 2.5F landing from a
   single-flight straight stair that merely crosses the half height. */
static bool stairwell_has_landing_at_z(const Editor* e, int sw_ref, float z) {
    const Stairwell* sw =
        sw_ref >= 0 ? stairwell_by_ref_const(e, sw_ref) : NULL;
    if (!sw) return false;
    for (int k = 0; k < sw->landing_count; k++) {
        if (fabsf(sw->landings[k].z - z) <= 0.55f) return true;
    }
    return false;
}

/* True when the 3D point sits on any intermediate landing rather than on a
   sloped flight. Scanning every record also covers a landing whose owner
   reference is momentarily being refreshed during a floor handoff. */
static bool stairwell_point_is_landing(const Editor* e, Vec2 p, float z) {
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            for (int k = 0; k < sw->landing_count; k++) {
                Rect r = sw->landings[k].rect;
                r.min.x -= 0.5f;
                r.min.y -= 0.5f;
                r.max.x += 0.5f;
                r.max.y += 0.5f;
                if (rect_contains(r, p) &&
                    fabsf(sw->landings[k].z - z) <= 0.55f) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool sync_player_floor_owner(Editor* e, Vec2 pos, float heading) {
    int new_floor = floor_of_z(e, e->player_z);
    Level* source = player_move_level(e);
    if (!source || !source->player_present) return false;
    source->player_pos = pos;
    source->player_heading = heading;
    source->player_z = e->player_z;
    source->player_z_set =
        fabsf(e->player_z - roundf(e->player_z)) > 0.001f;
    if (new_floor == e->player_floor) return true;

    int old_floor = e->player_floor;
    Level* dest = level_for_floor(e, new_floor);
    if (!dest) return false;
    source->player_present = false;
    dest->player_present = true;
    dest->player_pos = pos;
    dest->player_heading = heading;
    dest->player_z = e->player_z;
    dest->player_z_set = source->player_z_set;
    e->player_floor = new_floor;
    enforce_single_player(e, new_floor);
    if (new_floor != e->floor_index && !e->view_manual_floor) {
        if (!enter_floor(e, new_floor)) {
            dest->player_present = false;
            source->player_present = true;
            e->player_floor = old_floor;
            enforce_single_player(e, old_floor);
            return false;
        }
        e->follow_player = true;
    }
    char message[96];
    if (fabsf(e->player_z - roundf(e->player_z)) > 0.05f) {
        bool on_landing = stairwell_has_landing_at_z(
            e, e->player_sw_ref, e->player_z);
        if (!on_landing && e->player_sw_ref < 0) {
            /* Fallback for a handoff frame where the reference has not been
               re-derived yet. */
            on_landing = stairwell_point_is_landing(e, pos, e->player_z);
        }
        if (on_landing) {
            snprintf(message, sizeof message, "Mid-landing %.1fF",
                     e->player_z + 1.0f);
        } else if (new_floor > old_floor) {
            snprintf(message, sizeof message, "Climbing to %s",
                     FLOOR_LABELS[new_floor]);
        } else {
            snprintf(message, sizeof message, "Descending to %s",
                     FLOOR_LABELS[new_floor]);
        }
    } else if (e->player_sw_ref < 0) {
        snprintf(message, sizeof message, "Ladder %s to %s",
                 new_floor > old_floor ? "up" : "down",
                 FLOOR_LABELS[new_floor]);
    } else {
        stair_transition_message(message, sizeof message, old_floor, new_floor);
    }
    set_status(e, false, "%s", message);
    return true;
}

/* Starts the planned route from the player's own floor. */
static bool start_cross_route(Editor* e) {
    if (e->player_floor < 0 || !e->cross_target.present) return false;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return false;
    RouteEndpoint3D start;
    if (!resolve_endpoint_3d(e, e->player_z, owner->player_pos, true, &start)) {
        return false;
    }
    start.pos.z = e->player_z;
    start.sw_ref = e->player_sw_ref;
    start.sw_s = e->player_sw_s;
    RouteEndpoint3D goal;
    if (!resolve_endpoint_3d(e, e->cross_target.z, e->cross_target.pos,
                             false, &goal)) {
        return false;
    }
    goal.pos.z = e->cross_target.z;
    Vec2 points[NAV_MAX_PATH];
    float zs[NAV_MAX_PATH];
    int sws[NAV_MAX_PATH];
    int count = 0;
    int transitions = 0;
    if (!plan_route_to(e, start, goal, points, zs, sws, &count,
                       &transitions) ||
        count <= 0) {
        return false;
    }
    if (e->floor_index != e->player_floor) {
        if (!enter_floor(e, e->player_floor)) return false;
    }
    e->view_manual_floor = false;
    if (!start_player_vec_path(e, points, zs, sws, count)) return false;
    (void)trim_path_start(e, NAV_MAX_PATH);
    clear_waypoints(e);
    e->cross_route.active = true;
    e->cross_route.transition_count = transitions;
    e->cross_route.transitions_done = 0;
    set_status(e, false, "Walking to %s through %d stairwell%s",
               FLOOR_LABELS[e->cross_target.floor], transitions,
               transitions == 1 ? "" : "s");
    if (trace_player_on()) {
        fprintf(stderr,
                "ROUTE start_floor=%d target_floor=%d target=(%.3f,%.3f) "
                "points=%d stairs=%d\n",
                e->player_floor, e->cross_target.floor,
                e->cross_target.pos.x, e->cross_target.pos.y,
                e->player_path_count, transitions);
        for (int i = 0; i < e->player_path_count; i++) {
            fprintf(stderr,
                    "ROUTE_POINT i=%d floor=%d x=%.3f y=%.3f z=%.4f sw=%d\n",
                    i, e->player_path_floor[i], e->player_path[i].x,
                    e->player_path[i].y, e->player_path_z[i],
                    e->player_path_sw[i]);
        }
    }
    return true;
}

/* A fast step can pass a waypoint's window and finish beyond it, so test the
   swept segment rather than only the frame's final position. */
static void update_waypoint_progress(Editor* e, Vec2 from, Vec2 to) {
    while (e->player_waypoint_count > 0 &&
           fabsf(e->player_waypoint_z[0] - e->player_z) < 0.75f &&
           point_segment_dist(e->player_waypoints[0], from, to) < 2.0f) {
        if (trace_player_on()) {
            fprintf(stderr, "WAYPOINT pop (%.3f,%.3f,%.2f) left=%d\n",
                    e->player_waypoints[0].x, e->player_waypoints[0].y,
                    e->player_waypoint_z[0], e->player_waypoint_count - 1);
        }
        for (int i = 1; i < e->player_waypoint_count; i++) {
            e->player_waypoints[i - 1] = e->player_waypoints[i];
            e->player_waypoint_z[i - 1] = e->player_waypoint_z[i];
            e->player_waypoint_colors[i - 1] = e->player_waypoint_colors[i];
            e->player_waypoint_floors[i - 1] = e->player_waypoint_floors[i];
        }
        e->player_waypoint_count--;
        e->preview_count = 0;
    }
}

/* The cross-fade weights used by both rendering and the runtime trace. */
static void crossfade_alphas(const Editor* e, float* out_lo, float* out_hi) {
    const Level* player_owner =
        e->player_floor >= 0 ? level_for_floor_const(e, e->player_floor)
                             : NULL;
    float view_z = (float)e->floor_index;
    if (player_owner && player_owner->player_present) {
        view_z = current_view_z(e);
    }
    int f_lo = (int)floorf(view_z);
    if (f_lo < 0) f_lo = 0;
    if (f_lo > e->floor_count - 1) f_lo = e->floor_count - 1;
    int f_hi = f_lo + 1;
    if (f_hi > e->floor_count - 1) f_hi = e->floor_count - 1;
    float frac = f_lo == f_hi ? 0.0f : clampf(view_z - (float)f_lo, 0.0f, 1.0f);
    if (out_lo) *out_lo = 1.0f - frac;
    if (out_hi) *out_hi = frac;
}

static void trace_player_line(Editor* e, float dt) {
    if (!trace_player_on()) return;
    Level* level = player_move_level(e);
    float step_dt = dt > 0.05f ? 0.05f : dt;
    float lo = 1.0f;
    float hi = 0.0f;
    crossfade_alphas(e, &lo, &hi);
    fprintf(stderr,
            "PLAYER dt=%.4f step_dt=%.4f floor=%d x=%.3f y=%.3f z=%.4f "
            "heading=%.4f moving=%d index=%d count=%d route=%d sw=%d "
            "alpha_lo=%.3f alpha_hi=%.3f\n",
            dt, step_dt, e->player_floor, level->player_pos.x,
            level->player_pos.y, e->player_z, level->player_heading,
            e->player_moving ? 1 : 0, e->player_path_index,
            e->player_path_count, e->cross_route.active ? 1 : 0,
            e->player_sw_ref, lo, hi);
}

static void update_player_step(Editor* e, float dt) {
    if (!e->play_mode || !e->player_moving) return;
    if (dt <= 0.0f) return;
    if (dt > 0.05f) dt = 0.05f;
    Level* level = player_move_level(e);
    if (!level->player_present || e->player_path_count <= 0) {
        e->player_moving = false;
        return;
    }
    Vec2 pos = level->player_pos;
    float heading = level->player_heading;
    float z = e->player_z;
    float remaining = PLAYER_SPEED * dt;
    /* One turn budget per rendered frame, shared by every short path segment
       consumed this frame, so a dense stairwell polyline cannot turn multiple
       times faster than PLAYER_TURN_RATE. */
    float turn_budget = e->player_pivot ? 0.0f : PLAYER_TURN_RATE * dt;

    while (e->player_path_index < e->player_path_count) {
        Vec2 next = e->player_path[e->player_path_index];
        float next_z = e->player_path_z[e->player_path_index];
        Vec3 cur3 = v3(pos.x, pos.y, z);
        Vec3 next3 = v3(next.x, next.y, next_z);
        float seg_len = v3_dist_scaled(cur3, next3, STAIRWELL_STORY_HEIGHT);
        if (seg_len <= 0.0001f) {
            z = next_z;
            e->player_path_index++;
            continue;
        }
        float flat_len = v3_dist_2d(cur3, next3);
        Vec2 dir = flat_len > 1e-4f
                       ? v2_scale(v2_sub(next, pos), 1.0f / flat_len)
                       : v2(0.0f, 0.0f);
        float desired = flat_len > 1e-4f ? atan2f(dir.x, -dir.y) : heading;
        float err = angle_delta(heading, desired);
        if (e->player_pivot) {
            float turn = PLAYER_TURN_RATE * dt;
            heading += clampf(err, -turn, turn);
            if (fabsf(err) <= turn) {
                heading = desired;
                e->player_pivot = false;
                turn_budget = PLAYER_TURN_RATE * dt;
            }
            remaining = 0.0f;
            break;
        }
        float applied = clampf(err, -turn_budget, turn_budget);
        heading += applied;
        turn_budget -= fabsf(applied);
        Vec2 from = pos;
        float prev_z = z;
        int seg_sw = e->player_path_sw[e->player_path_index];
        if (seg_len <= remaining) {
            pos = next;
            z = next_z;
            remaining -= seg_len;
            e->player_path_index++;
        } else {
            float t = remaining / seg_len;
            pos = v2_lerp(pos, next, t);
            z = lerpf(z, next_z, t);
            remaining = 0.0f;
        }
        announce_stair_milestone(e, prev_z, z);
        level->player_pos = pos;
        level->player_heading = heading;
        level->player_z = z;
        level->player_z_set = fabsf(z - roundf(z)) > 0.001f;
        e->player_z = z;
        if (seg_sw >= 0) e->player_sw_ref = seg_sw;
        update_player_sw_state(e);
        update_waypoint_progress(e, from, pos);
        if (!sync_player_floor_owner(e, pos, heading)) {
            e->player_moving = false;
            return;
        }
        level = player_move_level(e);
        if (remaining <= 0.0f) break;
    }

    if (e->player_path_index < e->player_path_count) {
        level = player_move_level(e);
        if (level && level->player_present) {
            level->player_pos = pos;
            level->player_heading = heading;
            level->player_z = z;
            level->player_z_set = fabsf(z - roundf(z)) > 0.001f;
        }
    }

    if (e->player_path_index >= e->player_path_count) {
        Vec2 last = e->player_path[e->player_path_count - 1];
        float last_z = e->player_path_z[e->player_path_count - 1];
        bool arrived = v2_dist(pos, last) <= 0.75f &&
                       fabsf(z - last_z) <= 0.3f;
        if (arrived) {
            pos = last;
            z = last_z;
            level = player_move_level(e);
            level->player_pos = pos;
            level->player_z = z;
            level->player_z_set = fabsf(z - roundf(z)) > 0.001f;
            e->player_z = z;
            e->player_sw_ref = e->player_path_sw[e->player_path_count - 1];
            sync_player_floor_owner(e, pos, heading);
        }
        if (arrived && e->cross_route.active) {
            clear_cross_route(e);
            set_status(e, false, "Target reached");
        }
        if (arrived) {
            update_player_sw_state(e);
        }
        clear_waypoints(e);
        e->player_moving = false;
        e->player_pivot = false;
        e->player_path_count = 0;
        return;
    }
}

static void update_player(Editor* e, float dt) {
    bool was_moving = e->player_moving;
    update_player_step(e, dt);
    if (was_moving || e->player_moving || e->cross_route.active) {
        trace_player_line(e, dt);
    }
}

/* Start one fixed 3D walk for tools/verify_stair_smooth.sh. The double-click
   handler runs unchanged. Only the mouse event is skipped, and the level
   files place the single player. */
static void cross_repro_frame(Editor* e) {
    static int stage = 0;
    const char* mode = getenv("INK_REPRO_CROSS");
    if (!mode || !mode[0]) return;
    const char* zoom_env = getenv("INK_REPRO_ZOOM");
    if (zoom_env && zoom_env[0]) {
        float zoom;
        if (sscanf(zoom_env, "%f", &zoom) == 1 && zoom > 0.0f) {
            e->camera.zoom = zoom;
        }
    }
    if (stage == 0) {
        bool reverse = strcmp(mode, "reverse") == 0;
        int target_floor = reverse ? 0 : 2;
        Vec2 target = reverse ? v2(316.0f, -76.0f) : v2(296.0f, -95.5f);
        const char* target_env = getenv("INK_REPRO_TARGET");
        if (target_env && target_env[0]) {
            float tx, ty;
            if (sscanf(target_env, "%f,%f", &tx, &ty) == 2) {
                target = v2(tx, ty);
            }
        }
        const char* floor_env = getenv("INK_REPRO_TARGET_FLOOR");
        if (floor_env && floor_env[0]) {
            int f;
            if (sscanf(floor_env, "%d", &f) == 1) target_floor = f;
        }
        set_play_mode(e, true);
        e->play_debug = true;
        if (e->floor_index != target_floor) enter_floor(e, target_floor);
        const char* play_click = getenv("INK_REPRO_PLAY_CLICK");
        if (play_click && play_click[0]) {
            player_click_play(e, target, true);
        } else {
            cross_target_click(e, target, true);
        }
        if (trace_player_on()) {
            fprintf(stderr,
                    "REPRO mode=%s target_floor=%d target=(%.3f,%.3f) "
                    "target_z=%.3f started=%d\n",
                    mode, target_floor, target.x, target.y,
                    e->cross_target.z, e->cross_route.active ? 1 : 0);
            trace_player_line(e, 0.0f);
        }
        stage = e->cross_route.active ? 1 : 2;
        if (stage == 2) {
            fprintf(stderr, "REPRO did not start\n");
            sapp_quit();
        }
        return;
    }
    if (stage == 1 && !e->player_moving && !e->cross_route.active) {
        trace_player_line(e, 0.0f);
        fprintf(stderr, "REPRO done\n");
        stage = 2;
        sapp_quit();
    }
}

static void update_camera(Editor* e, float dt) {
    const Level* player_doc =
        e->player_floor >= 0 ? level_for_floor_const(e, e->player_floor) : NULL;
    if (!e->play_mode || !player_doc || !player_doc->player_present) {
        e->camera_pan_active = false;
        e->camera_zoom_active = false;
        return;
    }
    if (e->camera_zoom_active) {
        float t = 1.0f - expf(-10.0f * dt);
        if (dt <= 0.0f) t = 1.0f;
        e->camera.zoom += (e->camera_zoom_target - e->camera.zoom) * t;
        if (fabsf(e->camera.zoom - e->camera_zoom_target) < 0.01f) {
            e->camera.zoom = e->camera_zoom_target;
            e->camera_zoom_active = false;
        }
    }
    if (e->camera_pan_active && e->follow_player) {
        Vec2 target = player_doc->player_pos;
        e->camera_pan_target = target;
        float t = 1.0f - expf(-10.0f * dt);
        if (dt <= 0.0f) t = 1.0f;
        e->camera.center = v2_lerp(e->camera.center, target, t);
        if (v2_dist(e->camera.center, target) < 0.12f) {
            e->camera.center = target;
            e->camera_pan_active = false;
        }
    } else if (e->follow_player && e->player_moving) {
        e->camera.center = player_doc->player_pos;
    }
}

static void update_player_preview(Editor* e) {
    if (!e->play_mode || !e->nav_ready || e->player_floor < 0 ||
        e->player_moving) {
        e->preview_count = 0;
        return;
    }
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) {
        e->preview_count = 0;
        return;
    }
    bool player_here = e->player_floor == e->floor_index;
    float view_z = current_view_z(e);

    bool has_hover = false;
    Vec3 hover = v3(0.0f, 0.0f, 0.0f);
    int hover_key = -3;
    if (e->cursor_valid) {
        RouteEndpoint3D ep;
        if (resolve_endpoint_3d(e, view_z, e->cursor_world, false, &ep)) {
            has_hover = true;
            hover = ep.pos;
            hover_key = ep.nav_cell >= 0 ? ep.nav_cell : -4;
        }
    }

    bool has_queue = e->player_waypoint_count > 0;
    bool has_cross = e->cross_target.present;
    if (!has_hover && !has_queue && !has_cross) {
        /* No hover target, queue, or placed target: keep the last valid
           preview rather than clearing it whenever the cursor crosses a
           wall. */
        if (e->preview_count > 0 && e->preview_floor == e->floor_index) return;
        e->preview_count = 0;
        return;
    }

    bool use_extra = false;
    Vec3 target3 = v3(0.0f, 0.0f, 0.0f);
    int goal_key = -3;
    if (has_hover) {
        use_extra = true;
        target3 = hover;
        goal_key = hover_key;
    } else if (has_queue) {
        int last = e->player_waypoint_count - 1;
        target3 = v3(e->player_waypoints[last].x, e->player_waypoints[last].y,
                     e->player_waypoint_z[last]);
        goal_key = -5;
    } else {
        use_extra = true;
        target3 = v3(e->cross_target.pos.x, e->cross_target.pos.y,
                     e->cross_target.z);
        goal_key = -2;
    }

    if (e->preview_count > 0 && e->preview_floor == e->floor_index &&
        e->preview_goal == goal_key &&
        e->preview_wp_count == e->player_waypoint_count &&
        v2_dist(e->preview_target, v3_xy(target3)) <= 0.01f &&
        fabsf(e->preview_z[e->preview_count - 1] - target3.z) < 0.01f) {
        return;
    }

    Vec2 pts[NAV_MAX_PATH];
    float zs[NAV_MAX_PATH];
    int sws[NAV_MAX_PATH];
    bool cross = false;
    int count = build_waypoint_path(e, use_extra, target3, pts, zs, sws,
                                    NAV_MAX_PATH, &cross);
    if (count <= 0) {
        if (e->preview_count > 0 && e->preview_floor == e->floor_index) {
            return;
        }
        e->preview_count = 0;
        return;
    }
    e->preview_count = count;
    for (int i = 0; i < count; i++) {
        e->preview_path[i] = pts[i];
        e->preview_z[i] = zs[i];
        e->preview_floors[i] = floor_of_z(e, zs[i]);
    }
    e->preview_cross = cross;
    e->preview_floor = e->floor_index;
    e->preview_goal = goal_key;
    e->preview_target = v3_xy(target3);
    e->preview_start = -1;
    e->preview_wp_count = e->player_waypoint_count;
    if (trace_player_on() && !player_here) {
        fprintf(stderr,
                "PREVIEW_CROSS player_floor=%d view_floor=%d target=(%.3f,%.3f,"
                "%.3f) points=%d end=(%.3f,%.3f,%.3f)\n",
                e->player_floor, e->floor_index, target3.x, target3.y,
                target3.z, count, e->preview_path[count - 1].x,
                e->preview_path[count - 1].y, e->preview_z[count - 1]);
    }
}

/* Every stairwell visible on the active floor whose box contains the point,
   in the same order hit_test prefers (higher owner floor, newer record first).
   Used to cycle through stacked stairwells that share one 2D footprint. */
/* Removes the selected doors, labels, stairs, and stairwells. Walls go only when
   asked, because a marked section owns the wall otherwise. */
/* Cuts every marked section in one history step. Sections on one wall run from
   the far end back: each cut keeps the near piece on the same wall id, so the
   next section's original parameters still map by dividing by the new end. */
/* Delete acts on both selections. It cuts every marked section and removes the
   selected doors, labels, and stairs, all in one history step. Whole selected
   walls go only when no section is marked, because a section owns its wall. */
typedef struct {
    int walls, shapes, doors, labels, stairs, teleports, stairwells;
} LevelCounts;

static LevelCounts level_counts(const Level* level) {
    return (LevelCounts){
        level->wall_count,
        level->shape_count,
        level->door_count,
        level->label_count,
        level->stairs_count,
        level->teleport_count,
        level->stairwell_count,
    };
}

static bool counts_equal(LevelCounts a, LevelCounts b) {
    return a.walls == b.walls && a.shapes == b.shapes &&
           a.doors == b.doors && a.labels == b.labels &&
           a.stairs == b.stairs && a.teleports == b.teleports &&
           a.stairwells == b.stairwells;
}

static void sel_after_history(Editor* e, LevelCounts before) {
    if (!counts_equal(before, level_counts(&e->level))) sel_clear(e);
    else sel_prune(e);
}

static void do_undo(Editor* e) {
    if (gesture_is_drag(e)) { set_status(e, false, "Finish the drag before undoing"); return; }
    if (!history_can_undo(&e->floor_history[e->floor_index])) { set_status(e, false, "Nothing to undo"); return; }
    LevelCounts before = level_counts(&e->level);
    cancel_gesture(e);
    history_undo(&e->floor_history[e->floor_index], &e->level);
    invalidate_nav(e, e->floor_index);
    sel_after_history(e, before);
    span_clear(e);
    e->label_buf_ready = false;
    set_status(e, false, "Undo");
}

static void do_redo(Editor* e) {
    if (gesture_is_drag(e)) { set_status(e, false, "Finish the drag before redoing"); return; }
    if (!history_can_redo(&e->floor_history[e->floor_index])) { set_status(e, false, "Nothing to redo"); return; }
    LevelCounts before = level_counts(&e->level);
    cancel_gesture(e);
    history_redo(&e->floor_history[e->floor_index], &e->level);
    invalidate_nav(e, e->floor_index);
    sel_after_history(e, before);
    span_clear(e);
    e->label_buf_ready = false;
    set_status(e, false, "Redo");
}

static void reset_player_runtime(Editor* e) {
    e->play_mode = false;
    e->paused = false;
    e->player_place_pending = false;
    invalidate_all_nav(e);
    e->player_moving = false;
    e->player_pivot = false;
    e->player_path_count = 0;
    e->player_path_index = 0;
    e->player_waypoint_count = 0;
    e->follow_player = false;
    e->camera_pan_active = false;
    e->camera_zoom_active = false;
    e->preview_count = 0;
    e->preview_start = -1;
    e->preview_goal = -1;
    e->player_sw_ref = -1;
    e->player_sw_s = 0.0f;
    e->player_z = 0.0f;
    e->player_announced_floor = -1;
    e->view_manual_floor = false;
    clear_cross_target(e);
}

static void new_level(Editor* e) {
    reset_player_runtime(e);
    e->floor_count = 1;
    e->floor_index = 0;
    e->floor_loaded[0] = true;
    e->player_floor = -1;
    level_init(&e->level);
    reset_onion_editor(e);
    history_reset(&e->floor_history[e->floor_index], &e->level);
    sel_clear(e);
    span_clear(e);
    cancel_gesture(e);
    snprintf(e->current_path, sizeof e->current_path, "%s", "levels/untitled.lvl");
    e->fit_pending = true;
    set_status(e, false, "New level");
}

static bool save_level_as(Editor* e, const char* path) {
    LevelError err;
    char target[512];
    snprintf(target, sizeof target, "%s", path);
    store_onion_state(e);
    if (!level_save(&e->level, target, &err)) {
        snprintf(e->modal_error, sizeof e->modal_error, "%s", err.message);
        set_status(e, true, "Save failed: %s", err.message);
        return false;
    }
    snprintf(e->current_path, sizeof e->current_path, "%s", target);
    if (e->floor_index >= 0 && e->floor_index < FLOOR_MAX) {
        snprintf(e->floor_paths[e->floor_index],
                 sizeof e->floor_paths[e->floor_index], "%s", target);
        e->floor_loaded[e->floor_index] = true;
        e->floor_levels[e->floor_index] = e->level;
    }
    set_status(e, false, "Saved %s", path);
    e->modal_error[0] = '\0';
    return true;
}

static bool open_level(Editor* e, const char* path) {
    LevelError err;
    Level loaded;
    level_init(&loaded);
    if (!level_load(&loaded, path, &err)) {
        snprintf(e->modal_error, sizeof e->modal_error, "%s", err.message);
        set_status(e, true, "Open failed: %s", err.message);
        return false;
    }
    e->level = loaded;
    e->floor_count = 1;
    e->floor_index = 0;
    e->floor_loaded[0] = true;
    e->player_floor = e->level.player_present ? 0 : -1;
    snprintf(e->floor_paths[0], sizeof e->floor_paths[0], "%s", path);
    history_reset(&e->floor_history[e->floor_index], &e->level);
    restore_onion_state(e);
    reset_player_runtime(e);
    sel_clear(e);
    span_clear(e);
    cancel_gesture(e);
    snprintf(e->current_path, sizeof e->current_path, "%s", path);
    e->fit_pending = true;
    e->modal_error[0] = '\0';
    e->label_buf_ready = false;
    set_status(e, false, "Opened %s", path);
    return true;
}

static void apply_theme(void) {
    ImGuiStyle* s = igGetStyle();
    s->WindowRounding = 3.0f;
    s->ChildRounding = 3.0f;
    s->FrameRounding = 3.0f;
    s->PopupRounding = 3.0f;
    s->ScrollbarRounding = 3.0f;
    s->GrabRounding = 3.0f;
    s->TabRounding = 3.0f;
    s->WindowPadding = (ImVec2){ 12.0f, 12.0f };
    s->FramePadding = (ImVec2){ 8.0f, 4.0f };
    s->ItemSpacing = (ImVec2){ 8.0f, 4.0f };
    s->ItemInnerSpacing = (ImVec2){ 6.0f, 4.0f };
    s->WindowBorderSize = 1.0f;
    s->FrameBorderSize = 0.0f;
    s->PopupBorderSize = 1.0f;
    s->ScrollbarSize = 10.0f;
    s->GrabMinSize = 12.0f;

    s->Colors[ImGuiCol_Text] = v4c(TEXT_COL, 1.0f);
    s->Colors[ImGuiCol_TextDisabled] = v4c(0x6f757c, 1.0f);
    s->Colors[ImGuiCol_WindowBg] = v4c(WINDOW_BG, 1.0f);
    s->Colors[ImGuiCol_ChildBg] = v4c(WINDOW_BG, 1.0f);
    s->Colors[ImGuiCol_PopupBg] = v4c(PANEL_BG, 1.0f);
    s->Colors[ImGuiCol_Border] = v4c(BORDER_COL, 1.0f);
    s->Colors[ImGuiCol_BorderShadow] = v4c(0x000000, 0.0f);
    s->Colors[ImGuiCol_FrameBg] = v4c(0x20242a, 1.0f);
    s->Colors[ImGuiCol_FrameBgHovered] = v4c(0x24282e, 1.0f);
    s->Colors[ImGuiCol_FrameBgActive] = v4c(0x2b3037, 1.0f);
    s->Colors[ImGuiCol_TitleBg] = v4c(WINDOW_BG, 1.0f);
    s->Colors[ImGuiCol_TitleBgActive] = v4c(PANEL_BG, 1.0f);
    s->Colors[ImGuiCol_TitleBgCollapsed] = v4c(WINDOW_BG, 1.0f);
    s->Colors[ImGuiCol_MenuBarBg] = v4c(PANEL_BG, 1.0f);
    s->Colors[ImGuiCol_ScrollbarBg] = v4c(WINDOW_BG, 1.0f);
    s->Colors[ImGuiCol_ScrollbarGrab] = v4c(BORDER_COL, 1.0f);
    s->Colors[ImGuiCol_ScrollbarGrabHovered] = v4c(0x3a4048, 1.0f);
    s->Colors[ImGuiCol_ScrollbarGrabActive] = v4c(ACCENT_UI, 1.0f);
    s->Colors[ImGuiCol_CheckMark] = v4c(ACCENT_UI, 1.0f);
    s->Colors[ImGuiCol_SliderGrab] = v4c(ACCENT_UI, 1.0f);
    s->Colors[ImGuiCol_SliderGrabActive] = v4c(ACCENT_COL, 1.0f);
    s->Colors[ImGuiCol_Button] = v4c(FRAME_BG, 1.0f);
    s->Colors[ImGuiCol_ButtonHovered] = v4c(0x24282e, 1.0f);
    s->Colors[ImGuiCol_ButtonActive] = v4c(0x2b3037, 1.0f);
    s->Colors[ImGuiCol_Header] = v4c(0x23272d, 1.0f);
    s->Colors[ImGuiCol_HeaderHovered] = v4c(0x2a3038, 1.0f);
    s->Colors[ImGuiCol_HeaderActive] = v4c(0x34424d, 1.0f);
    s->Colors[ImGuiCol_Separator] = v4c(BORDER_COL, 1.0f);
    s->Colors[ImGuiCol_SeparatorHovered] = v4c(ACCENT_UI, 1.0f);
    s->Colors[ImGuiCol_SeparatorActive] = v4c(ACCENT_COL, 1.0f);
    s->Colors[ImGuiCol_ResizeGrip] = v4c(BORDER_COL, 1.0f);
    s->Colors[ImGuiCol_ResizeGripHovered] = v4c(ACCENT_UI, 1.0f);
    s->Colors[ImGuiCol_ResizeGripActive] = v4c(ACCENT_COL, 1.0f);
    s->Colors[ImGuiCol_TextSelectedBg] = v4c(ACCENT_UI, 0.55f);
    s->Colors[ImGuiCol_NavCursor] = v4c(ACCENT_COL, 0.90f);
    s->Colors[ImGuiCol_ModalWindowDimBg] = v4c(0x000000, 0.62f);
}

static void heading(const char* text) {
    igDummy((ImVec2){ 0.0f, 2.0f });
    igTextColored(v4c(ACCENT_COL, 1.0f), "%s", text);
    igSeparator();
}

static void small_note(const char* text) {
    igPushFontFloat(igGetFont(), 10.0f);
    igPushStyleColorImVec4(ImGuiCol_Text, v4c(MUTED_COL, 1.0f));
    igPushTextWrapPos(0.0f);
    igTextUnformatted(text);
    igPopTextWrapPos();
    igPopStyleColorEx(1);
    igPopFont();
}

static bool tool_button(Editor* e, Tool tool) {
    bool active = e->tool == tool;
    char label[48];
    int number = tool == TOOL_ROOM_COLOR   ? 1
                 : tool == TOOL_DOOR_COLOR ? 2
                 : tool == TOOL_VISIBILITY ? 3
                                           : (int)tool + 1;
    snprintf(label, sizeof label, "%d  %s", number, TOOL_NAMES[tool]);
    igPushStyleColorImVec4(ImGuiCol_Button, active ? v4c(0x2b3f50, 1.0f) : v4c(FRAME_BG, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonHovered, active ? v4c(0x34506a, 1.0f) : v4c(0x24282e, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonActive, active ? v4c(0x3b5c78, 1.0f) : v4c(0x2b3037, 1.0f));
    bool pressed = igButtonEx(label, (ImVec2){ igGetContentRegionAvail().x, 22.0f });
    igPopStyleColorEx(3);
    if (active) {
        ImVec2 p = igGetItemRectMin();
        ImVec2 q = igGetItemRectMax();
        ImDrawList_AddRectEx(igGetWindowDrawList(), p, q, col32(ACCENT_COL), 3.0f, 1.0f, 0);
    }
    return pressed;
}

/* Tread lines across a stair box, faint at the start of the fade and
   brighter at the far end. bottom says the fade starts at the min end of the
   run; the Flip setting moves it to the max end. */
#define STAIR_TREAD_PX 3.0f

/* Draw one procedural 3D stairwell: treads per flight, crisp side rails, and
   (in edit or play-debug) climb chevrons, landing borders, elevation labels,
   and the floor-pair badge. A selected stairwell gets an accent outline and
   corner handles on every resizable component. */
/* Draw every stairwell visible on `floor`. Edit mode draws all of them; play
   mode's cross-fade path passes a per-stairwell alpha instead. */
typedef struct {
    float a, b;
} DoorSpan;

/* Every wall draws at the same faint alpha. A closed shape has no brighter
   or filled state, so history and selection cannot change a line's weight. */
/* Every marked section draws over its wall in the accent colour at double the
   wall width, with a square cap at each end. The wall itself is untouched. */
/* The wall under the pointer and the centre parameter a door would take.
   Snap runs along the wall only, so the ghost stays on the wall line. */
/* A white ghost at the current door width, centred on the projected point
   and clamped to the wall so it matches the door a click will place. */
static void draw_labels_level(const Editor* e, const Level* level,
                              float alpha_scale) {
    ImDrawList* dl = igGetWindowDrawList();
    unsigned alpha = (unsigned)(255.0f * alpha_scale + 0.5f);
    for (int i = 0; i < level->label_count; i++) {
        const Label* l = &level->labels[i];
        if (!l->text[0]) continue;
        if ((e->play_mode || e->preview_hidden) &&
            !level_vis_is_visible(level, l->pos)) {
            continue;
        }
        ImVec2 p = world_to_screen(e, l->pos);
        ImDrawList_AddTextImFontPtrEx(dl, igGetFont(), l->size * e->camera.zoom, p,
                                      col32a(LABEL_COL, alpha), l->text, NULL,
                                      0.0f, NULL);
    }
}

static void draw_labels(const Editor* e) {
    draw_labels_level(e, &e->level, 1.0f);
}

/* The selected external image, fitted to the active floor. It draws under the
   floor skin so both onions can be visible at once. */
/* A faint copy of the checked floor's linework, drawn under the active floor.
   The opacity slider scales every wall, tread, door, and label in the skin. */
/* Edit-mode nav-cell overlay, toggled with N. Open cells get a 50% cyan
   fill and cyan borders; solid cells stay empty. */
static void draw_waypoints(const Editor* e) {
    if (!e->play_mode || e->player_waypoint_count <= 0) return;
    float view_z = current_view_z(e);
    ImDrawList* dl = igGetWindowDrawList();
    ImFont* font = igGetFont();
    for (int i = 0; i < e->player_waypoint_count; i++) {
        float alpha = clampf(1.0f - fabsf(e->player_waypoint_z[i] - view_z), 0.0f,
                             1.0f);
        if (alpha < 0.05f) continue;
        ImVec2 p = world_to_screen(e, e->player_waypoints[i]);
        unsigned rgb = e->player_waypoint_colors[i];
        unsigned a = (unsigned)(235.0f * alpha);
        const float half = 7.0f;
        ImDrawList_AddRectFilledEx(
            dl, (ImVec2){ p.x - half, p.y - half },
            (ImVec2){ p.x + half, p.y + half }, col32a(rgb, a), 0.0f, 0);
        ImDrawList_AddRectEx(
            dl, (ImVec2){ p.x - half - 1.0f, p.y - half - 1.0f },
            (ImVec2){ p.x + half + 1.0f, p.y + half + 1.0f },
            col32a(0xf8f8f2, (unsigned)(210.0f * alpha)), 0.0f, 1.2f, 0);
        char label[8];
        snprintf(label, sizeof label, "%d", i + 1);
        ImVec2 sz = ImFont_CalcTextSizeA(font, 10.0f, FLT_MAX, 0.0f, label);
        ImVec2 tp = { p.x - sz.x * 0.5f, p.y - sz.y * 0.5f };
        ImDrawList_AddTextImFontPtrEx(dl, font, 10.0f, tp,
                                      col32a(0x282a36, a), label, NULL, 0.0f,
                                      NULL);
    }
}

/* Screen points plus the continuous elevation of each one. */
static int append_draw_point(ImVec2* pts, Vec2* world, float* zs, int* floors,
                             int count, ImVec2 p, Vec2 w, float z, int floor,
                             float min_px) {
    if (count > 0 && floors[count - 1] == floor &&
        fabsf(zs[count - 1] - z) < 0.001f) {
        float dx = p.x - pts[count - 1].x;
        float dy = p.y - pts[count - 1].y;
        if (dx * dx + dy * dy < min_px * min_px) return count;
    }
    pts[count] = p;
    world[count] = w;
    zs[count] = z;
    floors[count] = floor;
    return count + 1;
}

/* Segment opacity from vertical distance: full within half a floor, fading to
   zero one full floor away. */
static float route_segment_alpha(float seg_z, float view_z) {
    float dz = fabsf(seg_z - view_z);
    if (dz <= 0.55f) return 1.0f;
    if (dz >= 1.0f) return 0.0f;
    return 1.0f - (dz - 0.55f) / 0.45f;
}

static void draw_player_path(const Editor* e) {
    if (!e->play_mode || e->player_floor < 0) return;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return;
    float view_z = current_view_z(e);

    ImVec2 pts[NAV_MAX_PATH + 2];
    Vec2 world[NAV_MAX_PATH + 2];
    float zs[NAV_MAX_PATH + 2];
    int point_floor[NAV_MAX_PATH + 2];
    int count = 0;
    const float min_px = 3.0f;
    if (e->player_moving && e->player_path_count > 0) {
        count = append_draw_point(
            pts, world, zs, point_floor, count,
            world_to_screen(e, owner->player_pos), owner->player_pos, e->player_z,
            e->player_floor, min_px);
        for (int i = e->player_path_index; i < e->player_path_count; i++) {
            count = append_draw_point(
                pts, world, zs, point_floor, count,
                world_to_screen(e, e->player_path[i]), e->player_path[i],
                e->player_path_z[i], e->player_path_floor[i], min_px);
        }
    } else if (!e->player_moving && e->preview_count > 0) {
        count = append_draw_point(
            pts, world, zs, point_floor, count,
            world_to_screen(e, owner->player_pos), owner->player_pos, e->player_z,
            e->player_floor, min_px);
        for (int i = 0; i < e->preview_count; i++) {
            count = append_draw_point(
                pts, world, zs, point_floor, count,
                world_to_screen(e, e->preview_path[i]), e->preview_path[i],
                e->preview_z[i], e->preview_floors[i], min_px);
        }
    }
    if (count < 2) return;

    /* Tag each point with the waypoint whose leg it belongs to. */
    int target[NAV_MAX_PATH + 2];
    int wp = 0;
    int wp_total = e->player_waypoint_count;
    for (int i = 0; i < count; i++) {
        target[i] = wp < wp_total ? wp : -1;
        if (wp < wp_total &&
            e->player_waypoint_floors[wp] == point_floor[i] &&
            fabsf(e->player_waypoint_z[wp] - zs[i]) < 0.75f &&
            v2_dist(world[i], e->player_waypoints[wp]) <= 2.5f) {
            wp++;
        }
    }

    ImDrawList* dl = igGetWindowDrawList();
    ImDrawFlags flags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedLines;
    int start = 0;
    while (start + 1 < count) {
        float seg_z = 0.5f * (zs[start] + zs[start + 1]);
        float alpha = route_segment_alpha(seg_z, view_z);
        if (alpha < 0.05f) {
            start++;
            continue;
        }
        int color_id = target[start + 1];
        int bucket = (int)(alpha * 8.0f);
        int run_end = start + 1;
        while (run_end + 1 < count) {
            float nz = 0.5f * (zs[run_end] + zs[run_end + 1]);
            float na = route_segment_alpha(nz, view_z);
            if (target[run_end + 1] != color_id ||
                (int)(na * 8.0f) != bucket) {
                break;
            }
            run_end++;
        }
        unsigned rgb = color_id >= 0 ? e->player_waypoint_colors[color_id]
                                     : 0x7df0aa;
        int points_in_run = run_end - start + 1;
        ImDrawList_AddPolyline(dl, pts + start, points_in_run,
                               col32a(rgb, (unsigned)(65.0f * alpha)), 5.0f,
                               0);
        ImDrawList_AddPolyline(dl, pts + start, points_in_run,
                               col32a(rgb, (unsigned)(220.0f * alpha)), 2.0f,
                               0);
        start = run_end;
    }
    dl->Flags = flags;
}

/* A small Dracula-purple dot marks where the active drawing tool will land
   after object and grid snapping. */
/* Wall endpoints draw as small hollow squares in Select, so the corner handles
   are visible without competing with the selection accents. Coincident corners
   draw once. */
static void draw_status_strip(Editor* e) {
    ImDrawList* dl = igGetWindowDrawList();
    float y0 = e->canvas.max.y - STATUS_H;
    ImVec2 pmin = { e->canvas.min.x, y0 };
    ImVec2 pmax = { e->canvas.max.x, e->canvas.max.y };
    ImDrawList_AddRectFilledEx(dl, pmin, pmax, col32a(WINDOW_BG, 244), 0.0f, 0);
    ImDrawList_AddLineEx(dl, pmin, (ImVec2){ pmax.x, y0 }, col32(BORDER_COL), 1.0f, 0);

    ImFont* font = igGetFont();
    const float size = 12.0f;
    float ty = y0 + (STATUS_H - ImFont_CalcTextSizeA(font, size, FLT_MAX, 0.0f, "Xg").y) * 0.5f;
    float x = pmin.x + 12.0f;

    char right[160];
    char snap_text[32];
    if (e->snap) snprintf(snap_text, sizeof snap_text, "snap %.0f", e->grid_size);
    else snprintf(snap_text, sizeof snap_text, "snap off");
    if (e->cursor_valid) {
        snprintf(right, sizeof right, "x %.1f   y %.1f      %.0f%%   %s",
                 e->cursor_world.x, e->cursor_world.y,
                 e->camera.zoom * ZOOM_PERCENT_SCALE,
                 snap_text);
    } else {
        snprintf(right, sizeof right, "x --   y --      %.0f%%   %s",
                 e->camera.zoom * ZOOM_PERCENT_SCALE, snap_text);
    }
    ImVec2 rsz = ImFont_CalcTextSizeA(font, size, FLT_MAX, 0.0f, right);
    float right_x = pmax.x - 12.0f - rsz.x;
    ImDrawList_AddTextImFontPtrEx(dl, font, size,
                                  (ImVec2){ right_x, ty }, col32(0x8a9097), right,
                                  NULL, 0.0f, NULL);

    float clip_right = right_x - 14.0f;
    if (clip_right < pmin.x) clip_right = pmin.x;
    ImDrawList_PushClipRect(dl, pmin, (ImVec2){ clip_right, pmax.y }, true);
    const char* tool = TOOL_NAMES[e->tool];
    const char* hint = TOOL_HINTS[e->tool];
    ImDrawList_AddTextImFontPtrEx(dl, font, size, (ImVec2){ x, ty },
                                  col32(SELECT_COL), tool, NULL, 0.0f, NULL);
    x += ImFont_CalcTextSizeA(font, size, FLT_MAX, 0.0f, tool).x + 2.0f;

    char rest[640];
    if (e->status_error && e->status[0]) {
        snprintf(rest, sizeof rest, "  %s", e->status);
    } else if (e->status[0]) {
        snprintf(rest, sizeof rest, "  %s   |   %s", e->status, hint);
    } else {
        snprintf(rest, sizeof rest, "  %s", hint);
    }
    ImDrawList_AddTextImFontPtrEx(dl, font, size, (ImVec2){ x, ty },
                                  col32(e->status_error ? ERROR_COL : MUTED_COL),
                                  rest, NULL, 0.0f, NULL);
    ImDrawList_PopClipRect(dl);
}

/* Two rectangle rooms that now overlap after a move or a resize become one
   shape. Rectangles are the only drawing primitive, so the moved shape's
   bounds are the rect to union in; the emptied shape is then deleted. */
/* True when the rect covers real area of the polygon, not just its bounding
   box. Every shape is built from grid cells, so a positive overlap of two
   grid-aligned outlines always contains a full cell; a rect that only touches
   an edge contains none. */
/* A rectangle strictly inside an existing room is a new nested outline, not a
   union. Corners must be strictly inside so sharing an outer edge still joins
   the normal way. */
/* True when a's outline already covered real area of b's outline. The merge
   after a drag is for a move that makes rectangles overlap; a shape that was
   already containing another must not swallow it just because it moved a
   little. */
/* Nearest edge of a box within the screen-pixel grab tolerance, or
   STAIR_EDGE_NONE. Corners answer with whichever edge the press is closest to.
   Stairs and flights share the rule. */
/* Nearest resizable edge of any flight or landing in a stairwell. Writes the
   component kind (0 flight, 1 landing), its index, and the edge. */
/* The edge under the press moves; the opposite edge is pinned for the whole
   drag, so the box only ever grows or shrinks along one axis. */
/* The part of a wall the box crosses, in wall parameters. A wall lying
   exactly on a box edge counts as inside, so a drag from the level bounds
   still picks up the outer walls instead of leaving them behind. */
/* Whole-wall marquee test. Both axes are inclusive so touching the box edge
   counts as a hit; a wall can never cross the box without its bounding box
   doing so because every stored wall is axis aligned. */
/* Marks every wall the box crosses. The box corners are already snapped when
   Snap is on, and nothing else is snapped, so each section is exactly the part
   of the wall inside the box. */
/* Partial mode selects whole non-wall objects inside the box and marks the
   crossed part of each wall for cutting. Full mode selects every wall the box
   touches as a whole object, so a box over the map takes every line too. */
/* ---- Line tool ------------------------------------------------------- */

/* Snap a point to an unselected vertex first, then to wall lines on each axis
   independently. out_hit_x/out_hit_y say which axes object snapping claimed. */
/* Object snap wins on the axes it finds a target for; grid snap fills the
   rest. With both toggles off this returns p unchanged. */
/* New geometry uses the full snap chain: nearby object vertices and wall
   lines first, then the grid. Both toggles off leaves the raw cursor. */
/* A line keeps its fixed coordinate and snaps only the free axis, so a
   horizontal or vertical run stays orthogonal. */
/* Consider one moving edge coordinate as an object snap target and keep the
   translation offset of the nearest hit. */
/* Object snap for a rigid move checks every edge and endpoint that moves, not
   just the primary anchor, so a selection's top, left, right, and bottom can
   all land on a wall line or endpoint. The grid still snaps the primary
   anchor, which keeps a group's relative spacing intact. */
/* True once the pointer has moved far enough for a press to count as a drag.
   Until then a press is a click and must leave the document untouched, even
   when the object is not on the current snap grid. */
static void update_drag(Editor* e, bool have_pointer) {
    (void)e;
    (void)have_pointer;
}

static void cancel_transient(Editor* e) {
    (void)e;
}

/* ---- Rectangle and Stairs tools --------------------------------------- */

/* The Rectangle tool follows the same Snap setting as every other tool. */
/* The newest closed shape whose area the rect overlaps takes the union. A rect
   that only touches an edge keeps its own outline, so two rooms that share a
   wall draw that wall once from each side instead of merging into one. */
static void update_shape_drag(Editor* e, bool have_pointer) {
    (void)e;
    (void)have_pointer;
}

/* Nearest wall endpoint to the pointer within the grab radius. Coincident
   corners are one handle, so the wall that answers only names a click target;
   the move itself covers every wall at that point. */
/* The marked section's end handle under the pointer, or 0. A section end is a
   draggable handle, so it is picked before the wall and before the clear that a
   plain press would otherwise do. */
/* A Line press either continues an open chain or waits for the release so a
   plain drag stays a no-op. */
/* The wall under the pointer answers. A click places a white door centred on
   the projected point. No marquee and no menu. */
static int nearest_door(const Editor* e, Vec2 world) {
    const Level* lv = &e->level;
    int best = -1;
    float best_d = 14.0f / fmaxf(e->camera.zoom, 0.05f);
    for (int i = 0; i < lv->door_count; i++) {
        Vec2 c = level_door_center(lv, &lv->doors[i]);
        float d = v2_dist(c, world);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

static void apply_room_color(Editor* e, Vec2 world, bool reset) {
    int room = level_room_at(&e->level, world);
    if (room < 0) {
        set_status(e, true, "Click inside a room region");
        return;
    }
    RoomColor color = reset ? ROOM_COLOR_NONE : e->room_brush;
    if (!level_set_room_color(&e->level, room, color)) return;
    commit(e, reset ? "Room color reset" : "Room color set");
    set_status(e, false, "%s: %s", e->level.rooms[room].name,
               color == ROOM_COLOR_RED   ? "Red"
               : color == ROOM_COLOR_BLUE ? "Blue"
                                          : "Default");
}

static void apply_door_color(Editor* e, Vec2 world, bool cycle) {
    int door = nearest_door(e, world);
    if (door < 0) {
        set_status(e, true, "Click a door");
        return;
    }
    DoorColor color = e->door_brush;
    if (cycle) color = (DoorColor)((e->level.doors[door].color + 1) %
                                   DOOR_COLOR_COUNT);
    if (!level_set_door_color(&e->level, door, color)) return;
    commit(e, "Door color set");
    set_status(e, false, "Door color set");
}

static void apply_visibility(Editor* e, Vec2 world, bool inverse) {
    if (!e->level.vis.initialized) {
        set_status(e, true, "Visibility grid is not initialized");
        return;
    }
    bool want = inverse ? !e->vis_show_cells : e->vis_show_cells;
    int changed = 0;
    if (e->vis_mode == 2) {
        int room = level_room_at(&e->level, world);
        if (room >= 0) changed = level_vis_set_room(&e->level, room, want);
    } else {
        float half = VIS_CELL_SIZE * (float)e->vis_brush * 0.5f;
        Rect r = { { world.x - half, world.y - half },
                   { world.x + half, world.y + half } };
        changed = level_vis_set_rect(&e->level, r, want);
    }
    if (changed > 0) {
        commit(e, want ? "Cells shown" : "Cells hidden");
        e->floor_nav_valid[e->floor_index] = false;
        e->nav_ready = false;
    }
}

static void handle_canvas_input(Editor* e, bool hovered, bool have_pointer) {
    ImGuiIO* io = igGetIO();
    if (e->modal != MODAL_NONE) return;
    if (!have_pointer) {
        /* Nothing to hover or drag toward, but a drag that was under way still
           has to end at its last applied position. */
        update_drag(e, false);
        e->cursor_valid = false;
        return;
    }

    Vec2 world = screen_to_world(e, io->MousePos);
    if (hovered) {
        e->cursor_world = world;
        e->cursor_valid = true;
    } else if (!gesture_is_drag(e)) {
        e->cursor_valid = false;
    }

    /* A transform drag must end even if the button is released over a panel
       or outside the canvas. */
    if ((e->image_onion_scaling || e->image_onion_dragging ||
         e->image_onion_pivot_dragging) && !io->MouseDown[0]) {
        e->image_onion_scaling = false;
        e->image_onion_dragging = false;
        e->image_onion_pivot_dragging = false;
    }

    /* In image-transform mode the canvas drives the image transform instead
       of the camera or a tool. */
    if (hovered && !e->play_mode && e->image_onion_edit &&
        e->image_onion_on && e->image_onion_texture) {
        if (io->MouseWheel != 0.0f) {
            scale_image_onion_about(e, image_onion_pivot_point(e),
                                    powf(1.18f, io->MouseWheel));
            e->camera_pan_active = false;
            e->camera_zoom_active = false;
            return;
        }
        if (!e->pan_active && io->KeyCtrl && io->MouseDown[0]) {
            if (!e->image_onion_pivot_dragging) {
                e->image_onion_pivot_dragging = true;
                set_status(e, false,
                           "Drag to reposition the image scaling pivot");
            }
            e->image_onion_pivot = world;
            e->image_onion_pivot_custom = true;
            return;
        }
        if (!e->pan_active && io->MouseDown[0]) {
            if (!e->image_onion_dragging && !e->image_onion_scaling) {
                int corner = image_onion_corner_at(e, io->MousePos, 10.0f);
                if (corner >= 0) {
                    begin_image_onion_scale(e, corner);
                    update_image_onion_scale(e, world);
                    return;
                }
                e->image_onion_dragging = true;
                e->image_onion_drag_last = world;
            }
            if (e->image_onion_scaling) {
                update_image_onion_scale(e, world);
                return;
            }
            e->image_onion_offset = v2_add(
                e->image_onion_offset,
                v2_sub(world, e->image_onion_drag_last));
            e->image_onion_drag_last = world;
            return;
        }
        if ((e->image_onion_dragging || e->image_onion_scaling) &&
            !io->MouseDown[0]) {
            e->image_onion_dragging = false;
            e->image_onion_scaling = false;
            return;
        }
    }

    if (hovered && io->MouseWheel != 0.0f) {
        Vec2 before = screen_to_world(e, io->MousePos);
        float old_zoom = e->camera.zoom;
        float nz = clampf(old_zoom * powf(1.18f, io->MouseWheel), ZOOM_MIN,
                          ZOOM_MAX);
        if (fabsf(nz - old_zoom) > 0.00001f) {
            e->camera.zoom = nz;
            Vec2 after = screen_to_world(e, io->MousePos);
            e->camera.center = v2_add(e->camera.center, v2_sub(before, after));
            e->camera_pan_active = false;
            e->camera_zoom_active = false;
            if (e->play_mode && e->follow_player && e->level.player_present) {
                e->camera.center = e->level.player_pos;
            }
        }
    }

    bool space = igIsKeyDown(ImGuiKey_Space);
    if (!e->pan_active && hovered &&
        (io->MouseDown[2] || (space && io->MouseDown[0] && !gesture_active(e)))) {
        e->pan_active = true;
        e->follow_player = false;
        e->camera_pan_active = false;
        e->camera_zoom_active = false;
    }
    if (e->pan_active) {
        bool held = io->MouseDown[2] || (space && io->MouseDown[0]);
        if (!held) {
            e->pan_active = false;
        } else {
            e->camera.center = v2_add(e->camera.center,
                                      v2_scale(v2(io->MouseDelta.x, io->MouseDelta.y),
                                               -1.0f / e->camera.zoom));
            return;
        }
    }

    update_drag(e, true);
    update_shape_drag(e, have_pointer);

    if (!e->play_mode && e->tool == TOOL_VISIBILITY) {
        if (e->vis_mode == 0) {
            bool down = hovered && (io->MouseDown[0] || io->MouseDown[1]);
            if (down) {
                if (!e->vis_paint_active) {
                    e->vis_paint_active = true;
                    e->vis_paint_inverse = io->MouseDown[1] != false;
                    e->vis_paint_dirty = false;
                }
                bool want = e->vis_paint_inverse ? !e->vis_show_cells
                                                 : e->vis_show_cells;
                float half = VIS_CELL_SIZE * (float)e->vis_brush * 0.5f;
                Vec2 c = v2(floorf(world.x / VIS_CELL_SIZE + 0.5f) *
                                VIS_CELL_SIZE,
                            floorf(world.y / VIS_CELL_SIZE + 0.5f) *
                                VIS_CELL_SIZE);
                Rect r = { { c.x - half, c.y - half },
                           { c.x + half, c.y + half } };
                if (level_vis_set_rect(&e->level, r, want) > 0) {
                    e->vis_paint_dirty = true;
                    e->floor_nav_valid[e->floor_index] = false;
                    e->nav_ready = false;
                }
                return;
            }
            if (e->vis_paint_active) {
                e->vis_paint_active = false;
                if (e->vis_paint_dirty) {
                    commit(e, e->vis_paint_inverse ? "Cells shown"
                                                   : "Cells hidden");
                }
                return;
            }
        } else if (e->vis_mode == 1) {
            if (hovered && (igIsMouseClicked(0) || igIsMouseClicked(1))) {
                e->vis_box_active = true;
                e->vis_box_inverse = igIsMouseClicked(1) != 0;
                e->vis_box_start = world;
                e->vis_box_cur = world;
                return;
            }
    if (e->vis_box_active) {
                e->vis_box_cur = world;
                if (!io->MouseDown[0] && !io->MouseDown[1]) {
                    Rect r = rect_from_points(e->vis_box_start, e->vis_box_cur);
                    bool want = e->vis_box_inverse ? !e->vis_show_cells
                                                   : e->vis_show_cells;
                    int changed = level_vis_set_rect(&e->level, r, want);
                    e->vis_box_active = false;
                    if (changed > 0) {
                        e->floor_nav_valid[e->floor_index] = false;
                        e->nav_ready = false;
                        commit(e, want ? "Cells shown" : "Cells hidden");
                    }
                }
                return;
            }
        }
    }

    if (hovered && igIsMouseClicked(1) && !e->pan_active && !e->play_mode) {
        if (e->tool == TOOL_ROOM_COLOR) apply_room_color(e, world, true);
        else if (e->tool == TOOL_DOOR_COLOR) apply_door_color(e, world, true);
        else if (e->tool == TOOL_VISIBILITY) apply_visibility(e, world, true);
        return;
    }
    if (hovered && igIsMouseClicked(0) && !e->pan_active) {
        if (e->play_mode) {
            if (e->paused) {
                set_status(e, false, "Paused; press Space to resume");
                return;
            }
            player_click_play(e, world, igIsMouseDoubleClicked(0) != 0);
            return;
        }
        if (e->player_place_pending) {
            place_player_click(e, world);
            return;
        }
        switch ((int)e->tool) {
            case TOOL_ROOM_COLOR: apply_room_color(e, world, false); break;
            case TOOL_DOOR_COLOR: apply_door_color(e, world, false); break;
            case TOOL_VISIBILITY: apply_visibility(e, world, false); break;
            default: break;
        }
    }
}


/* The in-game map screen puts a vertical 3F / 2F / 1F stack to the right of
   the plan. The editor draws the same stack as a canvas overlay, so it is
   present and clickable in edit and play mode. */
#define FLOOR_TAB_W 52.0f
#define FLOOR_TAB_H 46.0f
#define FLOOR_TAB_GAP 2.0f
#define FLOOR_TAB_RIGHT 18.0f
/* Each floor tab gets an onion-skin checkbox on its left edge. */
#define FLOOR_CHECK_W 18.0f
#define FLOOR_CHECK_GAP 8.0f

static bool floor_tab_rect(const Editor* e, int index, ImVec2* out_min,
                           ImVec2* out_max) {
    if (e->floor_count <= 1 || index < 0 || index >= e->floor_count) return false;
    float total = e->floor_count * FLOOR_TAB_H +
                  (e->floor_count - 1) * FLOOR_TAB_GAP;
    float x1 = e->canvas.max.x - FLOOR_TAB_RIGHT;
    float x0 = x1 - FLOOR_TAB_W;
    float y0 = (e->canvas.min.y + e->canvas.max.y) * 0.5f - total * 0.5f;
    /* Slot 0 is 1F at the bottom, matching the reference stack. */
    int row = e->floor_count - 1 - index;
    float top = y0 + row * (FLOOR_TAB_H + FLOOR_TAB_GAP);
    *out_min = (ImVec2){ x0, top };
    *out_max = (ImVec2){ x1, top + FLOOR_TAB_H };
    return true;
}

static int floor_tab_at(const Editor* e, ImVec2 p) {
    for (int i = 0; i < e->floor_count; i++) {
        ImVec2 a, b;
        if (!floor_tab_rect(e, i, &a, &b)) continue;
        if (p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y) return i;
    }
    return -1;
}

static void draw_floor_selector(Editor* e, ImVec2 mouse, bool have_pointer) {
    if (e->floor_count <= 1) return;
    ImDrawList* dl = igGetWindowDrawList();
    int hover = have_pointer ? floor_tab_at(e, mouse) : -1;
    ImFont* font = igGetFont();
    bool crossfading = e->play_mode && !e->view_manual_floor &&
                       e->player_floor >= 0;
    float view_z = current_view_z(e);
    int f_lo = (int)floorf(view_z);
    if (f_lo < 0) f_lo = 0;
    if (f_lo > e->floor_count - 1) f_lo = e->floor_count - 1;
    int f_hi = f_lo + 1;
    if (f_hi > e->floor_count - 1) f_hi = e->floor_count - 1;
    float frac = f_lo == f_hi ? 0.0f : clampf(view_z - (float)f_lo, 0.0f, 1.0f);
    float weights[FLOOR_MAX] = { 0.0f, 0.0f, 0.0f };
    if (crossfading && frac > 0.02f && frac < 0.98f) {
        weights[f_lo] = 1.0f - frac;
        weights[f_hi] = frac;
    } else {
        weights[e->floor_index] = 1.0f;
    }
    for (int i = 0; i < e->floor_count; i++) {
        ImVec2 a, b;
        if (!floor_tab_rect(e, i, &a, &b)) continue;
        float weight = clampf(weights[i], 0.0f, 1.0f);
        bool active = weight > 0.5f;
        bool lit = weight > 0.02f || i == hover;
        ImU32 fill = col32a(0x0d0f12, 210);
        ImDrawList_AddRectFilled(dl, a, b, fill);
        if (weight > 0.01f) {
            ImDrawList_AddRectFilled(
                dl, a, b, col32a(0x20252b, (unsigned)(245.0f * weight)));
        }
        ImU32 border = i == hover ? col32(0x8b9097) : col32a(0x3a4048, 200);
        ImDrawList_AddRectEx(dl, a, b, border, 2.0f, active ? 2.0f : 1.0f, 0);
        if (weight > 0.01f) {
            ImDrawList_AddRectEx(
                dl, a, b, col32a(0xe9e9e9, (unsigned)(255.0f * weight)), 2.0f,
                active ? 2.0f : 1.0f, 0);
        }
        const char* label = FLOOR_LABELS[i];
        ImVec2 sz = ImFont_CalcTextSizeA(font, 18.0f, FLT_MAX, 0.0f, label);
        ImVec2 p = { (a.x + b.x - sz.x) * 0.5f, (a.y + b.y - sz.y) * 0.5f };
        ImDrawList_AddTextImFontPtrEx(dl, font, 18.0f, p,
                                      lit ? col32(0x9aa0a7) : col32(0x62686f),
                                      label, NULL, 0.0f, NULL);
        if (weight > 0.01f) {
            ImDrawList_AddTextImFontPtrEx(
                dl, font, 18.0f, p,
                col32a(0xf3f3f3, (unsigned)(255.0f * weight)), label, NULL,
                0.0f, NULL);
        }

        continue;
    }
    if (crossfading && frac > 0.02f && frac < 0.98f) {
        ImVec2 top_a, top_b;
        if (floor_tab_rect(e, e->floor_count - 1, &top_a, &top_b)) {
            char pill[16];
            snprintf(pill, sizeof pill, "%.1fF", view_z + 1.0f);
            ImVec2 sz = ImFont_CalcTextSizeA(font, 12.0f, FLT_MAX, 0.0f, pill);
            float w = sz.x + 14.0f;
            float h = sz.y + 8.0f;
            ImVec2 p0 = { (top_a.x + top_b.x - w) * 0.5f, top_a.y - h - 6.0f };
            ImVec2 p1 = { p0.x + w, p0.y + h };
            ImDrawList_AddRectFilledEx(dl, p0, p1, col32a(0x20252b, 235), 4.0f, 0);
            ImDrawList_AddRectEx(dl, p0, p1, col32a(0xffb86c, 220), 4.0f, 1.2f,
                                 0);
            ImVec2 tp = { (p0.x + p1.x - sz.x) * 0.5f,
                          (p0.y + p1.y - sz.y) * 0.5f };
            ImDrawList_AddTextImFontPtrEx(dl, font, 12.0f, tp,
                                          col32(0xffd7a3), pill, NULL, 0.0f,
                                          NULL);
        }
    }
}

/* Play mode draws two adjacent floors at weights (1 - frac) and frac, so a
   walk up a stairwell cross-fades instead of popping. The stairwell under the
   player stays fully opaque on top. */
/* ---- 3D map view renderer --------------------------------------------- */

#define ROUTE3D_MAX (NAV_MAX_PATH + 1)
#define POLY3D_MAX 2048

typedef struct {
    ImVec2 pts[8];
    int count;
    float depth;
    ImU32 fill;
    ImU32 edge;
    float edge_px;
} Poly3D;

static void draw_floor_cue(ImDrawList* dl, ImFont* font, ImVec2 p,
                           const char* text, ImU32 color) {
    ImVec2 sz = ImFont_CalcTextSizeA(font, 11.0f, FLT_MAX, 0.0f, text);
    ImVec2 p0 = { p.x - sz.x * 0.5f - 4.0f, p.y - sz.y - 3.0f };
    ImVec2 p1 = { p0.x + sz.x + 8.0f, p0.y + sz.y + 4.0f };
    ImDrawList_AddRectFilledEx(dl, p0, p1, col32a(0x0b0d10, 220), 3.0f, 0);
    ImDrawList_AddRectEx(dl, p0, p1, col32a(0x3a4048, 220), 3.0f, 1.0f, 0);
    ImDrawList_AddTextImFontPtrEx(dl, font, 11.0f,
                                  (ImVec2){ p0.x + 4.0f, p0.y + 1.0f }, color,
                                  text, NULL, 0.0f, NULL);
}

/* Compact floor/direction badges at stair mouths and ladders. */
static void draw_stair_cues(const Editor* e) {
    ImDrawList* dl = igGetWindowDrawList();
    ImFont* font = igGetFont();
    typedef struct {
        ImVec2 p;
        int to;
        bool used;
    } Cue;
    Cue cues[128];
    int cue_count = 0;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (!stairwell_visible_on(sw, e->floor_index)) continue;
            int end = sw->low_floor == e->floor_index ? 0 : 1;
            int to = end ? sw->low_floor : sw->high_floor;
            if (to != e->floor_index && cue_count < 128) {
                Vec3 p = stairwell_mouth_point(sw, end != 0, 4.0f);
                bool hidden = (e->play_mode || e->preview_hidden) &&
                              !level_vis_is_visible(lv, v3_xy(p));
                if (!hidden) {
                    cues[cue_count++] =
                        (Cue){ world_to_screen(e, v3_xy(p)), to, false };
                }
            }
            bool show_landings = e->camera.zoom >= 1.2f ||
                                 (e->play_mode && sw_ref(f, i) ==
                                                       e->player_sw_ref) ||
                                 e->play_debug;
            if (show_landings) {
                for (int k = 0; k < sw->landing_count; k++) {
                    const StairwellLanding* ld = &sw->landings[k];
                    if (ld->z <= (float)e->floor_index ||
                        ld->z >= (float)(e->floor_index + 1)) {
                        continue;
                    }
                    ImVec2 sp = world_to_screen(
                        e, v2((ld->rect.min.x + ld->rect.max.x) * 0.5f,
                              (ld->rect.min.y + ld->rect.max.y) * 0.5f));
                    char text[16];
                    snprintf(text, sizeof text, "%.1fF", ld->z + 1.0f);
                    draw_floor_cue(dl, font, sp, text, col32a(0xffb86c, 230));
                }
            }
        }
        for (int i = 0; i < lv->ladder_count; i++) {
            const Ladder* ld = &lv->ladders[i];
            if (!ladder_visible_on(ld, e->floor_index)) continue;
            int to = ld->high_floor == e->floor_index ? ld->low_floor
                                                      : ld->high_floor;
            if ((e->play_mode || e->preview_hidden) &&
                !level_vis_is_visible(lv, ld->pos)) {
                continue;
            }
            if (cue_count < 128) {
                cues[cue_count++] =
                    (Cue){ world_to_screen(e, ld->pos), to, false };
            }
        }
    }
    for (int i = 0; i < cue_count; i++) {
        if (cues[i].used) continue;
        int partner = -1;
        for (int j = i + 1; j < cue_count; j++) {
            if (cues[j].used) continue;
            if (v2_dist(v2(cues[i].p.x, cues[i].p.y),
                        v2(cues[j].p.x, cues[j].p.y)) < 18.0f) {
                partner = j;
                break;
            }
        }
        char text[32];
        ImVec2 p = cues[i].p;
        ImU32 color = col32a(cues[i].to > e->floor_index ? 0x8be9fd : 0xffb86c,
                             230);
        if (partner >= 0) {
            cues[partner].used = true;
            p.x = (cues[i].p.x + cues[partner].p.x) * 0.5f;
            p.y = (cues[i].p.y + cues[partner].p.y) * 0.5f;
            if (cues[i].to == cues[partner].to) {
                snprintf(text, sizeof text, "%s %s",
                         cues[i].to > e->floor_index ? "^" : "v",
                         FLOOR_LABELS[cues[i].to]);
            } else {
                int lo = cues[i].to < cues[partner].to ? cues[i].to
                                                       : cues[partner].to;
                int hi = cues[i].to < cues[partner].to ? cues[partner].to
                                                       : cues[i].to;
                snprintf(text, sizeof text, "%s/%s", FLOOR_LABELS[lo],
                         FLOOR_LABELS[hi]);
            }
            color = col32a(0xe4e6e8, 235);
        } else {
            snprintf(text, sizeof text, "%s %s",
                     cues[i].to > e->floor_index ? "^" : "v",
                     FLOOR_LABELS[cues[i].to]);
        }
        draw_floor_cue(dl, font, p, text, color);
    }
}

/* RE2 edge-to-edge crosshair with a hollow center ring. */
static void draw_re2_cursor(Editor* e, ImVec2 mouse, bool hovered) {
    if (!hovered) return;
    igSetMouseCursor(ImGuiMouseCursor_None);
    ImDrawList* dl = igGetWindowDrawList();
    const float ring = 12.0f;
    ImU32 line = col32a(0xc8c8c8, 158);
    ImU32 shadow = col32a(0x000000, 110);
    ImDrawList_AddLineEx(dl, (ImVec2){ e->canvas.min.x, mouse.y },
                         (ImVec2){ mouse.x - ring, mouse.y }, shadow, 2.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x + ring, mouse.y },
                         (ImVec2){ e->canvas.max.x, mouse.y }, shadow, 2.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x, e->canvas.min.y },
                         (ImVec2){ mouse.x, mouse.y - ring }, shadow, 2.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x, mouse.y + ring },
                         (ImVec2){ mouse.x, e->canvas.max.y }, shadow, 2.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ e->canvas.min.x, mouse.y },
                         (ImVec2){ mouse.x - ring, mouse.y }, line, 1.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x + ring, mouse.y },
                         (ImVec2){ e->canvas.max.x, mouse.y }, line, 1.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x, e->canvas.min.y },
                         (ImVec2){ mouse.x, mouse.y - ring }, line, 1.0f, 0);
    ImDrawList_AddLineEx(dl, (ImVec2){ mouse.x, mouse.y + ring },
                         (ImVec2){ mouse.x, e->canvas.max.y }, line, 1.0f, 0);
    ImDrawList_AddCircleEx(dl, mouse, ring, col32a(0xc8c8c8, 190), 20, 1.5f, 0);
}

static void draw_canvas(Editor* e, ImVec2 mouse, bool have_pointer) {
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus;
    igPushStyleColorImVec4(ImGuiCol_WindowBg, v4c(CANVAS_BG, 1.0f));
    igPushStyleVarImVec2(ImGuiStyleVar_WindowPadding, (ImVec2){ 0.0f, 0.0f });
    igPushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    igSetNextWindowPos((ImVec2){ e->canvas.min.x, e->canvas.min.y }, ImGuiCond_Always);
    igSetNextWindowSize((ImVec2){ e->canvas.max.x - e->canvas.min.x,
                                  e->canvas.max.y - e->canvas.min.y },
                        ImGuiCond_Always);
    igBegin("##canvas", NULL, flags);
    igPopStyleColorEx(1);
    igPopStyleVarEx(2);

    igSetCursorScreenPos((ImVec2){ e->canvas.min.x, e->canvas.min.y });
    igInvisibleButton("##canvas_input",
                      (ImVec2){ e->canvas.max.x - e->canvas.min.x,
                                e->canvas.max.y - e->canvas.min.y },
                      0);
    bool hovered = have_pointer && igIsItemHovered(0);
    bool inside = have_pointer && rect_contains(e->canvas, v2(mouse.x, mouse.y));
    if (e->fit_pending) {
        fit_camera(e);
        e->fit_pending = false;
    }

    bool over_floors = false;
    if (have_pointer && e->floor_count > 1) {
        int check = -1;
        int tab = floor_tab_at(e, mouse);
        if (check >= 0) {
            over_floors = true;
            if (igIsMouseClicked(0)) {
                e->onion_floor = e->onion_floor == check ? -1 : check;
            }
        } else if (tab >= 0) {
            over_floors = true;
            if (igIsMouseClicked(0)) {
                if (e->play_mode) e->view_manual_floor = true;
                enter_floor(e, tab);
            }
        }
    }
    handle_canvas_input(e, hovered && inside && !over_floors, have_pointer);

    ImDrawList* dl = igGetWindowDrawList();
    if (!e->reference_map) draw_labels(e);
    draw_player_path(e);
    draw_waypoints(e);
    if (!e->play_mode && e->tool == TOOL_VISIBILITY && e->vis_mode == 0 &&
        hovered && inside) {
        float half = VIS_CELL_SIZE * (float)e->vis_brush * 0.5f;
        Vec2 w = screen_to_world(e, mouse);
        Vec2 snap = v2(floorf(w.x / VIS_CELL_SIZE + 0.5f) * VIS_CELL_SIZE,
                       floorf(w.y / VIS_CELL_SIZE + 0.5f) * VIS_CELL_SIZE);
        ImVec2 pa = world_to_screen(e, v2(snap.x - half, snap.y - half));
        ImVec2 pb = world_to_screen(e, v2(snap.x + half, snap.y + half));
        ImDrawList_AddRectEx(dl, pa, pb, col32a(0x5aa0c8, 190), 0.0f, 1.2f, 0);
    }
    if (e->vis_box_active) {
        ImVec2 a = world_to_screen(e, e->vis_box_start);
        ImVec2 b = world_to_screen(e, e->vis_box_cur);
        ImDrawList_AddRectEx(dl, a, b, col32a(0xffb86c, 230), 0.0f, 1.6f, 0);
        ImDrawList_AddRectFilledEx(dl, a, b, col32a(0x5c1619, 55), 0.0f, 0);
    }
    draw_stair_cues(e);
    draw_re2_cursor(e, mouse, hovered && inside);
    draw_floor_selector(e, mouse, have_pointer);
    draw_status_strip(e);
    {
        char fps[32];
        snprintf(fps, sizeof fps, "%.0f fps", (double)igGetIO()->Framerate);
        float w = igCalcTextSize(fps).x;
        ImVec2 p = { e->canvas.max.x - w - 10.0f, e->canvas.min.y + 6.0f };
        ImDrawList_AddTextImFontPtrEx(dl, igGetFont(), 13.0f, p,
                                      col32(0x5abf6a), fps, NULL, 0.0f, NULL);
    }

    igEnd();
}

static void draw_menu(Editor* e) {
    if (igBeginMainMenuBar()) {
        if (igBeginMenu("File")) {
            if (igMenuItemEx("New", NULL, false, true)) new_level(e);
            if (igMenuItemEx("Open...", "Ctrl+O", false, true)) {
                e->request_modal = MODAL_OPEN;
                e->modal_error[0] = '\0';
            }
            igSeparator();
            bool can_save = e->current_path[0] != '\0';
            if (igMenuItemEx("Save", "Ctrl+S", false, can_save)) {
                save_all_floors(e);
            }
            if (igMenuItemEx("Save As...", "Ctrl+Shift+S", false, true)) {
                e->request_modal = MODAL_SAVE_AS;
                snprintf(e->path_buf, sizeof e->path_buf, "%s",
                         e->current_path[0] ? e->current_path : "levels/re2-library.lvl");
                e->modal_error[0] = '\0';
            }
            igEndMenu();
        }
        if (igBeginMenu("Edit")) {
            bool busy = gesture_is_drag(e);
            bool undo_ok = history_can_undo(&e->floor_history[e->floor_index]) && !busy;
            bool redo_ok = history_can_redo(&e->floor_history[e->floor_index]) && !busy;
            if (igMenuItemEx("Undo", "Ctrl+Z", false, undo_ok)) do_undo(e);
            if (igMenuItemEx("Redo", "Ctrl+Shift+Z", false, redo_ok)) do_redo(e);
            igEndMenu();
        }
        if (igBeginMenu("View")) {
            if (igMenuItemEx("Fit level", "F", false, true)) e->fit_pending = true;
            if (igMenuItemEx("Show grid##menu", "G", e->show_grid, true)) e->show_grid = !e->show_grid;
            igEndMenu();
        }
        if (igBeginMenu("Help")) {
            if (igMenuItemEx("Controls", "H", false, true)) {
                e->request_modal = MODAL_HELP;
                e->modal_error[0] = '\0';
            }
            igEndMenu();
        }
        e->menu_height = igGetWindowHeight();
        igEndMainMenuBar();
    } else {
        e->menu_height = igGetFrameHeight();
    }
}

static bool dir_button(const char* label, bool active, float w) {
    igPushStyleColorImVec4(ImGuiCol_Button,
                           active ? v4c(0x2b3f50, 1.0f) : v4c(FRAME_BG, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonHovered,
                           active ? v4c(0x34506a, 1.0f) : v4c(0x24282e, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonActive,
                           active ? v4c(0x3b5c78, 1.0f) : v4c(0x2b3037, 1.0f));
    bool pressed = igButtonEx(label, (ImVec2){ w, 22.0f });
    igPopStyleColorEx(3);
    return pressed;
}

static void draw_left_panel(Editor* e) {
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoBringToFrontOnFocus;
    igPushStyleColorImVec4(ImGuiCol_WindowBg, v4c(PANEL_BG, 1.0f));
    igSetNextWindowPos((ImVec2){ 0.0f, e->menu_height }, ImGuiCond_Always);
    igSetNextWindowSize((ImVec2){ PANEL_LEFT_W, e->display_h - e->menu_height },
                        ImGuiCond_Always);
    igBegin("##tools", NULL, flags);
    igPopStyleColorEx(1);

    heading("Tools");
    Tool re2_tools[3] = { TOOL_ROOM_COLOR, TOOL_DOOR_COLOR, TOOL_VISIBILITY };
    for (int i = 0; i < 3; i++) {
        if (tool_button(e, re2_tools[i])) switch_tool(e, re2_tools[i]);
    }

    igDummy((ImVec2){ 0.0f, 4.0f });
    heading("Tool options");

    switch ((int)e->tool) {
        case TOOL_ROOM_COLOR: {
            igDummy((ImVec2){ 0.0f, 3.0f });
            float full = igGetContentRegionAvail().x;
            if (dir_button("Default (Black)", e->room_brush == ROOM_COLOR_NONE,
                           full)) {
                e->room_brush = ROOM_COLOR_NONE;
            }
            if (dir_button("Red - Searching",
                           e->room_brush == ROOM_COLOR_RED, full)) {
                e->room_brush = ROOM_COLOR_RED;
            }
            if (dir_button("Blue - Complete",
                           e->room_brush == ROOM_COLOR_BLUE, full)) {
                e->room_brush = ROOM_COLOR_BLUE;
            }
            small_note("Click a room to set its color; right-click resets.");
            if (igButtonEx("Reset floor rooms", (ImVec2){ -FLT_MIN, 22.0f })) {
                for (int i = 0; i < e->level.room_count; i++) {
                    e->level.rooms[i].color = ROOM_COLOR_NONE;
                }
                commit(e, "Floor room colors reset");
            }
            if (igButtonEx("Reset all rooms", (ImVec2){ -FLT_MIN, 22.0f })) {
                for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
                    Level* lv = level_for_floor(e, f);
                    if (!lv) continue;
                    for (int i = 0; i < lv->room_count; i++) {
                        lv->rooms[i].color = ROOM_COLOR_NONE;
                    }
                }
                commit(e, "All room colors reset");
            }
            break;
        }
        case TOOL_DOOR_COLOR: {
            igDummy((ImVec2){ 0.0f, 3.0f });
            float full = igGetContentRegionAvail().x;
            if (dir_button("White (Default)", e->door_brush == DOOR_COLOR_WHITE,
                           full)) {
                e->door_brush = DOOR_COLOR_WHITE;
            }
            if (dir_button("Blue - Unlocked",
                           e->door_brush == DOOR_COLOR_BLUE, full)) {
                e->door_brush = DOOR_COLOR_BLUE;
            }
            if (dir_button("Red - Locked", e->door_brush == DOOR_COLOR_RED,
                           full)) {
                e->door_brush = DOOR_COLOR_RED;
            }
            small_note("Click a door to set its color; right-click cycles.");
            if (igButtonEx("Reset floor doors", (ImVec2){ -FLT_MIN, 22.0f })) {
                for (int i = 0; i < e->level.door_count; i++) {
                    e->level.doors[i].color = DOOR_COLOR_WHITE;
                }
                commit(e, "Floor door colors reset");
            }
            if (igButtonEx("Reset all doors", (ImVec2){ -FLT_MIN, 22.0f })) {
                for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
                    Level* lv = level_for_floor(e, f);
                    if (!lv) continue;
                    for (int i = 0; i < lv->door_count; i++) {
                        lv->doors[i].color = DOOR_COLOR_WHITE;
                    }
                }
                commit(e, "All door colors reset");
            }
            break;
        }
        case TOOL_VISIBILITY: {
            igDummy((ImVec2){ 0.0f, 3.0f });
            if (igButtonEx(e->vis_show_cells ? "Show cells" : "Hide cells",
                           (ImVec2){ -FLT_MIN, 22.0f })) {
                e->vis_show_cells = !e->vis_show_cells;
            }
            int mode = e->vis_mode;
            igSetNextItemWidth(104.0f);
            if (igCombo("Mode##vis", &mode, "Brush\0Box\0Room\0")) {
                e->vis_mode = mode;
            }
            if (e->vis_mode == 0) {
                static const int sizes[4] = { 1, 3, 5, 9 };
                int idx = 0;
                for (int i = 0; i < 4; i++) {
                    if (sizes[i] == e->vis_brush) idx = i;
                }
                igSetNextItemWidth(104.0f);
                if (igCombo("Brush##vis", &idx, "1x1\03x3\05x5\09x9\0")) {
                    e->vis_brush = sizes[idx];
                }
            }
            igCheckbox("Preview hidden in Edit", &e->preview_hidden);
            if (igCheckbox("Block hidden nav (Play mode)",
                           &e->block_hidden_nav)) {
                for (int f = 0; f < FLOOR_MAX; f++) e->floor_nav_valid[f] = false;
                e->nav_ready = false;
            }
            int visible = 0, total = 0;
            level_vis_counts(&e->level, &visible, &total);
            igTextDisabled("%d / %d cells visible", visible, total);
            if (igButtonEx("Show all (floor)", (ImVec2){ -FLT_MIN, 22.0f })) {
                level_vis_set_all(&e->level, true);
                e->floor_nav_valid[e->floor_index] = false;
                e->nav_ready = false;
                commit(e, "All cells shown");
            }
            if (igButtonEx("Hide all (floor)", (ImVec2){ -FLT_MIN, 22.0f })) {
                level_vis_set_all(&e->level, false);
                e->floor_nav_valid[e->floor_index] = false;
                e->nav_ready = false;
                commit(e, "All cells hidden");
            }
            small_note("Click or drag to paint 8-unit visibility cells. "
                       "Hidden cells are masked in Play mode.");
            break;
        }
        case TOOL_COUNT:
        default:
            break;
    }
    igDummy((ImVec2){ 0.0f, 8.0f });
    heading("Player");
    bool play = e->play_mode;
    if (igCheckbox("Play mode (P)", &play)) set_play_mode(e, play);
    if (e->level.player_present) {
        if (igButtonEx("Remove player", (ImVec2){ -FLT_MIN, 24.0f })) {
            level_remove_player(&e->level);
            e->player_floor = -1;
            e->player_sw_ref = -1;
            e->player_sw_s = 0.0f;
            e->player_z = 0.0f;
            e->player_moving = false;
            e->player_path_count = 0;
            clear_waypoints(e);
            clear_cross_target(e);
            e->follow_player = false;
            set_status(e, false, "Player removed");
        }
        small_note("Click to add waypoints; double-click to walk. Space pauses and resumes. C recenters at the current zoom.");
    } else if (e->player_place_pending) {
        if (igButtonEx("Cancel placement", (ImVec2){ -FLT_MIN, 24.0f })) {
            e->player_place_pending = false;
            set_status(e, false, "Player placement cancelled");
        }
        small_note("Click a walkable nav cell to place the player.");
    } else {
        if (igButtonEx("Place player", (ImVec2){ -FLT_MIN, 24.0f })) {
            e->nav_ready = false;
            ensure_nav(e);
            e->player_place_pending = true;
            set_status(e, e->nav_ready,
                       e->nav_ready
                           ? "Click a green nav cell to place the player"
                           : "No navigation grid for this level");
        }
        small_note("Or enter play mode and click the map.");
    }
    igEnd();
}

/* Builds a NUL-separated floor combo list for the inspector and tool panel. */
/* Moves a stairwell to another floor pair, rescaling its elevations and its
   owning Level. */
static void draw_inspector(Editor* e) {
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    igPushStyleColorImVec4(ImGuiCol_WindowBg, v4c(PANEL_BG, 1.0f));
    igSetNextWindowPos((ImVec2){ e->display_w - PANEL_RIGHT_W, e->menu_height },
                       ImGuiCond_Always);
    igSetNextWindowSize((ImVec2){ PANEL_RIGHT_W, e->display_h - e->menu_height },
                        ImGuiCond_Always);
    igBegin("##inspector", NULL, flags);
    igPopStyleColorEx(1);

    heading("Inspector");
    int room = -1;
    int door = -1;
    if (!e->play_mode && e->cursor_valid) {
        room = level_room_at(&e->level, e->cursor_world);
        if (room < 0) door = nearest_door(e, e->cursor_world);
    }
    if (room >= 0) {
        const RoomRegion* rr = &e->level.rooms[room];
        igText("%s", rr->name);
        igTextDisabled("Room color: %s",
                       rr->color == ROOM_COLOR_RED ? "Red"
                       : rr->color == ROOM_COLOR_BLUE ? "Blue"
                                                      : "Default");
        if (igButtonEx("Black##hr", (ImVec2){ 62.0f, 22.0f })) {
            level_set_room_color(&e->level, room, ROOM_COLOR_NONE);
            commit(e, "Room color set");
        }
        igSameLineEx(0.0f, 4.0f);
        if (igButtonEx("Red##hr", (ImVec2){ 52.0f, 22.0f })) {
            level_set_room_color(&e->level, room, ROOM_COLOR_RED);
            commit(e, "Room color set");
        }
        igSameLineEx(0.0f, 4.0f);
        if (igButtonEx("Blue##hr", (ImVec2){ 52.0f, 22.0f })) {
            level_set_room_color(&e->level, room, ROOM_COLOR_BLUE);
            commit(e, "Room color set");
        }
    } else if (door >= 0) {
        igText("Door %d", door + 1);
        igTextDisabled("Color: %s",
                       e->level.doors[door].color == DOOR_COLOR_BLUE
                           ? "Blue"
                       : e->level.doors[door].color == DOOR_COLOR_RED
                           ? "Red"
                           : "White");
        if (igButtonEx("White##hd", (ImVec2){ 60.0f, 22.0f })) {
            level_set_door_color(&e->level, door, DOOR_COLOR_WHITE);
            commit(e, "Door color set");
        }
        igSameLineEx(0.0f, 4.0f);
        if (igButtonEx("Blue##hd", (ImVec2){ 52.0f, 22.0f })) {
            level_set_door_color(&e->level, door, DOOR_COLOR_BLUE);
            commit(e, "Door color set");
        }
        igSameLineEx(0.0f, 4.0f);
        if (igButtonEx("Red##hd", (ImVec2){ 52.0f, 22.0f })) {
            level_set_door_color(&e->level, door, DOOR_COLOR_RED);
            commit(e, "Door color set");
        }
    } else {
        igTextDisabled("Hover a room or door");
    }
    igDummy((ImVec2){ 0.0f, 4.0f });
    heading("Floor summary");
    int red = 0, blue = 0, plain = 0;
    for (int i = 0; i < e->level.room_count; i++) {
        if (e->level.rooms[i].color == ROOM_COLOR_RED) red++;
        else if (e->level.rooms[i].color == ROOM_COLOR_BLUE) blue++;
        else plain++;
    }
    int dw = 0, db = 0, dr = 0;
    for (int i = 0; i < e->level.door_count; i++) {
        if (e->level.doors[i].hidden) continue;
        if (e->level.doors[i].color == DOOR_COLOR_BLUE) db++;
        else if (e->level.doors[i].color == DOOR_COLOR_RED) dr++;
        else dw++;
    }
    int vis = 0, total = 0;
    level_vis_counts(&e->level, &vis, &total);
    igText("Rooms  R%d B%d D%d", red, blue, plain);
    igText("Doors  W%d B%d R%d", dw, db, dr);
    igText("Cells  %d/%d (%.0f%%)", vis, total,
           total > 0 ? 100.0f * (float)vis / (float)total : 0.0f);
    igDummy((ImVec2){ 0.0f, 4.0f });
    heading("Controls");
    igPushFontFloat(igGetFont(), 12.0f);
    igTextDisabled("1 Room Color  2 Door Color  3 Visibility");
    igTextDisabled("P play   Space pause   C center player");
    igTextDisabled("F fit   Up/Down floors   Esc cancel");
    igTextDisabled("Ctrl+Z undo  Ctrl+Shift+Z redo  Ctrl+S save");
    igTextDisabled("Middle/Space+drag pan   Wheel zoom");
    igPopFont();
    igDummy((ImVec2){ 0.0f, 6.0f });
    igTextDisabled("%s", e->current_path);
    igEnd();
}
static int scan_levels(char paths[][512], int max) {
    DIR* dir = opendir("levels");
    if (!dir) return 0;
    int n = 0;
    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL && n < max) {
        const char* name = ent->d_name;
        size_t len = strlen(name);
        if (name[0] == '.' || len <= 4) continue;
        if (strcmp(name + len - 4, ".lvl") != 0) continue;
        snprintf(paths[n], 512, "levels/%s", name);
        n++;
    }
    closedir(dir);
    for (int i = 1; i < n; i++) {
        char key[512];
        snprintf(key, sizeof key, "%s", paths[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(paths[j], key) > 0) {
            memcpy(paths[j + 1], paths[j], 512);
            j--;
        }
        snprintf(paths[j + 1], 512, "%s", key);
    }
    return n;
}

static const char* modal_name(Modal m) {
    switch (m) {
        case MODAL_OPEN: return "Open level";
        case MODAL_SAVE_AS: return "Save level as";
        case MODAL_HELP: return "Controls";
        case MODAL_IMAGE: return "Image onion skin";
        case MODAL_NONE:
        default: return "";
    }
}

static void open_path_modal(Editor* e, Modal m) {
    e->request_modal = m;
    e->modal_error[0] = '\0';
    if (m == MODAL_SAVE_AS) {
        snprintf(e->path_buf, sizeof e->path_buf, "%s",
                 e->current_path[0] ? e->current_path : "levels/re2-library.lvl");
    }
}

static void draw_help_modal(Editor* e) {
    igTextColored(v4c(ACCENT_COL, 1.0f), "Ink Ribbon Level Editor");
    igSeparator();
    igText("Tools");
    igBullet();
    igText("1 Select   2 Line   3 Rectangle   4 Door");
    igBullet();
    igText("5 Stairs   6 Label");
    igBullet();
    igText("A drawing action returns to Select unless Q is held.");
    igText("Canvas");
    igBullet();
    igText("Left click uses the active tool.");
    igBullet();
    igText("P toggles play mode. C recentres on the player at the current zoom.");
    igText("In play mode, click the map to place or walk; Esc stops the player.");
    igText("Middle-drag or Space+left-drag pans.");
    igBullet();
    igText("Wheel zooms around the cursor.");
    igText("Ctrl+0 resets the zoom to 100 percent.");
    igBullet();
    igText("F fits the level, G toggles the grid, S toggles snapping.");
    igBullet();
    igText("Shift+S toggles object snapping.");
    igBullet();
    igText("Ctrl+A selects every object on the floor.");
    igBullet();
    igText("N overlays the navigable cells in edit mode.");
    igText("Editing");
    igBullet();
    igText("Rectangle drags union overlapping rectangles. Touching rectangles keep a shared wall.");
    igBullet();
    igText("Door hovers a wall; click places a white door.");
    igBullet();
    igText("Stairs builds a procedural 3D stairwell with generated flights and landings.");
    igBullet();
    igText("Stairs drags a Preset box or one Chain flight at a time; Enter finishes a chain.");
    igBullet();
    igText("Delete removes every selected object.");
    igBullet();
    igText("Ctrl+C copies the selection. Ctrl+V pastes it, including on another floor.");
    igBullet();
    igText("Shift-click adds to the selection; Ctrl-click toggles an object.");
    igBullet();
    igText("Drag a box to select objects. Partial marks wall sections; Full selects whole walls and objects.");
    igBullet();
    igText("Drag selected edges to reshape them.");
    igBullet();
    igText("Drag a wall corner to resize the walls that meet there.");
    igBullet();
    igText("Drag a group to move its walls, doors, labels, and stairs.");
    igBullet();
    igText("Drag a door to slide it; drag an end to resize.");
    igBullet();
    igText("Drag a stair edge to resize its footprint.");
    igBullet();
    igText("Esc deselects, then cancels a draft.");
    igBullet();
    igText("Enter closes a wall chain.");
    igBullet();
    igText("Backspace removes the last chain wall.");
    igText("Waypoints");
    igBullet();
    igText("Each queued waypoint is a numbered square in its own Dracula colour.");
    igBullet();
    igText("The route leg into it uses the same colour.");
    igText("Onion skins");
    igBullet();
    igText("Load an image in the left panel or drop one on the window.");
    igBullet();
    igText("Check a box beside a floor tab to overlay that floor.");
    igBullet();
    igText("Ctrl-drag moves the image scaling pivot in Transform mode.");
    igText("File");
    igBullet();
    igText("Ctrl+S save, Ctrl+Shift+S save as.");
    igBullet();
    igText("Ctrl+O open, Ctrl+Z undo, Ctrl+Y redo.");
    igDummy((ImVec2){ 0.0f, 6.0f });
    if (igButtonEx("Close", (ImVec2){ -FLT_MIN, 28.0f })) {
        igCloseCurrentPopup();
        e->modal = MODAL_NONE;
    }
}

static void draw_level_list(Editor* e) {
    char paths[64][512];
    int n = scan_levels(paths, 64);
    igTextDisabled("Levels");
    if (igBeginChild("##level_list", (ImVec2){ 0.0f, 132.0f }, 0, 0)) {
        if (n == 0) igTextDisabled("No .lvl files in levels/");
        for (int i = 0; i < n; i++) {
            const char* name = paths[i] + strlen("levels/");
            if (igSelectableEx(name, strcmp(e->path_buf, paths[i]) == 0, 0,
                               (ImVec2){ 0.0f, 0.0f })) {
                size_t len = strlen(paths[i]);
                if (len >= sizeof e->path_buf) len = sizeof e->path_buf - 1;
                memcpy(e->path_buf, paths[i], len);
                e->path_buf[len] = '\0';
                e->modal_error[0] = '\0';
            }
        }
    }
    igEndChild();
}

static void draw_modals(Editor* e) {
    if (e->request_modal != MODAL_NONE) {
        e->modal = e->request_modal;
        e->request_modal = MODAL_NONE;
        e->path_focus = true;
        igOpenPopup(modal_name(e->modal), 0);
    }
    if (e->modal == MODAL_NONE) return;

    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
    if (igBeginPopupModal(modal_name(e->modal), NULL, flags)) {
        if (igIsKeyPressedEx(ImGuiKey_Escape, false)) {
            igCloseCurrentPopup();
            e->modal = MODAL_NONE;
        }
        if (e->modal == MODAL_HELP) {
            draw_help_modal(e);
        } else if (e->modal == MODAL_IMAGE) {
            igText("Choose an image file");
            if (e->path_focus) igSetKeyboardFocusHere();
            ImGuiInputTextFlags input_flags = ImGuiInputTextFlags_EnterReturnsTrue;
            if (e->path_focus) input_flags |= ImGuiInputTextFlags_AutoSelectAll;
            igSetNextItemWidth(360.0f);
            bool enter = igInputText("Path##image", e->image_path_buf,
                                     sizeof e->image_path_buf, input_flags);
            e->path_focus = false;
#if defined(__linux__)
            if (igButtonEx("Browse...", (ImVec2){ 120.0f, 28.0f })) {
                char picked[512];
                if (pick_image_path(picked, sizeof picked)) {
                    snprintf(e->image_path_buf, sizeof e->image_path_buf, "%s",
                             picked);
                    if (editor_load_onion_image(e, picked)) {
                        igCloseCurrentPopup();
                        e->modal = MODAL_NONE;
                    }
                }
            }
            igSameLineEx(0.0f, 6.0f);
#endif
            if (e->modal_error[0]) {
                igTextColored(v4c(ERROR_COL, 1.0f), "%s", e->modal_error);
            }
            igDummy((ImVec2){ 0.0f, 4.0f });
            bool do_action = enter;
            if (igButtonEx("Load", (ImVec2){ 120.0f, 28.0f })) do_action = true;
            igSameLineEx(0.0f, 6.0f);
            if (igButtonEx("Cancel##image", (ImVec2){ 100.0f, 28.0f })) {
                igCloseCurrentPopup();
                e->modal = MODAL_NONE;
            }
            if (do_action && e->modal != MODAL_NONE) {
                if (editor_load_onion_image(e, e->image_path_buf)) {
                    igCloseCurrentPopup();
                    e->modal = MODAL_NONE;
                }
            }
        } else if (e->modal == MODAL_OPEN || e->modal == MODAL_SAVE_AS) {
            igText("%s", e->modal == MODAL_OPEN ? "Open a level file" : "Save the level to a path");
            if (e->path_focus) igSetKeyboardFocusHere();
            ImGuiInputTextFlags input_flags = ImGuiInputTextFlags_EnterReturnsTrue;
            if (e->path_focus) input_flags |= ImGuiInputTextFlags_AutoSelectAll;
            igSetNextItemWidth(360.0f);
            bool enter = igInputText("Path##level", e->path_buf, sizeof e->path_buf, input_flags);
            e->path_focus = false;
            draw_level_list(e);
            if (e->modal_error[0]) {
                igTextColored(v4c(ERROR_COL, 1.0f), "%s", e->modal_error);
            }
            igDummy((ImVec2){ 0.0f, 4.0f });
            const char* action = e->modal == MODAL_OPEN ? "Open" : "Save";
            bool do_action = enter;
            if (igButtonEx(action, (ImVec2){ 120.0f, 28.0f })) do_action = true;
            igSameLineEx(0.0f, 6.0f);
            if (igButtonEx("Cancel##level", (ImVec2){ 100.0f, 28.0f })) {
                igCloseCurrentPopup();
                e->modal = MODAL_NONE;
            }
            if (do_action && e->modal != MODAL_NONE) {
                bool ok = e->modal == MODAL_OPEN ? open_level(e, e->path_buf)
                                                 : save_level_as(e, e->path_buf);
                if (ok) {
                    igCloseCurrentPopup();
                    e->modal = MODAL_NONE;
                }
            }
        }
        igEndPopup();
    } else {
        e->modal = MODAL_NONE;
    }
}

/* Ctrl+D copies every selected object one grid cell down-right and selects the
   copies, in one history step. */
/* Ctrl+C copies the selected objects into the Editor-owned clipboard. The
   clipboard is a detached Level holding shapes, walls, doors, labels, and
   stairs only. Copy does not commit history and does not touch the level. */
/* Ctrl+V pastes the clipboard into the active floor. A same-floor paste
   offsets one grid cell down-right like Ctrl+D; a cross-floor paste keeps the
   world coordinates, since every floor shares one world space. */
static void handle_shortcuts(Editor* e) {
    ImGuiIO* io = igGetIO();
    if (e->modal != MODAL_NONE) return;
    if (io->WantTextInput) return;

    if (igIsKeyPressedEx(ImGuiKey_P, false)) {
        set_play_mode(e, !e->play_mode);
        return;
    }
    if (e->play_mode) {
        if (io->KeyCtrl && igIsKeyPressedEx(ImGuiKey_S, false)) {
            if (io->KeyShift) open_path_modal(e, MODAL_SAVE_AS);
            else save_all_floors(e);
            return;
        }
        if (io->KeyCtrl) return;
        if (igIsKeyPressedEx(ImGuiKey_Space, false)) {
            e->paused = !e->paused;
            set_status(e, false, e->paused ? "Paused (Space to resume)"
                                           : "Resumed");
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_C, false)) {
            recenter_player_camera(e);
        }
        else if (igIsKeyPressedEx(ImGuiKey_Escape, false)) {
            clear_cross_target(e);
            e->player_moving = false;
            e->player_pivot = false;
            e->player_path_count = 0;
            e->player_path_index = 0;
            clear_waypoints(e);
            /* Clearing the walk also leaves the pause, otherwise canvas
               clicks stay blocked with no route left to resume. */
            e->paused = false;
            set_status(e, false, "Player stopped");
        } else if (igIsKeyPressedEx(ImGuiKey_F, false)) {
            e->fit_pending = true;
        } else if (igIsKeyPressedEx(ImGuiKey_G, false)) {
            e->show_grid = !e->show_grid;
        } else if (igIsKeyPressedEx(ImGuiKey_S, false)) {
            e->snap = !e->snap;
        } else if (igIsKeyPressedEx(ImGuiKey_H, false)) {
            open_path_modal(e, MODAL_HELP);
        } else if (igIsKeyPressedEx(ImGuiKey_D, false)) {
            e->play_debug = !e->play_debug;
            set_status(e, false, e->play_debug
                                     ? "Debug mode: stairwell guides shown"
                                     : "Debug mode off");
        }
        return;
    }
    if (e->floor_count > 1) {
        if (igIsKeyPressedEx(ImGuiKey_UpArrow, false)) {
            enter_floor(e, (e->floor_index + 1) % e->floor_count);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_DownArrow, false)) {
            enter_floor(e, (e->floor_index + e->floor_count - 1) %
                               e->floor_count);
            return;
        }
    }
    if (e->player_place_pending &&
        igIsKeyPressedEx(ImGuiKey_Escape, false)) {
        e->player_place_pending = false;
        set_status(e, false, "Player placement cancelled");
        return;
    }
    if (!io->KeyCtrl && igIsKeyPressedEx(ImGuiKey_C, false)) {
        recenter_player_camera(e);
        return;
    }

    if (io->KeyCtrl) {
        bool shift = io->KeyShift;
        if (igIsKeyPressedEx(ImGuiKey_Z, false)) {
            if (shift) do_redo(e);
            else do_undo(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_Y, false)) {
            do_redo(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_0, false)) {
            /* Reset to the new 100 percent, keeping the world point under the
               canvas centre fixed so the view does not jump. */
            e->camera.zoom = ZOOM_100;
            e->camera_zoom_active = false;
            set_status(e, false, "Zoom 100%%");
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_S, false)) {
            if (shift) open_path_modal(e, MODAL_SAVE_AS);
            else save_all_floors(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_O, false)) {
            open_path_modal(e, MODAL_OPEN);
            return;
        }
    }

    if (igIsKeyPressedEx(ImGuiKey_1, false)) {
        switch_tool(e, TOOL_ROOM_COLOR);
        return;
    }
    if (igIsKeyPressedEx(ImGuiKey_2, false)) {
        switch_tool(e, TOOL_DOOR_COLOR);
        return;
    }
    if (igIsKeyPressedEx(ImGuiKey_3, false)) {
        switch_tool(e, TOOL_VISIBILITY);
        return;
    }
    if (igIsKeyPressedEx(ImGuiKey_F, false)) {
        e->fit_pending = true;
        set_status(e, false, "Fit level");
    }
    if (io->KeyShift && igIsKeyPressedEx(ImGuiKey_S, false)) {
        e->snap_objects = !e->snap_objects;
        set_status(e, false, e->snap_objects ? "Object snap on" : "Object snap off");
        return;
    }
    if (!io->KeyShift && igIsKeyPressedEx(ImGuiKey_S, false)) {
        e->snap = !e->snap;
        set_status(e, false, e->snap ? "Snap on" : "Snap off");
    }
    if (igIsKeyPressedEx(ImGuiKey_G, false)) e->show_grid = !e->show_grid;
    if (igIsKeyPressedEx(ImGuiKey_N, false)) {
        e->show_nav_cells = !e->show_nav_cells;
        if (e->show_nav_cells) ensure_nav(e);
        set_status(e, false, e->show_nav_cells ? "Nav cells shown"
                                               : "Nav cells hidden");
    }
    if (igIsKeyPressedEx(ImGuiKey_H, false)) open_path_modal(e, MODAL_HELP);
    if (igIsKeyPressedEx(ImGuiKey_Escape, false)) {
        if (gesture_active(e)) cancel_transient(e);
    }
}


/* ---- floors -------------------------------------------------------------
   The reference building has three floors. Each floor is a complete Level in
   its own file, drawn at the same world scale, so a stairwell occupies the
   same rectangle on every floor. The selector switches the active document
   without fitting the camera, exactly like the in-game map screen. */

static void sync_active_floor(Editor* e) {
    if (e->floor_count <= 0) return;
    if (e->floor_index < 0 || e->floor_index >= FLOOR_MAX) return;
    store_onion_state(e);
    e->floor_levels[e->floor_index] = e->level;
}

static bool enter_floor(Editor* e, int index) {
    if (index < 0 || index >= e->floor_count || index >= FLOOR_MAX) return false;
    if (index == e->floor_index) return false;
    if (!e->floor_loaded[index]) {
        set_status(e, true, "Floor %s has no level file", FLOOR_LABELS[index]);
        return false;
    }
    cancel_gesture(e);
    sel_clear(e);
    span_clear(e);

    bool was_play = e->play_mode;
    /* The selector changes floors, not the camera scale. Keep the current
       zoom so switching floors does not resize the plan under the user. */
    float keep_zoom = e->camera.zoom;

    sync_active_floor(e);
    e->floor_index = index;
    e->level = e->floor_levels[index];
    restore_onion_state(e);
    snprintf(e->current_path, sizeof e->current_path, "%s", e->floor_paths[index]);
    snprintf(e->path_buf, sizeof e->path_buf, "%s", e->floor_paths[index]);

    e->nav_ready = false;
    e->preview_count = 0;
    e->camera_pan_active = false;
    e->camera_zoom_active = false;

    /* Viewing a floor never moves the player. Only the explicit Place player
       action changes player_floor. The pan position also persists across the
       switch; the camera recentres only when the player starts moving or C is
       pressed. */
    if (was_play) {
        /* In play mode the viewed floor shows its own grid, so a target click
           on another floor sees the same open cells as a hover. The grid is
           cached per floor, so this is a copy. */
        e->nav_ready = false;
        ensure_nav(e);
    }
    e->follow_player = false;
    e->camera.zoom = keep_zoom;
    set_status(e, false, "Floor %s", FLOOR_LABELS[index]);
    return true;
}

static bool save_all_floors(Editor* e) {
    if (e->floor_count <= 1) {
        if (!e->current_path[0]) {
            open_path_modal(e, MODAL_SAVE_AS);
            return false;
        }
        return save_level_as(e, e->current_path);
    }
    sync_active_floor(e);
    LevelError err;
    for (int i = 0; i < e->floor_count; i++) {
        if (!e->floor_loaded[i]) continue;
        if (!level_save(&e->floor_levels[i], e->floor_paths[i], &err)) {
            snprintf(e->modal_error, sizeof e->modal_error, "%s", err.message);
            set_status(e, true, "Save failed: %s", err.message);
            return false;
        }
    }
    set_status(e, false, "Saved %d floors", e->floor_count);
    return true;
}

Editor* editor_create(const char* startup_path) {
    Editor* e = calloc(1, sizeof *e);
    if (!e) return NULL;

    apply_theme();
    for (int i = 0; i < FLOOR_MAX; i++) {
        level_init(&e->floor_levels[i]);
        if (!history_init(&e->floor_history[i])) {
            set_status(e, true, "Undo history unavailable");
        }
    }
    level_init(&e->level);
    level_init(&e->clipboard);
    e->clipboard_floor = 0;
    e->floor_count = 1;
    e->floor_index = 0;
    e->floor_loaded[0] = true;
    e->player_floor = -1;
    e->player_sw_ref = -1;
    e->player_sw_s = 0.0f;
    e->player_z = 0.0f;
    e->player_announced_floor = -1;
    e->view_manual_floor = false;
    e->onion_floor = -1;
    e->onion_alpha = 0.25f;
    e->image_onion_on = false;
    e->image_onion_alpha = 0.35f;
    e->image_onion_offset = v2(0.0f, 0.0f);
    e->image_onion_scale = 1.0f;
    e->image_onion_edit = false;
    e->waypoint_rng = 0x13579bdfu;
    e->show_nav_cells = false;
    history_reset(&e->floor_history[e->floor_index], &e->level);

    e->camera.center = v2(0.0f, 0.0f);
    e->camera.zoom = ZOOM_100;
    e->camera_zoom_active = false;
    e->tool = TOOL_ROOM_COLOR;
    e->room_brush = ROOM_COLOR_RED;
    e->door_brush = DOOR_COLOR_WHITE;
    e->vis_show_cells = false;
    e->vis_brush = 1;
    e->vis_mode = 0;
    e->preview_hidden = false;
    e->block_hidden_nav = false;
    e->show_reference_walls = true;
    e->reference_map = true;
    e->grid_size = 8.0f;
    e->grid_alpha = 46.0f / 255.0f;
    e->grid_color[0] = (float)((0x333b45 >> 16) & 0xff) / 255.0f;
    e->grid_color[1] = (float)((0x333b45 >> 8) & 0xff) / 255.0f;
    e->grid_color[2] = (float)(0x333b45 & 0xff) / 255.0f;
    e->snap = true;
    e->snap_objects = true;
    e->show_grid = true;
    e->door_width = 10.0f;
    e->label_size = 10.0f;
    e->stair_dir = STAIRS_V;
    e->stair_steps = 10;
    e->stair_flip = false;
    e->stair_fade = STAIR_FADE_SMOOTH;
    e->stair_min_alpha = 0.0f;
    e->stair_max_alpha = STAIR_ALPHA_MAX;
    e->stair_chain_mode = false;
    e->stair_from_floor = -1;
    e->stair_to_floor = -1;
    e->stair_preset = STAIRWELL_STRAIGHT;
    e->stair_climb = STAIR_CLIMB_NORTH;
    e->stair_turn_right = true;
    e->stair_well_steps = 13;
    e->stair_landing_depth = 16.0f;
    e->fit_pending = true;
    e->modal = MODAL_NONE;
    e->request_modal = MODAL_NONE;
    e->menu_height = 23.0f;
    sg_image_desc image_desc = { 0 };
    image_desc.width = PLAYER_SPRITE_W;
    image_desc.height = PLAYER_SPRITE_H;
    image_desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    image_desc.data.ptr = PLAYER_SPRITE_RGBA;
    image_desc.data.size = sizeof PLAYER_SPRITE_RGBA;
    e->player_image = sg_make_image(&image_desc);
    sg_view_desc view_desc = { 0 };
    view_desc.texture.image = e->player_image;
    e->player_view = sg_make_view(&view_desc);
    sg_sampler_desc sampler_desc = { 0 };
    sampler_desc.min_filter = SG_FILTER_LINEAR;
    sampler_desc.mag_filter = SG_FILTER_LINEAR;
    sampler_desc.wrap_u = SG_WRAP_CLAMP_TO_EDGE;
    sampler_desc.wrap_v = SG_WRAP_CLAMP_TO_EDGE;
    e->player_sampler = sg_make_sampler(&sampler_desc);
    e->player_texture = (ImTextureID)simgui_imtextureid_with_sampler(
        e->player_view, e->player_sampler);
    e->image_onion_sampler = sg_make_sampler(&sampler_desc);
    snprintf(e->current_path, sizeof e->current_path, "%s", "levels/re2-library.lvl");
    snprintf(e->path_buf, sizeof e->path_buf, "%s", e->current_path);

    const char* path = (startup_path && startup_path[0]) ? startup_path
                                                          : "levels/re2-library.lvl";
    bool loaded = false;
    /* A floor set is present when both companion files sit beside the 3F
       document. Any other startup path keeps the original single-level
       behavior. */
    const char* companions[FLOOR_MAX] = {
        "levels/re2-library-1f.lvl",
        "levels/re2-library-2f.lvl",
        path,
    };
    bool have_floors = !startup_path || startup_path[0] == '\0' ||
                       strcmp(path, "levels/re2-library.lvl") == 0 ||
                       strcmp(path, "levels/re2-library-1f.lvl") == 0 ||
                       strcmp(path, "levels/re2-library-2f.lvl") == 0;
    for (int i = 0; i < FLOOR_MAX && have_floors; i++) {
        have_floors = file_exists(companions[i]);
    }
    if (have_floors) {
        e->floor_count = FLOOR_MAX;
        for (int i = 0; i < FLOOR_MAX; i++) {
            LevelError err;
            snprintf(e->floor_paths[i], sizeof e->floor_paths[i], "%s",
                     companions[i]);
            if (level_load(&e->floor_levels[i], companions[i], &err)) {
                e->floor_loaded[i] = true;
                history_reset(&e->floor_history[i], &e->floor_levels[i]);
            } else {
                e->floor_loaded[i] = false;
                set_status(e, true, "Floor load failed: %s", err.message);
            }
        }
        e->player_floor = -1;
        for (int i = 0; i < FLOOR_MAX; i++) {
            if (e->floor_loaded[i] && e->floor_levels[i].player_present) {
                e->player_floor = i;
                break;
            }
        }
        /* A player record belongs to exactly one floor. */
        for (int i = 0; i < FLOOR_MAX; i++) {
            if (i != e->player_floor) e->floor_levels[i].player_present = false;
        }
        if (e->player_floor >= 0) {
            const Level* pf = &e->floor_levels[e->player_floor];
            e->player_z =
                pf->player_z_set ? pf->player_z : (float)e->player_floor;
        }
        e->floor_index = e->player_floor >= 0 ? e->player_floor : FLOOR_DEFAULT;
        e->level = e->floor_levels[e->floor_index];
        snprintf(e->current_path, sizeof e->current_path, "%s",
                 e->floor_paths[e->floor_index]);
        snprintf(e->path_buf, sizeof e->path_buf, "%s", e->current_path);
        loaded = e->floor_loaded[e->floor_index];
    } else if (file_exists(path)) {
        LevelError err;
        if (level_load(&e->level, path, &err)) {
            loaded = true;
            e->player_floor = e->level.player_present ? 0 : -1;
            e->player_z = e->level.player_z_set ? e->level.player_z
                                                : (float)e->player_floor;
            snprintf(e->current_path, sizeof e->current_path, "%s", path);
            snprintf(e->path_buf, sizeof e->path_buf, "%s", path);
            snprintf(e->floor_paths[0], sizeof e->floor_paths[0], "%s", path);
        } else {
            set_status(e, true, "Startup level failed: %s", err.message);
        }
    } else {
        set_status(e, true, "Startup level not found: %s", path);
    }

    if (!loaded && strcmp(path, "levels/re2-library.lvl") != 0 &&
        file_exists("levels/re2-library.lvl")) {
        LevelError err;
        if (level_load(&e->level, "levels/re2-library.lvl", &err)) {
            loaded = true;
            snprintf(e->current_path, sizeof e->current_path, "%s",
                     "levels/re2-library.lvl");
            snprintf(e->path_buf, sizeof e->path_buf, "%s", e->current_path);
            set_status(e, false, "Loaded demo level instead");
        }
    }

    history_reset(&e->floor_history[e->floor_index], &e->level);
    if (loaded) {
        set_status(e, false, "Loaded %s", e->current_path);
    } else if (!e->status[0]) {
        set_status(e, true, "No level loaded");
    }
    restore_onion_state(e);
    return e;
}


static unsigned map_col(unsigned rgb, float alpha) {
    unsigned r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
    unsigned a = (unsigned)(clampf(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    return r | (g << 8) | (b << 16) | (a << 24);
}

static void map_world_line(const Editor* e, Vec2 a, Vec2 b, float width,
                           unsigned color) {
    ImVec2 pa = world_to_screen(e, a);
    ImVec2 pb = world_to_screen(e, b);
    map_render_line(pa.x, pa.y, pb.x, pb.y, width, color);
}

static void map_stair_flight(const Editor* e, const StairwellFlight* fl,
                             float alpha) {
    Rect r = fl->rect;
    bool horiz = stairwell_flight_is_horizontal(fl->dir);
    int steps = fl->steps > 0 ? fl->steps : 1;
    bool bright_at_max = fl->dir == STAIR_CLIMB_SOUTH ||
                         fl->dir == STAIR_CLIMB_EAST;
    for (int q = 0; q <= steps; q++) {
        float t = (float)q / (float)steps;
        float grad = bright_at_max ? t : 1.0f - t;
        float a = 0.28f + 0.62f * grad;
        if (horiz) {
            float x = r.min.x + (r.max.x - r.min.x) * t;
            map_world_line(e, v2(x, r.min.y), v2(x, r.max.y), 1.2f,
                           map_col(0xa8adb2, a * alpha));
        } else {
            float y = r.min.y + (r.max.y - r.min.y) * t;
            map_world_line(e, v2(r.min.x, y), v2(r.max.x, y), 1.2f,
                           map_col(0xa8adb2, a * alpha));
        }
    }
    unsigned rail = map_col(0xd0d4d8, alpha);
    if (horiz) {
        map_world_line(e, v2(r.min.x, r.min.y), v2(r.max.x, r.min.y), 1.4f,
                       rail);
        map_world_line(e, v2(r.min.x, r.max.y), v2(r.max.x, r.max.y), 1.4f,
                       rail);
    } else {
        map_world_line(e, v2(r.min.x, r.min.y), v2(r.min.x, r.max.y), 1.4f,
                       rail);
        map_world_line(e, v2(r.max.x, r.min.y), v2(r.max.x, r.max.y), 1.4f,
                       rail);
    }
    Vec2 c = v2((r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f);
    Vec2 dir = stairwell_flight_dir_vec(fl->dir);
    Vec2 side = v2(-dir.y, dir.x);
    Vec2 tip = v2_add(c, v2_scale(dir, 4.0f));
    Vec2 a = v2_add(v2_sub(c, v2_scale(dir, 1.5f)), v2_scale(side, 2.8f));
    Vec2 b = v2_add(v2_sub(c, v2_scale(dir, 1.5f)), v2_scale(side, -2.8f));
    unsigned chev = map_col(0x6f7b8a, 0.85f * alpha);
    map_world_line(e, tip, a, 1.3f, chev);
    map_world_line(e, tip, b, 1.3f, chev);
}

static void map_one_stairwell(const Editor* e, const Stairwell* sw,
                              float alpha) {
    if (!sw || alpha <= 0.02f) return;
    for (int k = 0; k < sw->flight_count; k++) {
        map_stair_flight(e, &sw->flights[k], alpha);
    }
}

static void map_stairwells(const Editor* e) {
    float view_z = current_view_z(e);
    const Stairwell* active = NULL;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (e->play_mode && sw_ref(f, i) == e->player_sw_ref) active = sw;
        }
    }
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (sw == active) continue;
            if (!e->play_mode && !stairwell_visible_on(sw, e->floor_index)) {
                continue;
            }
            if (e->play_mode) {
                if (view_z < (float)sw->low_floor - 0.01f ||
                    view_z > (float)sw->high_floor + 0.01f) {
                    continue;
                }
            }
            float dist = 0.0f;
            if (view_z < (float)sw->low_floor) dist = sw->low_floor - view_z;
            if (view_z > (float)sw->high_floor) dist = view_z - sw->high_floor;
            float alpha = e->play_mode ? clampf(1.0f - dist, 0.0f, 1.0f) : 1.0f;
            if (active &&
                rect_overlaps(stairwell_bounds(sw), stairwell_bounds(active))) {
                alpha *= 0.35f;
            }
            map_one_stairwell(e, sw, alpha);
        }
    }
    if (active) map_one_stairwell(e, active, 1.0f);
}

static void map_ladders(const Editor* e) {
    int floor = e->play_mode ? (int)floorf(current_view_z(e)) : e->floor_index;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->ladder_count; i++) {
            const Ladder* ld = &lv->ladders[i];
            if (!ladder_visible_on(ld, floor)) continue;
            float w = 5.0f, h = 10.0f;
            Vec2 p = ld->pos;
            unsigned back = map_col(0x050506, 0.95f);
            unsigned col = map_col(0xe4e6e8, 1.0f);
            map_world_line(e, v2(p.x - w, p.y - h), v2(p.x - w, p.y + h), 4.0f,
                           back);
            map_world_line(e, v2(p.x + w, p.y - h), v2(p.x + w, p.y + h), 4.0f,
                           back);
            for (int k = 0; k < 4; k++) {
                float y = p.y - h + (2.0f * h) * (float)k / 3.0f;
                map_world_line(e, v2(p.x - w, y), v2(p.x + w, y), 3.6f, back);
            }
            map_world_line(e, v2(p.x - w, p.y - h), v2(p.x - w, p.y + h), 1.4f,
                           col);
            map_world_line(e, v2(p.x + w, p.y - h), v2(p.x + w, p.y + h), 1.4f,
                           col);
            for (int k = 0; k < 4; k++) {
                float y = p.y - h + (2.0f * h) * (float)k / 3.0f;
                map_world_line(e, v2(p.x - w, y), v2(p.x + w, y), 1.2f, col);
            }
        }
    }
}

static void map_floor(const Editor* e, const Level* lv, float alpha) {
    if (!lv || alpha <= 0.001f) return;
    int hover_room = -1;
    if (lv == &e->level && e->tool == TOOL_ROOM_COLOR && e->cursor_valid) {
        hover_room = level_room_at(lv, e->cursor_world);
    }
    if (hover_room >= 0 && hover_room < lv->room_count) {
        const RoomRegion* hr = &lv->rooms[hover_room];
        for (int k = 0; k < hr->rect_count; k++) {
            Rect r = hr->rects[k];
            unsigned hc = map_col(0x5aa0c8, 0.9f);
            map_world_line(e, r.min, v2(r.max.x, r.min.y), 1.8f, hc);
            map_world_line(e, v2(r.max.x, r.min.y), r.max, 1.8f, hc);
            map_world_line(e, r.max, v2(r.min.x, r.max.y), 1.8f, hc);
            map_world_line(e, v2(r.min.x, r.max.y), r.min, 1.8f, hc);
        }
    }
    float wall_px = fmaxf(2.0f, e->camera.zoom * 0.35f);
    for (int i = 0; i < lv->wall_count && !e->reference_map; i++) {
        const Wall* w = &lv->walls[i];
        if (e->show_reference_walls && !w->detail) continue;
        float t0[LEVEL_MAX_DOORS + 1], t1[LEVEL_MAX_DOORS + 1];
        int n = level_wall_solid_spans_ex(lv, w->id, 0.0f, true, t0, t1,
                                          LEVEL_MAX_DOORS + 1);
        unsigned col = map_col(w->detail ? 0xdcdcd6 : 0xb4b4ae,
                               (w->detail ? 1.0f : 0.62f) * alpha);
        for (int k = 0; k < n; k++) {
            Vec2 a = segment_point(w->a, w->b, t0[k]);
            Vec2 b = segment_point(w->a, w->b, t1[k]);
            map_world_line(e, a, b, w->detail ? wall_px * 0.7f : wall_px, col);
        }
    }
    for (int i = 0; i < lv->door_count && !e->reference_map; i++) {
        const Door* d = &lv->doors[i];
        if (d->hidden) continue;
        const Wall* w = level_wall_by_id_const(lv, d->wall);
        if (!w) continue;
        Vec2 a, b;
        level_door_span(lv, d, &a, &b);
        unsigned fill = d->color == DOOR_COLOR_BLUE   ? 0x2d52c4
                        : d->color == DOOR_COLOR_RED ? 0xb42428
                                                     : 0xdcdcdc;
        map_world_line(e, a, b, fmaxf(4.0f, e->camera.zoom * 1.2f),
                       map_col(0x050506, alpha));
        map_world_line(e, a, b, fmaxf(3.0f, e->camera.zoom * 0.8f),
                       map_col(fill, alpha));
        if (lv == &e->level && e->tool == TOOL_DOOR_COLOR && e->cursor_valid &&
            nearest_door(e, e->cursor_world) == i) {
            map_world_line(e, a, b, fmaxf(5.0f, e->camera.zoom * 1.4f),
                           map_col(0x5aa0c8, 0.8f));
        }
    }
    for (int s = 0; s < lv->stairs_count && !e->reference_map; s++) {
        const Stairs* st = &lv->stairs[s];
        Rect r = level_stairs_rect(st);
        bool horiz = st->dir == STAIRS_H;
        int steps = st->steps > 0 ? st->steps : 1;
        for (int k = 0; k <= steps; k++) {
            float t = (float)k / (float)steps;
            float a = 0.28f + 0.62f * (st->bottom ? 1.0f - t : t);
            if (horiz) {
                float x = r.min.x + (r.max.x - r.min.x) * t;
                map_world_line(e, v2(x, r.min.y), v2(x, r.max.y), 1.2f,
                               map_col(0xa8adb2, a * alpha));
            } else {
                float y = r.min.y + (r.max.y - r.min.y) * t;
                map_world_line(e, v2(r.min.x, y), v2(r.max.x, y), 1.2f,
                               map_col(0xa8adb2, a * alpha));
            }
        }
    }
}

void editor_render_map(Editor* e) {
    if (!e) return;
    Rect canvas = e->canvas;
    if (canvas.max.x - canvas.min.x < 4.0f) return;
    map_render_begin(canvas, sapp_dpi_scale());
    int bg_floor = e->floor_index;
    if (e->play_mode && e->player_floor >= 0) {
        bg_floor = (int)floorf(current_view_z(e));
        if (bg_floor < 0) bg_floor = 0;
        if (bg_floor > e->floor_count - 1) bg_floor = e->floor_count - 1;
    }
    const Level* bg_lv = level_for_floor_const(e, bg_floor);
    if (bg_lv && bg_lv->vis.initialized) {
        map_render_background(bg_floor, bg_lv->vis.visible, bg_lv->vis.cols,
                              bg_lv->vis.rows, bg_lv->vis.origin,
                              bg_lv->vis.cell, e->camera.center,
                              e->camera.zoom, e->play_mode,
                              e->preview_hidden, e->show_grid);
    }
    if (e->play_mode && e->player_floor >= 0) {
        const Level* lo_rooms = level_for_floor_const(e, bg_floor);
        if (lo_rooms) map_render_rooms(bg_floor, lo_rooms, 1.0f);
    } else {
        const Level* active_rooms = level_for_floor_const(e, e->floor_index);
        if (active_rooms) map_render_rooms(e->floor_index, active_rooms, 1.0f);
    }
    {
        const char* suffix = bg_floor == 0 ? "1f"
                             : bg_floor == 1 ? "2f"
                                             : "3f";
        char ref_path[256];
        snprintf(ref_path, sizeof ref_path,
                 "docs/re2-overhaul/ref/aligned_%s.png", suffix);
        map_render_reference(bg_floor, ref_path,
                             v2(-1280.0f / 3.0f, -1200.0f / 3.0f), 3.0f);
    }
    if (e->play_mode && e->player_floor >= 0) {
        float lo_a = 1.0f, hi_a = 0.0f;
        crossfade_alphas(e, &lo_a, &hi_a);
        float vz = current_view_z(e);
        int f_lo = (int)floorf(vz);
        if (f_lo < 0) f_lo = 0;
        if (f_lo > e->floor_count - 1) f_lo = e->floor_count - 1;
        int f_hi = f_lo + 1 < e->floor_count ? f_lo + 1 : f_lo;
        map_floor(e, level_for_floor_const(e, f_lo), lo_a);
        if (f_hi != f_lo) map_floor(e, level_for_floor_const(e, f_hi), hi_a);
    } else {
        map_floor(e, level_for_floor_const(e, e->floor_index), 1.0f);
        if (e->onion_floor >= 0 && e->onion_floor < e->floor_count &&
            e->onion_floor != e->floor_index) {
            map_floor(e, level_for_floor_const(e, e->onion_floor),
                      e->onion_alpha);
        }
    }
    if (!e->reference_map) {
        map_stairwells(e);
        map_ladders(e);
    }
    if (e->player_floor >= 0) {
        const Level* owner = level_for_floor_const(e, e->player_floor);
        if (owner && owner->player_present &&
            fabsf(e->player_z - current_view_z(e)) < 0.99f) {
            ImVec2 c = world_to_screen(e, owner->player_pos);
            map_render_player(c.x, c.y, 14.0f, owner->player_heading);
        }
    }

    map_render_finish();
}

void editor_draw_map(Editor* e) {
    (void)e;
    map_render_draw();
}

void editor_destroy(Editor* e) {
    if (!e) return;
    release_image_onion(e);
    if (e->image_onion_sampler.id) {
        sg_destroy_sampler(e->image_onion_sampler);
    }
    if (e->player_sampler.id) sg_destroy_sampler(e->player_sampler);
    if (e->player_view.id) sg_destroy_view(e->player_view);
    if (e->player_image.id) sg_destroy_image(e->player_image);
    for (int i = 0; i < FLOOR_MAX; i++) history_shutdown(&e->floor_history[i]);
    map_render_shutdown();
    free(e);
}

void editor_frame(Editor* e) {
    if (!e) return;
    flush_retired_image_onion(e);
    ImGuiIO* io = igGetIO();
    e->display_w = io->DisplaySize.x;
    e->display_h = io->DisplaySize.y;

    draw_menu(e);

    float bottom = e->display_h;
    float canvas_x0 = PANEL_LEFT_W;
    float canvas_x1 = e->display_w - PANEL_RIGHT_W;
    if (canvas_x1 < canvas_x0 + 80.0f) canvas_x1 = canvas_x0 + 80.0f;
    e->canvas = rect_from_points(v2(canvas_x0, e->menu_height), v2(canvas_x1, bottom));

    cross_repro_frame(e);
    if (!e->paused) {
        update_player(e, io->DeltaTime);
        update_camera(e, io->DeltaTime);
    }
    update_player_preview(e);
    draw_left_panel(e);
    draw_inspector(e);
    draw_canvas(e, io->MousePos, mouse_available(io->MousePos));
    handle_shortcuts(e);
    draw_modals(e);
}
