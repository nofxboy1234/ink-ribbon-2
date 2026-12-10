#include "editor.h"

#include "cimgui.h"
#include "geom.h"
#include "level.h"
#include "nav.h"
#include "player_sprite.h"
#include "render3d.h"
#include "view3d.h"
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_imgui.h"

#include <dirent.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(__GNUC__)
#define EDITOR_UNUSED __attribute__((unused))
#else
#define EDITOR_UNUSED
#endif
#include <string.h>
#include <sys/stat.h>

/* PNG, JPEG, BMP, TGA, GIF, and the other stb formats are decoded in-process
   so the onion-skin image needs no external tool. */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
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
    TOOL_SELECT = 0,
    TOOL_LINE,
    TOOL_RECT,
    TOOL_DOOR,
    TOOL_STAIRS,
    TOOL_LABEL,
    TOOL_COUNT,
} Tool;

typedef enum {
    SEL_NONE = 0,
    SEL_WALL,
    SEL_DOOR,
    SEL_LABEL,
    SEL_STAIRS,
    SEL_STAIRWELL,
    SEL_KIND_COUNT,
} SelKind;

typedef enum {
    HIT_NONE = 0,
    HIT_WALL,
    HIT_SHAPE_INTERIOR,
    HIT_DOOR,
    HIT_LABEL,
    HIT_STAIRS,
    HIT_STAIRWELL,
} HitKind;

typedef enum {
    MODAL_NONE = 0,
    MODAL_OPEN,
    MODAL_SAVE_AS,
    MODAL_HELP,
    MODAL_IMAGE,
} Modal;

typedef enum {
    GESTURE_NONE = 0,
    GESTURE_CHAIN,
    GESTURE_MARQUEE,
    GESTURE_MOVE,
    /* A press on a wall corner moves that corner and the walls that meet it. */
    GESTURE_VERTEX,
    GESTURE_SPAN_END,
    GESTURE_RESHAPE,
    GESTURE_DOOR_SLIDE,
    GESTURE_DOOR_RESIZE,
    GESTURE_STAIRS_RESIZE,
    GESTURE_STAIRWELL_RESIZE,
    /* The Rectangle tool drags a new rectangle. The Stairs tool drags a stair
       footprint. */
    GESTURE_RECT_DRAW,
    GESTURE_STAIRWELL_DRAW,
    /* A Line press waits for the release to tell a click from a plain drag. */
    GESTURE_LINE_PENDING,
} GestureKind;

/* Which edge of a stair footprint a resize drag moves. The opposite edge stays
   fixed, so the drag only ever changes one extent. */
typedef enum {
    STAIR_EDGE_NONE = 0,
    STAIR_EDGE_LEFT,
    STAIR_EDGE_RIGHT,
    STAIR_EDGE_TOP,
    STAIR_EDGE_BOTTOM,
} StairEdge;

/* The Stairs tool's in-progress flight chain. It lives on the Editor so
   switching floors to look at the other end keeps it, and a half-built
   stairwell never enters a Level. */
typedef struct {
    bool active;
    int low_floor;
    int high_floor;
    Rect rects[STAIRWELL_MAX_FLIGHTS];
    StairClimbDir dirs[STAIRWELL_MAX_FLIGHTS];
    int steps[STAIRWELL_MAX_FLIGHTS];
    int count;
} StairChainDraft;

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

/* A marquee either marks the crossed part of each wall for cutting, or
   selects every wall it touches as a whole object. */
typedef enum {
    MARQUEE_PARTIAL = 0,
    MARQUEE_FULL,
} MarqueeMode;

/* What a press landed on. A shape interior and a single edge both resolve to
   a wall set so selection and gestures have one path. */
typedef struct {
    SelKind kind;
    int index;
    int walls[LEVEL_MAX_WALLS];
    int wall_count;
} Target;

typedef struct {
    GestureKind kind;
    Vec2 pts[LEVEL_MAX_WALLS + 1];
    int point_count;
    int wall_count;
    ShapeId shape;
    Vec2 press_screen;
    Vec2 press_world;
    Vec2 cur_world;
    Vec2 anchor;
    Vec2 move_applied;
    /* The current position of the corner a vertex drag grabbed. */
    Vec2 vertex;
    int object_index;
    bool walls[LEVEL_MAX_WALLS];
    int ref_wall_x;
    int ref_wall_y;
    float ref_start_x;
    float ref_start_y;
    Target collapse;
    bool collapse_on_release;
    bool additive;
    bool moved;
    float fixed_t;
    int stair_edge;
    float stair_fixed;
    /* Which component of a selected stairwell a resize drag holds. */
    int sw_element_kind; /* 0 = flight, 1 = landing */
    int sw_element_idx;
    int sw_ref;
    /* The Line press interrupted an active click-click chain, so its points
       survive under the pending gesture and the release continues it. */
    bool chain_active;
    /* Which end of the marked section a span-end drag holds, 0 or 1. */
    int span_end;
} Gesture;

typedef struct {
    Vec2 center;
    float zoom;
} Camera;

typedef struct {
    SelKind kind;
    int index;
} SelRef;

/* A marked section of one wall. t0 and t1 order along the wall. */
typedef struct {
    WallId wall;
    float t0, t1;
} Span;

#define STAIRWELL_REF_MAX (FLOOR_MAX * LEVEL_MAX_STAIRWELLS)

typedef struct {
    bool walls[LEVEL_MAX_WALLS];
    bool doors[LEVEL_MAX_DOORS];
    bool labels[LEVEL_MAX_LABELS];
    bool stairs[LEVEL_MAX_STAIRS];
    bool stairwells[STAIRWELL_REF_MAX];
    SelRef primary;
} Selection;

typedef struct {
    HitKind kind;
    int index;
} Hit;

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
    bool clipboard_has_content;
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
    /* 3D map view. The camera projects floor-space geometry through the
       canvas ImDrawList, so the 2D editor remains the source of truth. */
    bool view_3d;
    Camera3D cam3d;
    bool view3d_orbit_active;
    bool view3d_pan_active;
    bool view3d_pan_vertical;
    int view3d_button;
    bool view3d_click_double;
    Vec2 view3d_press_screen;
    bool view3d_dragged;
    float view3d_floor_alpha;
    bool view3d_floor_hidden[FLOOR_MAX];
    bool hover3d_valid;
    RouteEndpoint3D hover3d_ep;
    /* Smooth 0..1 swing amount per floor and door, for the GPU door panels. */
    float door_open[FLOOR_MAX][LEVEL_MAX_DOORS];
    float wall_height_frac;
    Rect canvas;
    float menu_height;
    float display_w;
    float display_h;

    Tool tool;
    Selection selection;
    Gesture gesture;
    /* The wall sections Select marked to cut. It sits beside the selection
       instead of inside it, so selecting, reshaping, and cutting never share
       a flag. Per wall the intervals are ordered and disjoint, so Delete cuts
       each marked piece once. */
    Span spans[LEVEL_MAX_WALLS];
    int span_count;
    bool fit_pending;
    bool pan_active;

    float grid_size;
    float grid_alpha;
    float grid_color[3];
    bool snap;
    bool snap_objects;
    bool show_grid;
    bool marquee_armed;
    MarqueeMode marquee_mode;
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
    StairChainDraft stair_draft;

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
    "Select", "Line", "Rectangle", "Door", "Stairs", "Label",
};

static const char* TOOL_HINTS[TOOL_COUNT] = {
    "click an object to select it, drag a box to mark wall sections, drag a wall edge to reshape, drag a corner to resize",
    "click to add a wall; click the first point or press Enter to close the chain",
    "drag a rectangle; overlapping rectangles union into one outline",
    "hover a wall and click to place a door; drag its ends with Select to resize",
    "drag a stairwell box (Preset) or a flight at a time (Chain); Enter finishes a chain",
    "click to place a label, then type its text",
};
static bool save_all_floors(Editor* e);
static bool enter_floor(Editor* e, int index);
static void copy_selection(Editor* e);
static void paste_clipboard(Editor* e);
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
static void floor_combo_items(char* out, size_t cap, int floor_count);
static void cancel_transient(Editor* e);
static void set_view_3d(Editor* e, bool on);
static void fit_camera_3d(Editor* e);
static void init_view3d_camera(Editor* e);
static int sw_ref(int owner_floor, int idx);
static bool sel_has(const Selection* s, SelKind kind, int index);
static int sel_count_kind(const Selection* s, SelKind kind);
static void stair_transition_message(char* out, size_t cap, int from_floor,
                                     int to_floor);
static Vec2 draw_snap_point(const Editor* e, Vec2 p);
static Vec2 draw_snap_line_point(const Editor* e, Vec2 anchor, Vec2 cursor);
static float screen_dist(ImVec2 a, ImVec2 b);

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
        bool ok = nav_build_with_rails(&e->floor_nav[floor], level,
                                       NAV_CELL_SIZE, PLAYER_RADIUS, extra,
                                       extra_count);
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

static void commit_floor(Editor* e, int floor, const char* message) {
    if (floor == e->floor_index) {
        commit(e, message);
        return;
    }
    if (floor < 0 || floor >= e->floor_count || floor >= FLOOR_MAX ||
        !e->floor_loaded[floor]) {
        return;
    }
    invalidate_nav(e, floor);
    invalidate_floor_stairwell_nav(e, floor);
    history_commit(&e->floor_history[floor], &e->floor_levels[floor]);
    if (message && message[0]) set_status(e, false, "%s", message);
}

/* Restore every loaded floor to its committed snapshot. A drag can mutate an
   off-floor stairwell while another floor is viewed, so Esc and a tool switch
   must roll back all of them, not just the active document. */
static void restore_committed_floors(Editor* e) {
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        if (!e->floor_loaded[f]) continue;
        if (f == e->floor_index) {
            history_restore_current(&e->floor_history[f], &e->level);
        } else {
            history_restore_current(&e->floor_history[f],
                                    &e->floor_levels[f]);
        }
        invalidate_nav(e, f);
    }
}

static bool selection_touches_active_floor(const Editor* e) {
    const Selection* s = &e->selection;
    if (sel_count_kind(s, SEL_WALL) > 0 || sel_count_kind(s, SEL_DOOR) > 0 ||
        sel_count_kind(s, SEL_LABEL) > 0 ||
        sel_count_kind(s, SEL_STAIRS) > 0) {
        return true;
    }
    for (int i = 0; i < e->level.stairwell_count; i++) {
        if (sel_has(s, SEL_STAIRWELL, sw_ref(e->floor_index, i))) return true;
    }
    return false;
}

static int sw_ref(int owner_floor, int idx) {
    return owner_floor * LEVEL_MAX_STAIRWELLS + idx;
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

static Stairwell* stairwell_by_ref(Editor* e, int ref) {
    if (ref < 0 || ref >= STAIRWELL_REF_MAX) return NULL;
    int f = sw_ref_floor(ref);
    int idx = sw_ref_index(ref);
    Level* lv = level_for_floor(e, f);
    if (!lv || idx < 0 || idx >= lv->stairwell_count) return NULL;
    return &lv->stairwells[idx];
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

static int visible_stairwell_count(const Editor* e, int floor) {
    int n = 0;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            if (stairwell_visible_on(&lv->stairwells[i], floor)) n++;
        }
    }
    return n;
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

static Vec2 snapped(const Editor* e, Vec2 p) {
    return e->snap ? snap_grid(p, e->grid_size) : p;
}

static float snap_scalar(float value, float grid) {
    return snap_grid(v2(value, 0.0f), grid).x;
}

static float snap_wall_t(const Wall* wall, float t, float grid) {
    Vec2 p = segment_point(wall->a, wall->b, t);
    if (wall_is_vertical(wall)) p.y = snap_scalar(p.y, grid);
    else p.x = snap_scalar(p.x, grid);
    return point_segment_t(p, wall->a, wall->b);
}

static bool primary_anchor(const Editor* e, Vec2* out) {
    SelRef ref = e->selection.primary;
    switch (ref.kind) {
        case SEL_LABEL:
            if (ref.index < 0 || ref.index >= e->level.label_count) return false;
            *out = e->level.labels[ref.index].pos;
            return true;
        case SEL_STAIRS:
            if (ref.index < 0 || ref.index >= e->level.stairs_count) return false;
            *out = e->level.stairs[ref.index].pos;
            return true;
        case SEL_STAIRWELL: {
            const Stairwell* sw = stairwell_by_ref_const(e, ref.index);
            if (!sw || !stairwell_visible_on(sw, e->floor_index)) return false;
            Rect b = stairwell_bounds(sw);
            *out = v2((b.min.x + b.max.x) * 0.5f,
                      (b.min.y + b.max.y) * 0.5f);
            return true;
        }
        case SEL_WALL:
            if (ref.index < 0 || ref.index >= e->level.wall_count) return false;
            *out = e->level.walls[ref.index].a;
            return true;
        case SEL_DOOR:
            if (ref.index < 0 || ref.index >= e->level.door_count) return false;
            if (!level_wall_by_id_const(&e->level, e->level.doors[ref.index].wall)) {
                return false;
            }
            *out = level_door_center(&e->level, &e->level.doors[ref.index]);
            return true;
        default:
            return false;
    }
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

static float screen_dist(ImVec2 a, ImVec2 b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    return sqrtf(dx * dx + dy * dy);
}

static ImVec2 v2_to_im(Vec2 p) {
    return (ImVec2){ p.x, p.y };
}

static bool gesture_active(const Editor* e) {
    return e->gesture.kind != GESTURE_NONE;
}

static bool gesture_is_drag(const Editor* e) {
    return e->gesture.kind == GESTURE_MOVE || e->gesture.kind == GESTURE_VERTEX ||
           e->gesture.kind == GESTURE_SPAN_END ||
           e->gesture.kind == GESTURE_RESHAPE ||
           e->gesture.kind == GESTURE_DOOR_SLIDE ||
           e->gesture.kind == GESTURE_DOOR_RESIZE ||
           e->gesture.kind == GESTURE_STAIRS_RESIZE ||
           e->gesture.kind == GESTURE_STAIRWELL_RESIZE ||
           e->gesture.kind == GESTURE_STAIRWELL_DRAW ||
           e->gesture.kind == GESTURE_RECT_DRAW ||
           e->gesture.kind == GESTURE_LINE_PENDING ||
           e->gesture.kind == GESTURE_MARQUEE;
}

static void cancel_gesture(Editor* e) {
    memset(&e->gesture, 0, sizeof e->gesture);
}

/* A flight chain never reaches a Level until it is committed, so every path
   that leaves the Stairs tool or replaces the floor set drops it. */
static void cancel_stair_draft(Editor* e) {
    e->stair_draft.active = false;
    e->stair_draft.count = 0;
}

/* Sections live in one canonical list: per wall the intervals are ordered and
   disjoint, so Delete cuts the far piece first and never cuts a piece twice. */
static void span_clear(Editor* e) {
    e->span_count = 0;
}

static bool span_touches(float a0, float a1, float b0, float b1) {
    return a0 <= b1 + 1e-5f && b0 <= a1 + 1e-5f;
}

static void span_add(Editor* e, WallId wall, float t0, float t1) {
    if (t0 > t1) {
        float swap = t0;
        t0 = t1;
        t1 = swap;
    }
    t0 = clampf(t0, 0.0f, 1.0f);
    t1 = clampf(t1, 0.0f, 1.0f);
    if (t1 - t0 < 1e-3f) return;

    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < e->span_count; i++) {
            Span* s = &e->spans[i];
            if (s->wall != wall || !span_touches(s->t0, s->t1, t0, t1)) continue;
            t0 = fminf(t0, s->t0);
            t1 = fmaxf(t1, s->t1);
            memmove(&e->spans[i], &e->spans[i + 1],
                    (size_t)(e->span_count - i - 1) * sizeof e->spans[0]);
            e->span_count--;
            merged = true;
            break;
        }
    }
    if (e->span_count >= LEVEL_MAX_WALLS) return;
    e->spans[e->span_count++] = (Span){ wall, t0, t1 };
}

/* Drops marks whose wall has gone, so an undo or a cut cannot leave a section
   pointing at nothing. */
static void span_prune(Editor* e) {
    int keep = 0;
    for (int i = 0; i < e->span_count; i++) {
        if (!level_wall_by_id_const(&e->level, e->spans[i].wall)) continue;
        e->spans[keep++] = e->spans[i];
    }
    e->span_count = keep;
}

/* A chain creates its shape on the first click, so a chain cancelled before
   its first wall would otherwise leave an empty shape behind. */
static void discard_empty_chain_shape(Editor* e) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_CHAIN || g->shape == 0) return;
    int first_wall;
    if (level_shape_wall_indices(&e->level, g->shape, &first_wall, 1) > 0) return;
    level_delete_shape(&e->level, g->shape);
}

static bool* sel_pool(Selection* s, SelKind kind) {
    switch (kind) {
        case SEL_WALL: return s->walls;
        case SEL_DOOR: return s->doors;
        case SEL_LABEL: return s->labels;
        case SEL_STAIRS: return s->stairs;
        case SEL_STAIRWELL: return s->stairwells;
        case SEL_NONE:
        default: return NULL;
    }
}

static const bool* sel_pool_const(const Selection* s, SelKind kind) {
    switch (kind) {
        case SEL_WALL: return s->walls;
        case SEL_DOOR: return s->doors;
        case SEL_LABEL: return s->labels;
        case SEL_STAIRS: return s->stairs;
        case SEL_STAIRWELL: return s->stairwells;
        case SEL_NONE:
        default: return NULL;
    }
}

static int sel_cap(SelKind kind) {
    switch (kind) {
        case SEL_WALL: return LEVEL_MAX_WALLS;
        case SEL_DOOR: return LEVEL_MAX_DOORS;
        case SEL_LABEL: return LEVEL_MAX_LABELS;
        case SEL_STAIRS: return LEVEL_MAX_STAIRS;
        case SEL_STAIRWELL: return STAIRWELL_REF_MAX;
        case SEL_NONE:
        default: return 0;
    }
}

static bool sel_has(const Selection* s, SelKind kind, int index) {
    const bool* bits = sel_pool_const(s, kind);
    if (!bits || index < 0 || index >= sel_cap(kind)) return false;
    return bits[index];
}

static int sel_count_kind(const Selection* s, SelKind kind) {
    const bool* bits = sel_pool_const(s, kind);
    int cap = sel_cap(kind);
    int n = 0;
    for (int i = 0; i < cap; i++) {
        if (bits[i]) n++;
    }
    return n;
}

static int sel_count(const Selection* s) {
    int n = 0;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        n += sel_count_kind(s, (SelKind)k);
    }
    return n;
}

static void sel_prune(Editor* e);

static bool object_locked(const Editor* e, SelKind kind, int index) {
    switch (kind) {
        case SEL_WALL:
            return index >= 0 && index < e->level.wall_count &&
                   e->level.walls[index].locked;
        case SEL_DOOR:
            return index >= 0 && index < e->level.door_count &&
                   e->level.doors[index].locked;
        case SEL_LABEL:
            return index >= 0 && index < e->level.label_count &&
                   e->level.labels[index].locked;
        case SEL_STAIRS:
            return index >= 0 && index < e->level.stairs_count &&
                   e->level.stairs[index].locked;
        case SEL_STAIRWELL: {
            const Stairwell* sw = stairwell_by_ref_const(e, index);
            return sw != NULL && sw->locked;
        }
        case SEL_NONE:
        default:
            return false;
    }
}

static bool wall_has_locked_door(const Editor* e, int wall_index) {
    if (wall_index < 0 || wall_index >= e->level.wall_count) return false;
    WallId id = e->level.walls[wall_index].id;
    for (int i = 0; i < e->level.door_count; i++) {
        if (e->level.doors[i].wall == id && e->level.doors[i].locked) return true;
    }
    return false;
}

static bool selection_has_locked(const Editor* e) {
    const Selection* s = &e->selection;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        const bool* bits = sel_pool_const(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            if (object_locked(e, kind, i)) return true;
            if (kind == SEL_WALL && wall_has_locked_door(e, i)) return true;
        }
    }
    return false;
}

static bool selection_all_locked(const Editor* e) {
    const Selection* s = &e->selection;
    int n = 0;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        const bool* bits = sel_pool_const(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            n++;
            if (!object_locked(e, kind, i)) return false;
        }
    }
    return n > 0;
}

static void set_selection_locked(Editor* e, bool locked) {
    Selection* s = &e->selection;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        bool* bits = sel_pool(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            switch (kind) {
                case SEL_WALL: e->level.walls[i].locked = locked; break;
                case SEL_DOOR: e->level.doors[i].locked = locked; break;
                case SEL_LABEL: e->level.labels[i].locked = locked; break;
                case SEL_STAIRS: e->level.stairs[i].locked = locked; break;
                case SEL_STAIRWELL: {
                    Stairwell* sw = stairwell_by_ref(e, i);
                    if (sw) sw->locked = locked;
                    break;
                }
                case SEL_NONE:
                default: break;
            }
        }
    }
    /* Locking a room's walls also locks the doors hosted by those walls. */
    for (int d = 0; d < e->level.door_count; d++) {
        if (s->doors[d]) continue;
        int wall = level_find_wall_index(&e->level, e->level.doors[d].wall);
        if (wall >= 0 && s->walls[wall]) e->level.doors[d].locked = locked;
    }
}

static void toggle_selection_lock(Editor* e) {
    sel_prune(e);
    int n = sel_count(&e->selection);
    if (n == 0) {
        set_status(e, true, "Select something before locking it");
        return;
    }
    bool lock = !selection_all_locked(e);
    set_selection_locked(e, lock);
    set_status(e, false, lock ? "Selection locked" : "Selection unlocked");
}

static void sel_clear(Editor* e) {
    memset(&e->selection, 0, sizeof e->selection);
    e->selection.primary.kind = SEL_NONE;
    e->selection.primary.index = -1;
    e->label_buf_ready = false;
}

static void sel_promote(Editor* e) {
    Selection* s = &e->selection;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        const bool* bits = sel_pool_const(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            if (s->primary.kind != kind || s->primary.index != i) {
                s->primary = (SelRef){ kind, i };
                e->label_buf_ready = false;
            }
            return;
        }
    }
    if (s->primary.kind != SEL_NONE || s->primary.index != -1) {
        s->primary = (SelRef){ SEL_NONE, -1 };
        e->label_buf_ready = false;
    }
}

static bool sel_valid(const Editor* e, SelRef ref) {
    switch (ref.kind) {
        case SEL_WALL:
            return ref.index >= 0 && ref.index < e->level.wall_count;
        case SEL_DOOR:
            return ref.index >= 0 && ref.index < e->level.door_count &&
                   level_wall_by_id_const(&e->level, e->level.doors[ref.index].wall) != NULL;
        case SEL_LABEL:
            return ref.index >= 0 && ref.index < e->level.label_count;
        case SEL_STAIRS:
            return ref.index >= 0 && ref.index < e->level.stairs_count;
        case SEL_STAIRWELL: {
            const Stairwell* sw = stairwell_by_ref_const(e, ref.index);
            return sw != NULL && stairwell_visible_on(sw, e->floor_index);
        }
        case SEL_NONE:
        default:
            return false;
    }
}

static void sel_prune(Editor* e) {
    Selection* s = &e->selection;
    bool changed = false;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        bool* bits = sel_pool(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            if (!sel_valid(e, (SelRef){ kind, i })) {
                bits[i] = false;
                changed = true;
            }
        }
    }
    if (sel_count(s) == 0) {
        if (s->primary.kind != SEL_NONE || s->primary.index != -1) {
            s->primary = (SelRef){ SEL_NONE, -1 };
            changed = true;
        }
    } else if (!sel_valid(e, s->primary) || !sel_has(s, s->primary.kind, s->primary.index)) {
        sel_promote(e);
        return;
    }
    if (changed) e->label_buf_ready = false;
}

static bool sel_single(const Selection* s, SelRef* out) {
    if (sel_count(s) != 1) return false;
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        const bool* bits = sel_pool_const(s, kind);
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!bits[i]) continue;
            if (out) *out = (SelRef){ kind, i };
            return true;
        }
    }
    return false;
}

static void sel_set_primary(Editor* e, SelKind kind, int index) {
    if (!sel_has(&e->selection, kind, index)) return;
    if (e->selection.primary.kind == kind && e->selection.primary.index == index) return;
    e->selection.primary = (SelRef){ kind, index };
    e->label_buf_ready = false;
}

static bool sel_add(Editor* e, SelKind kind, int index) {
    bool* bits = sel_pool(&e->selection, kind);
    if (!bits || index < 0 || index >= sel_cap(kind) || bits[index]) return false;
    bits[index] = true;
    if (!sel_has(&e->selection, e->selection.primary.kind, e->selection.primary.index)) {
        e->selection.primary = (SelRef){ kind, index };
    }
    e->label_buf_ready = false;
    return true;
}

static bool sel_remove(Editor* e, SelKind kind, int index) {
    bool* bits = sel_pool(&e->selection, kind);
    if (!bits || index < 0 || index >= sel_cap(kind) || !bits[index]) return false;
    bits[index] = false;
    e->label_buf_ready = false;
    if (e->selection.primary.kind == kind && e->selection.primary.index == index) {
        sel_promote(e);
    }
    return true;
}

static void sel_only(Editor* e, SelKind kind, int index) {
    sel_clear(e);
    bool* bits = sel_pool(&e->selection, kind);
    if (!bits || index < 0 || index >= sel_cap(kind)) return;
    bits[index] = true;
    e->selection.primary = (SelRef){ kind, index };
}

/* Ctrl+A and Edit > Select All take every object on the active floor as a
   whole. Locked objects stay selectable so they can be unlocked again. */
static void select_all(Editor* e) {
    sel_clear(e);
    span_clear(e);
    for (int i = 0; i < e->level.wall_count; i++) sel_add(e, SEL_WALL, i);
    for (int i = 0; i < e->level.door_count; i++) sel_add(e, SEL_DOOR, i);
    for (int i = 0; i < e->level.label_count; i++) sel_add(e, SEL_LABEL, i);
    for (int i = 0; i < e->level.stairs_count; i++) sel_add(e, SEL_STAIRS, i);
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            if (stairwell_visible_on(&lv->stairwells[i], e->floor_index)) {
                sel_add(e, SEL_STAIRWELL, sw_ref(f, i));
            }
        }
    }
    int n = sel_count(&e->selection);
    if (n == 0) set_status(e, false, "Nothing to select");
    else set_status(e, false, "%d object%s selected", n, n == 1 ? "" : "s");
}

static bool target_selected(const Editor* e, const Target* target) {
    if (target->kind == SEL_WALL) {
        if (target->wall_count <= 0) return false;
        for (int i = 0; i < target->wall_count; i++) {
            if (!sel_has(&e->selection, SEL_WALL, target->walls[i])) return false;
        }
        return true;
    }
    if (target->kind == SEL_NONE) return false;
    return sel_has(&e->selection, target->kind, target->index);
}

static void target_add(Editor* e, const Target* target) {
    if (target->kind == SEL_WALL) {
        for (int i = 0; i < target->wall_count; i++) {
            sel_add(e, SEL_WALL, target->walls[i]);
        }
        return;
    }
    sel_add(e, target->kind, target->index);
}

static void target_remove(Editor* e, const Target* target) {
    if (target->kind == SEL_WALL) {
        for (int i = 0; i < target->wall_count; i++) {
            sel_remove(e, SEL_WALL, target->walls[i]);
        }
        return;
    }
    sel_remove(e, target->kind, target->index);
}

static void target_toggle(Editor* e, const Target* target) {
    if (target_selected(e, target)) target_remove(e, target);
    else target_add(e, target);
}

static void target_only(Editor* e, const Target* target) {
    sel_clear(e);
    target_add(e, target);
}

/* A press that never moved is a click: narrow a multi-selection to the object
   under the pointer, while a real drag keeps the group it started on. */
static void collapse_click(Editor* e) {
    Gesture* g = &e->gesture;
    if (g->moved || !g->collapse_on_release || g->collapse.kind == SEL_NONE) {
        return;
    }
    target_only(e, &g->collapse);
    if (g->collapse.index >= 0) {
        sel_set_primary(e, g->collapse.kind, g->collapse.index);
    }
    int n = sel_count(&e->selection);
    if (n == 1) set_status(e, false, "One object selected");
    else set_status(e, false, "%d objects selected", n);
}

static void target_from_hit(const Editor* e, Hit hit, Target* out) {
    memset(out, 0, sizeof *out);
    out->index = -1;
    switch (hit.kind) {
        case HIT_WALL:
            out->kind = SEL_WALL;
            out->index = hit.index;
            out->walls[0] = hit.index;
            out->wall_count = 1;
            break;
        case HIT_SHAPE_INTERIOR: {
            out->kind = SEL_WALL;
            if (hit.index < 0 || hit.index >= e->level.shape_count) break;
            out->wall_count = level_shape_wall_indices(
                &e->level, e->level.shapes[hit.index].id, out->walls,
                LEVEL_MAX_WALLS);
            if (out->wall_count > 0) out->index = out->walls[0];
            else out->wall_count = 0;
            break;
        }
        case HIT_DOOR: out->kind = SEL_DOOR; out->index = hit.index; break;
        case HIT_LABEL: out->kind = SEL_LABEL; out->index = hit.index; break;
        case HIT_STAIRS: out->kind = SEL_STAIRS; out->index = hit.index; break;
        case HIT_STAIRWELL: out->kind = SEL_STAIRWELL; out->index = hit.index; break;
        case HIT_NONE:
        default: out->kind = SEL_NONE; break;
    }
}

/* The whole shape selected means a rigid move; any other wall set reshapes. */
static bool selection_walls_whole_shape(const Editor* e) {
    const Selection* s = &e->selection;
    int selected = sel_count_kind(s, SEL_WALL);
    if (selected <= 0 || sel_count(s) != selected) return false;
    ShapeId shape = 0;
    int total = 0;
    for (int i = 0; i < e->level.wall_count; i++) {
        if (!s->walls[i]) continue;
        if (shape == 0) shape = e->level.walls[i].shape;
        else if (e->level.walls[i].shape != shape) return false;
    }
    if (shape == 0) return false;
    for (int i = 0; i < e->level.wall_count; i++) {
        if (e->level.walls[i].shape == shape) total++;
    }
    return total == selected;
}

static void switch_tool(Editor* e, Tool tool) {
    if (e->tool == tool) return;
    cancel_stair_draft(e);
    if (gesture_is_drag(e) && e->gesture.kind != GESTURE_MARQUEE) {
        restore_committed_floors(e);
        sel_prune(e);
    }
    if (e->gesture.kind == GESTURE_CHAIN) discard_empty_chain_shape(e);
    cancel_gesture(e);
    span_clear(e);
    e->tool = tool;
    if (tool == TOOL_STAIRS && e->stair_from_floor < 0) {
        e->stair_from_floor = e->floor_index;
        e->stair_to_floor = e->floor_index + 1;
        if (e->stair_to_floor > e->floor_count - 1) {
            e->stair_to_floor = e->floor_count - 1;
        }
        if (e->stair_to_floor <= e->stair_from_floor) {
            e->stair_from_floor = e->stair_to_floor > 0
                                      ? e->stair_to_floor - 1
                                      : 0;
        }
    }
    set_status(e, false, "%s tool", TOOL_NAMES[tool]);
}

/* Q toggles the lock that keeps the active drawing tool after an action
   instead of handing back to Select. Typing Q into a label field is not a
   lock. The toggle lives on the Editor so it survives between actions. */
static bool q_lock_held(const Editor* e) {
    return e->tool_locked;
}

static void q_lock_toggle(Editor* e) {
    ImGuiIO* io = igGetIO();
    if (io->WantTextInput) return;
    e->tool_locked = !e->tool_locked;
    set_status(e, false, e->tool_locked ? "Tool locked" : "Tool lock off");
}

/* Called once a drawing action has committed and its gesture is cancelled. It
   assigns the tool directly, like a switch, but keeps the action's message in
   the status strip. */
static void auto_select_after_action(Editor* e) {
    if (q_lock_held(e)) return;
    e->tool = TOOL_SELECT;
}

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
    if (z < prev_z) {
        stair_transition_message(message, sizeof message, whole + 1, whole);
    } else {
        stair_transition_message(message, sizeof message, whole - 1, whole);
    }
    e->player_announced_floor = whole;
    set_status(e, false, "%s", message);
}

/* Union bounds of every loaded floor, or a small default when the set is
   empty. */
static Rect floor_set_bounds(const Editor* e) {
    Rect b = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    bool has = false;
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        Rect r = level_bounds(lv);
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
    if (!has) {
        b.min = v2(-200.0f, -200.0f);
        b.max = v2(200.0f, 200.0f);
    }
    float pad = 12.0f;
    b.min.x -= pad;
    b.min.y -= pad;
    b.max.x += pad;
    b.max.y += pad;
    return b;
}

static void init_view3d_camera(Editor* e) {
    Vec2 target = e->camera.center;
    float z = current_view_z(e);
    if (e->play_mode && e->player_floor >= 0) {
        const Level* owner = level_for_floor_const(e, e->player_floor);
        if (owner && owner->player_present) {
            target = owner->player_pos;
            z = e->player_z;
        }
    }
    e->cam3d.target = v3(target.x, target.y, z);
    e->cam3d.initialized = true;
    float h = e->canvas.max.y - e->canvas.min.y;
    if (h < 20.0f) h = e->display_h > 120.0f ? e->display_h - 100.0f : 800.0f;
    float fov = e->cam3d.fov_y > 0.1f ? e->cam3d.fov_y : VIEW3D_DEFAULT_FOV;
    float focal = (h * 0.5f) / tanf(fov * 0.5f);
    float zoom = e->camera.zoom > 0.001f ? e->camera.zoom : 1.0f;
    e->cam3d.distance = clampf(focal / zoom, 90.0f, 1400.0f);
}

static void fit_camera_3d(Editor* e) {
    e->follow_player = false;
    Rect b = floor_set_bounds(e);
    float z_min = 0.0f;
    float z_max = e->floor_count > 1 ? (float)(e->floor_count - 1) : 0.0f;
    float cw = e->canvas.max.x - e->canvas.min.x;
    float ch = e->canvas.max.y - e->canvas.min.y;
    if (cw < 20.0f) cw = e->display_w > 240.0f ? e->display_w - 200.0f : 1280.0f;
    if (ch < 20.0f) ch = e->display_h > 120.0f ? e->display_h - 100.0f : 800.0f;
    view3d_fit_bounds(&e->cam3d, b, z_min, z_max, cw, ch);
    e->cam3d.initialized = true;
}

static void recenter_camera_3d(Editor* e) {
    if (e->player_floor < 0) {
        set_status(e, true, "No player to center on");
        return;
    }
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) {
        set_status(e, true, "No player to center on");
        return;
    }
    e->cam3d.target = v3(owner->player_pos.x, owner->player_pos.y,
                         e->player_z);
    e->cam3d.initialized = true;
    e->follow_player = true;
    set_status(e, false, "3D camera centered on the player");
}

/* Advances every white door's swing toward open when the player is on its
   floor and close to its centre. */
static void update_doors(Editor* e, float dt) {
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.05f) dt = 0.05f;
    float k = 1.0f - expf(-12.0f * dt);
    const Level* owner =
        e->player_floor >= 0 ? level_for_floor_const(e, e->player_floor) : NULL;
    Vec2 player_pos = (owner && owner->player_present)
                          ? owner->player_pos
                          : v2(0.0f, 0.0f);
    for (int f = 0; f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        for (int d = 0; d < LEVEL_MAX_DOORS; d++) {
            float want = 0.0f;
            if (e->play_mode && owner && owner->player_present && lv &&
                d < lv->door_count && !lv->doors[d].hidden &&
                fabsf(e->player_z - (float)f) <= 0.45f) {
                Vec2 c = level_door_center(lv, &lv->doors[d]);
                if (v2_dist(c, player_pos) <= 18.0f) want = 1.0f;
            }
            e->door_open[f][d] += (want - e->door_open[f][d]) * k;
        }
    }
}

static void set_view_3d(Editor* e, bool on) {
    if (!on && !e->view_3d) return;
    if (on && e->view_3d && e->cam3d.initialized) return;
    cancel_transient(e);
    cancel_gesture(e);
    e->view3d_orbit_active = false;
    e->view3d_pan_active = false;
    e->view3d_pan_vertical = false;
    e->view3d_dragged = false;
    e->hover3d_valid = false;
    e->preview_count = 0;
    e->view_3d = on;
    if (on) {
        if (!e->cam3d.initialized) init_view3d_camera(e);
        set_status(e, false,
                   "3D view (drag: orbit, middle-drag: pan, wheel: zoom, V: 2D)");
    } else {
        set_status(e, false, "2D view");
    }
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
    if (on) cancel_stair_draft(e);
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
} RouteEdgeKind;

/* Shortest path over the flat-floor NavGrids plus the 3D stairwell graph.
   Outputs raw 3D points with stairwell references and pin flags. */
static bool plan_unified_route_3d_raw(Editor* e, RouteEndpoint3D start,
                                     RouteEndpoint3D goal, Vec3* raw_pts,
                                     int* raw_sw, bool* raw_pinned,
                                     int* out_count) {
    enum { GRAPH_MAX_NODES = 2 + 2 * (FLOOR_MAX * LEVEL_MAX_STAIRWELLS) };
    RouteStair stairs[FLOOR_MAX * LEVEL_MAX_STAIRWELLS];
    int stair_count = 0;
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

    int start_si = -1;
    int goal_si = -1;
    for (int i = 0; i < stair_count; i++) {
        if (stairs[i].ref == start.sw_ref) start_si = i;
        if (stairs[i].ref == goal.sw_ref) goal_si = i;
    }

    int node_count = 2 + 2 * stair_count;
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

        if (u >= 2) {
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
            if (u >= 2) {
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
            if (v >= 2) {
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
    if (e->view_3d) {
        e->cam3d.target = ep.pos;
        e->cam3d.initialized = true;
    }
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
    if (e->view_3d) {
        if (e->hover3d_valid) {
            has_hover = true;
            hover = e->hover3d_ep.pos;
            hover_key = e->hover3d_ep.nav_cell >= 0 ? e->hover3d_ep.nav_cell
                                                    : -4;
        }
    } else if (e->cursor_valid) {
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

static Rect label_world_rect(const Editor* e, const Label* label) {
    ImVec2 sz = ImFont_CalcTextSizeA(igGetFont(), label->size * e->camera.zoom,
                                     FLT_MAX, 0.0f, label->text);
    float z = e->camera.zoom > 0.0001f ? e->camera.zoom : 1.0f;
    return (Rect){
        label->pos,
        v2(label->pos.x + sz.x / z, label->pos.y + sz.y / z),
    };
}

static Hit hit_test(const Editor* e, Vec2 world) {
    Hit hit = { HIT_NONE, -1 };
    float tol = HIT_TOL_PX / e->camera.zoom;

    for (int i = e->level.door_count - 1; i >= 0; i--) {
        if (e->level.doors[i].hidden) continue;
        Vec2 a, b;
        level_door_span(&e->level, &e->level.doors[i], &a, &b);
        float d = point_segment_dist(world, a, b);
        if (d <= tol + DOOR_THICKNESS * 0.5f) {
            hit.kind = HIT_DOOR;
            hit.index = i;
            return hit;
        }
    }
    for (int i = e->level.label_count - 1; i >= 0; i--) {
        if (rect_contains(label_world_rect(e, &e->level.labels[i]), world)) {
            hit.kind = HIT_LABEL;
            hit.index = i;
            return hit;
        }
    }
    /* Check 3D stairwells visible on the active floor: any flight or landing
       rect inflated by the hit tolerance is grabbable. */
    for (int f = e->floor_count - 1; f >= 0; f--) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = lv->stairwell_count - 1; i >= 0; i--) {
            const Stairwell* sw = &lv->stairwells[i];
            if (!stairwell_visible_on(sw, e->floor_index)) continue;
            for (int k = 0; k < sw->flight_count; k++) {
                Rect r = sw->flights[k].rect;
                r.min.x -= tol; r.min.y -= tol;
                r.max.x += tol; r.max.y += tol;
                if (rect_contains(r, world)) {
                    hit.kind = HIT_STAIRWELL;
                    hit.index = sw_ref(f, i);
                    return hit;
                }
            }
            for (int k = 0; k < sw->landing_count; k++) {
                Rect r = sw->landings[k].rect;
                r.min.x -= tol; r.min.y -= tol;
                r.max.x += tol; r.max.y += tol;
                if (rect_contains(r, world)) {
                    hit.kind = HIT_STAIRWELL;
                    hit.index = sw_ref(f, i);
                    return hit;
                }
            }
        }
    }
    /* A small stair inside a big room loses to the room's interior hit unless
       its box is grabbable from just outside, so the box is inflated by the
       hit tolerance before the containment test. */
    float stair_pad = tol;
    for (int i = e->level.stairs_count - 1; i >= 0; i--) {
        Rect r = level_stairs_rect(&e->level.stairs[i]);
        r.min.x -= stair_pad; r.min.y -= stair_pad;
        r.max.x += stair_pad; r.max.y += stair_pad;
        if (rect_contains(r, world)) {
            hit.kind = HIT_STAIRS;
            hit.index = i;
            return hit;
        }
    }
    for (int i = e->level.wall_count - 1; i >= 0; i--) {
        const Wall* w = &e->level.walls[i];
        if (point_segment_dist(world, w->a, w->b) <= tol) {
            hit.kind = HIT_WALL;
            hit.index = i;
            return hit;
        }
    }
    int shape = level_shape_at(&e->level, world);
    if (shape >= 0) {
        hit.kind = HIT_SHAPE_INTERIOR;
        hit.index = shape;
    }
    return hit;
}

/* Every stairwell visible on the active floor whose box contains the point,
   in the same order hit_test prefers (higher owner floor, newer record first).
   Used to cycle through stacked stairwells that share one 2D footprint. */
static int stairwell_refs_at(const Editor* e, Vec2 world, float tol, int* refs,
                             int max) {
    int n = 0;
    for (int f = e->floor_count - 1; f >= 0; f--) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = lv->stairwell_count - 1; i >= 0 && n < max; i--) {
            const Stairwell* sw = &lv->stairwells[i];
            if (!stairwell_visible_on(sw, e->floor_index)) continue;
            bool hit = false;
            for (int k = 0; k < sw->flight_count && !hit; k++) {
                Rect r = sw->flights[k].rect;
                r.min.x -= tol; r.min.y -= tol;
                r.max.x += tol; r.max.y += tol;
                if (rect_contains(r, world)) hit = true;
            }
            for (int k = 0; k < sw->landing_count && !hit; k++) {
                Rect r = sw->landings[k].rect;
                r.min.x -= tol; r.min.y -= tol;
                r.max.x += tol; r.max.y += tol;
                if (rect_contains(r, world)) hit = true;
            }
            if (hit) refs[n++] = sw_ref(f, i);
        }
    }
    return n;
}

/* Removes the selected doors, labels, stairs, and stairwells. Walls go only when
   asked, because a marked section owns the wall otherwise. */
static void delete_selected_objects(Editor* e, bool with_walls, int* doors,
                                    int* objects) {
    Selection* s = &e->selection;
    bool wall_delete[LEVEL_MAX_WALLS] = { false };
    if (with_walls) {
        for (int i = 0; i < e->level.wall_count; i++) {
            if (s->walls[i]) wall_delete[i] = true;
        }
    }
    *doors = 0;
    *objects = 0;
    for (int i = e->level.door_count - 1; i >= 0; i--) {
        int wall = level_find_wall_index(&e->level, e->level.doors[i].wall);
        bool hosted = wall >= 0 && wall_delete[wall];
        if ((s->doors[i] || hosted) && level_delete_door(&e->level, i)) {
            (*doors)++;
        }
    }
    for (int i = e->level.label_count - 1; i >= 0; i--) {
        if (s->labels[i] && level_delete_label(&e->level, i)) (*objects)++;
    }
    for (int i = e->level.stairs_count - 1; i >= 0; i--) {
        if (s->stairs[i] && level_delete_stairs(&e->level, i)) (*objects)++;
    }
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        Level* lv = level_for_floor(e, f);
        if (!lv) continue;
        bool deleted_here = false;
        for (int i = lv->stairwell_count - 1; i >= 0; i--) {
            if (!s->stairwells[sw_ref(f, i)]) continue;
            Stairwell doomed = lv->stairwells[i];
            if (level_delete_stairwell(lv, i)) {
                invalidate_stairwell_range(e, doomed.low_floor,
                                           doomed.high_floor);
                (*objects)++;
                deleted_here = true;
            }
        }
        if (deleted_here && f != e->floor_index) {
            commit_floor(e, f, NULL);
        }
    }
    for (int i = e->level.wall_count - 1; i >= 0; i--) {
        if (wall_delete[i] && level_delete_wall(&e->level, i)) (*objects)++;
    }
}

/* Cuts every marked section in one history step. Sections on one wall run from
   the far end back: each cut keeps the near piece on the same wall id, so the
   next section's original parameters still map by dividing by the new end. */
static int cut_spans(Editor* e, int* dropped_doors, int* failed) {
    int cuts = 0;
    bool used[LEVEL_MAX_WALLS] = { false };
    *dropped_doors = 0;
    *failed = 0;
    for (int i = 0; i < e->span_count; i++) {
        if (used[i]) continue;
        WallId wall = e->spans[i].wall;
        int wall_index = level_find_wall_index(&e->level, wall);
        if (wall_index >= 0 && (e->level.walls[wall_index].locked ||
                                wall_has_locked_door(e, wall_index))) {
            continue;
        }
        float iv[2 * LEVEL_MAX_WALLS];
        int n = 0;
        for (int k = i; k < e->span_count; k++) {
            if (e->spans[k].wall != wall) continue;
            used[k] = true;
            iv[2 * n] = e->spans[k].t0;
            iv[2 * n + 1] = e->spans[k].t1;
            n++;
        }
        for (int k = 1; k < n; k++) {
            float k0 = iv[2 * k];
            float k1 = iv[2 * k + 1];
            int j = k - 1;
            while (j >= 0 && iv[2 * j] > k0) {
                iv[2 * j + 2] = iv[2 * j];
                iv[2 * j + 3] = iv[2 * j + 1];
                j--;
            }
            iv[2 * j + 2] = k0;
            iv[2 * j + 3] = k1;
        }
        float hi = 1.0f;
        for (int k = n - 1; k >= 0; k--) {
            int index = level_find_wall_index(&e->level, wall);
            if (index < 0) break;
            int dropped = 0;
            if (!level_cut_wall_span(&e->level, index, iv[2 * k] / hi,
                                     iv[2 * k + 1] / hi, &dropped)) {
                (*failed)++;
                continue;
            }
            *dropped_doors += dropped;
            cuts++;
            hi = iv[2 * k];
        }
    }
    return cuts;
}

/* Delete acts on both selections. It cuts every marked section and removes the
   selected doors, labels, and stairs, all in one history step. Whole selected
   walls go only when no section is marked, because a section owns its wall. */
static void delete_selection(Editor* e) {
    sel_prune(e);
    if (selection_has_locked(e)) {
        set_status(e, true, "Selection contains locked objects");
        return;
    }
    span_prune(e);
    bool have_objects = sel_count(&e->selection) > 0;
    bool have_sections = e->span_count > 0;
    if (!have_objects && !have_sections) return;
    bool active_touched = have_sections ||
                          selection_touches_active_floor(e);

    int doors = 0;
    int objects = 0;
    if (have_objects) {
        delete_selected_objects(e, !have_sections, &doors, &objects);
    }

    int cuts = 0;
    int failed = 0;
    if (have_sections) {
        int cut_doors = 0;
        cuts = cut_spans(e, &cut_doors, &failed);
        doors += cut_doors;
    }

    if (cuts == 0 && have_sections) {
        /* Keep the marks so Delete can be tried again, and still record the
           objects that did go. No cut changes the level when it fails. */
        if (doors + objects > 0) {
            int deleted = doors + objects;
            char msg[96];
            snprintf(msg, sizeof msg, "Deleted %d object%s; sections not cut",
                     deleted, deleted == 1 ? "" : "s");
            if (active_touched) commit(e, msg);
            else set_status(e, false, "%s", msg);
        }
        sel_clear(e);
        cancel_gesture(e);
        set_status(e, true, "Could not cut the marked sections");
        return;
    }
    span_clear(e);
    sel_clear(e);
    cancel_gesture(e);
    char message[192];
    if (cuts > 0) {
        snprintf(message, sizeof message,
                 "Cut %d section%s and removed %d door%s", cuts,
                 cuts == 1 ? "" : "s", doors, doors == 1 ? "" : "s");
        size_t n = strlen(message);
        if (objects > 0) {
            snprintf(message + n, sizeof message - n,
                     ", deleted %d object%s", objects,
                     objects == 1 ? "" : "s");
            n = strlen(message);
        }
        if (failed > 0) {
            snprintf(message + n, sizeof message - n,
                     "; %d could not be cut", failed);
        }
        if (active_touched) commit(e, message);
        else set_status(e, false, "%s", message);
        return;
    }
    if (doors + objects > 0) {
        int deleted = doors + objects;
        snprintf(message, sizeof message, "Deleted %d object%s", deleted,
                 deleted == 1 ? "" : "s");
        if (active_touched) commit(e, message);
        else set_status(e, false, "%s", message);
        return;
    }
    set_status(e, true, "Could not delete the selection");
}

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
    cancel_stair_draft(e);
    e->floor_count = 1;
    e->floor_index = 0;
    e->floor_loaded[0] = true;
    e->player_floor = -1;
    e->marquee_mode = MARQUEE_FULL;
    for (int i = 0; i < FLOOR_MAX; i++) e->view3d_floor_hidden[i] = false;
    e->cam3d.initialized = false;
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
    cancel_stair_draft(e);
    e->floor_loaded[0] = true;
    e->player_floor = e->level.player_present ? 0 : -1;
    e->marquee_mode = MARQUEE_FULL;
    for (int i = 0; i < FLOOR_MAX; i++) e->view3d_floor_hidden[i] = false;
    e->cam3d.initialized = false;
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
    snprintf(label, sizeof label, "%d  %s", (int)tool + 1, TOOL_NAMES[tool]);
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

static void draw_dashed_line(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col,
                             float thickness, float dash, float gap) {
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float len = sqrtf(dx * dx + dy * dy);
    if (len <= 0.001f) return;
    float ux = dx / len;
    float uy = dy / len;
    float at = 0.0f;
    int guard = 0;
    while (at < len && guard++ < 4096) {
        float end = at + dash;
        if (end > len) end = len;
        ImVec2 p0 = { a.x + ux * at, a.y + uy * at };
        ImVec2 p1 = { a.x + ux * end, a.y + uy * end };
        ImDrawList_AddLineEx(dl, p0, p1, col, thickness, 0);
        at += dash + gap;
    }
}

static void draw_grid(Editor* e) {
    if (!e->show_grid) return;
    ImDrawList* dl = igGetWindowDrawList();
    Vec2 w0 = screen_to_world(e, (ImVec2){ e->canvas.min.x, e->canvas.min.y });
    Vec2 w1 = screen_to_world(e, (ImVec2){ e->canvas.max.x, e->canvas.max.y });
    float minx = w0.x < w1.x ? w0.x : w1.x;
    float maxx = w0.x > w1.x ? w0.x : w1.x;
    float miny = w0.y < w1.y ? w0.y : w1.y;
    float maxy = w0.y > w1.y ? w0.y : w1.y;
    /* The drawn lattice is a multiple of the snap lattice, so every line is a
       position an object can land on. It gets coarser only when the fine lines
       would smear together at this zoom. */
    float step = e->grid_size > 0.0f ? e->grid_size : 32.0f;
    while (step * e->camera.zoom < 4.0f) step *= 4.0f;
    int i0 = (int)floorf(minx / step);
    int i1 = (int)ceilf(maxx / step);
    int j0 = (int)floorf(miny / step);
    int j1 = (int)ceilf(maxy / step);
    if (i1 - i0 > 2000 || j1 - j0 > 2000) return;
    unsigned alpha = (unsigned)(clampf(e->grid_alpha, 0.0f, 1.0f) * 255.0f +
                                0.5f);
    if (alpha == 0) return;
    unsigned rgb =
        ((unsigned)(clampf(e->grid_color[0], 0.0f, 1.0f) * 255.0f + 0.5f)
         << 16) |
        ((unsigned)(clampf(e->grid_color[1], 0.0f, 1.0f) * 255.0f + 0.5f)
         << 8) |
        (unsigned)(clampf(e->grid_color[2], 0.0f, 1.0f) * 255.0f + 0.5f);
    ImU32 col = col32a(rgb, alpha);
    for (int i = i0; i <= i1; i++) {
        float x = i * step;
        ImVec2 a = world_to_screen(e, v2(x, miny));
        ImDrawList_AddLineVEx(dl, a.x, e->canvas.min.y, e->canvas.max.y, col,
                              1.0f, 0);
    }
    for (int j = j0; j <= j1; j++) {
        float y = j * step;
        ImVec2 a = world_to_screen(e, v2(minx, y));
        ImDrawList_AddLineHEx(dl, e->canvas.min.x, e->canvas.max.x, a.y, col,
                              1.0f, 0);
    }
}

/* Tread lines across a stair box, faint at the start of the fade and
   brighter at the far end. bottom says the fade starts at the min end of the
   run; the Flip setting moves it to the max end. */
#define STAIR_TREAD_PX 3.0f

static float stair_fade_curve(StairFade fade, float frac) {
    frac = clampf(frac, 0.0f, 1.0f);
    switch (fade) {
        case STAIR_FADE_EASE_IN: return frac * frac;
        case STAIR_FADE_EASE_OUT: return 1.0f - (1.0f - frac) * (1.0f - frac);
        case STAIR_FADE_SMOOTH: return frac * frac * (3.0f - 2.0f * frac);
        case STAIR_FADE_LINEAR:
        default: return frac;
    }
}

static void stair_treads(const Editor* e, ImDrawList* dl, Rect r, StairsDir dir,
                         int steps, bool bottom, StairFade fade, float min_alpha,
                         float max_alpha, unsigned rgb) {
    ImVec2 a = world_to_screen(e, r.min);
    ImVec2 b = world_to_screen(e, r.max);
    bool horizontal = dir == STAIRS_H;
    float run = horizontal ? r.max.x - r.min.x : r.max.y - r.min.y;
    float spacing = steps > 0 ? run / (float)steps : run;
    for (int k = 0; k <= steps; k++) {
        float offset = (float)k * spacing;
        float frac = run > 0.0001f ? offset / run : 1.0f;
        if (!bottom) frac = 1.0f - frac;
        float alpha = min_alpha + (max_alpha - min_alpha) *
                                      stair_fade_curve(fade, frac);
        alpha = clampf(alpha, 0.0f, 1.0f);
        ImU32 tread = col32a(rgb, (unsigned)(alpha * 255.0f));
        if (horizontal) {
            ImVec2 p = world_to_screen(e, v2(r.min.x + offset, r.min.y));
            ImDrawList_AddLineVEx(dl, p.x, a.y, b.y, tread, STAIR_TREAD_PX, 0);
        } else {
            ImVec2 p = world_to_screen(e, v2(r.min.x, r.min.y + offset));
            ImDrawList_AddLineHEx(dl, a.x, b.x, p.y, tread, STAIR_TREAD_PX, 0);
        }
    }
}

static void draw_stairs_level(const Editor* e, const Level* level,
                              float alpha_scale) {
    ImDrawList* dl = igGetWindowDrawList();
    for (int i = 0; i < level->stairs_count; i++) {
        const Stairs* s = &level->stairs[i];
        stair_treads(e, dl, level_stairs_rect(s), s->dir, s->steps, s->bottom,
                     s->fade, s->min_alpha * alpha_scale,
                     s->max_alpha * alpha_scale, STAIR_COL);
    }
}

static EDITOR_UNUSED void draw_stairs(const Editor* e) {
    draw_stairs_level(e, &e->level, 1.0f);
}

static void stairwell_flight_style(StairClimbDir dir, StairsDir* out_dir,
                                   bool* out_bottom) {
    switch (dir) {
        case STAIR_CLIMB_NORTH:
            *out_dir = STAIRS_V;
            *out_bottom = false;
            break;
        case STAIR_CLIMB_SOUTH:
            *out_dir = STAIRS_V;
            *out_bottom = true;
            break;
        case STAIR_CLIMB_EAST:
            *out_dir = STAIRS_H;
            *out_bottom = true;
            break;
        case STAIR_CLIMB_WEST:
        default:
            *out_dir = STAIRS_H;
            *out_bottom = false;
            break;
    }
}

static void draw_dir_chevron(ImDrawList* dl, const Editor* e, Vec2 center,
                             Vec2 dir, ImU32 col, float size) {
    ImVec2 c = world_to_screen(e, center);
    float len = v2_len(dir);
    if (len < 0.0001f) return;
    dir = v2_scale(dir, 1.0f / len);
    ImVec2 d = { dir.x, dir.y };
    ImVec2 back = { c.x - d.x * size, c.y - d.y * size };
    ImVec2 side = { -d.y * size * 0.62f, d.x * size * 0.62f };
    ImVec2 tip = { c.x + d.x * size, c.y + d.y * size };
    ImDrawList_AddLineEx(dl, tip, (ImVec2){ back.x + side.x, back.y + side.y },
                         col, 1.8f, 0);
    ImDrawList_AddLineEx(dl, tip, (ImVec2){ back.x - side.x, back.y - side.y },
                         col, 1.8f, 0);
}

/* Draw one procedural 3D stairwell: treads per flight, crisp side rails, and
   (in edit or play-debug) climb chevrons, landing borders, elevation labels,
   and the floor-pair badge. A selected stairwell gets an accent outline and
   corner handles on every resizable component. */
static void draw_stairwell(const Editor* e, const Stairwell* sw,
                           float alpha_scale, bool selected,
                           bool show_guides) {
    if (!sw || sw->flight_count <= 0) return;
    ImDrawList* dl = igGetWindowDrawList();
    float a = clampf(alpha_scale, 0.0f, 1.0f);
    if (a <= 0.0f) return;
    unsigned rail_alpha = (unsigned)((selected ? 235.0f : 170.0f) * a);
    ImU32 rail_col = col32a(selected ? ACCENT_COL : STAIR_COL, rail_alpha);
    float rail_px = selected ? 2.4f : 1.6f;

    for (int k = 0; k < sw->flight_count; k++) {
        const StairwellFlight* fl = &sw->flights[k];
        StairsDir dir;
        bool bottom;
        stairwell_flight_style(fl->dir, &dir, &bottom);
        stair_treads(e, dl, fl->rect, dir, fl->steps, bottom, sw->fade,
                     sw->min_alpha * a, sw->max_alpha * a, STAIR_COL);
        Rect r = fl->rect;
        ImVec2 p0 = world_to_screen(e, r.min);
        ImVec2 p1 = world_to_screen(e, v2(r.max.x, r.min.y));
        ImVec2 p2 = world_to_screen(e, r.max);
        ImVec2 p3 = world_to_screen(e, v2(r.min.x, r.max.y));
        if (stairwell_flight_is_horizontal(fl->dir)) {
            ImDrawList_AddLineEx(dl, p0, p1, rail_col, rail_px, 0);
            ImDrawList_AddLineEx(dl, p3, p2, rail_col, rail_px, 0);
        } else {
            ImDrawList_AddLineEx(dl, p0, p3, rail_col, rail_px, 0);
            ImDrawList_AddLineEx(dl, p1, p2, rail_col, rail_px, 0);
        }
        if (show_guides) {
            Vec2 center = v2((r.min.x + r.max.x) * 0.5f,
                             (r.min.y + r.max.y) * 0.5f);
            draw_dir_chevron(dl, e, center, stairwell_flight_dir_vec(fl->dir),
                             col32a(ACCENT_COL, (unsigned)(190.0f * a)), 6.0f);
        }
        if (selected) {
            ImDrawList_AddRectEx(dl, p0, p2, col32a(ACCENT_COL, 230), 0.0f,
                                 1.8f, 0);
            const float h = 4.0f;
            ImVec2 corners[4] = { p0, p1, p2, p3 };
            for (int i = 0; i < 4; i++) {
                ImDrawList_AddRectFilledEx(
                    dl, (ImVec2){ corners[i].x - h, corners[i].y - h },
                    (ImVec2){ corners[i].x + h, corners[i].y + h },
                    col32(SELECT_COL), 0.0f, 0);
            }
        }
    }

    if (!show_guides && !selected) return;
    float font_size = clampf(10.5f * e->camera.zoom, 9.0f, 16.0f);
    for (int k = 0; k < sw->landing_count; k++) {
        const StairwellLanding* ld = &sw->landings[k];
        ImVec2 p0 = world_to_screen(e, ld->rect.min);
        ImVec2 p2 = world_to_screen(e, ld->rect.max);
        ImU32 edge = col32a(selected ? ACCENT_COL : 0xffb86c,
                            (unsigned)(170.0f * a));
        ImDrawList_AddRectEx(dl, p0, p2, edge, 0.0f, selected ? 2.0f : 1.2f,
                             0);
        char label[16];
        snprintf(label, sizeof label, "%.1fF", ld->z + 1.0f);
        ImVec2 mid = { (p0.x + p2.x) * 0.5f - 8.0f,
                       (p0.y + p2.y) * 0.5f - font_size * 0.5f };
        ImDrawList_AddTextImFontPtrEx(dl, igGetFont(), font_size, mid,
                                      col32a(0xffb86c, (unsigned)(220.0f * a)),
                                      label, NULL, 0.0f, NULL);
        if (selected) {
            const float h = 4.0f;
            ImVec2 corners[4] = {
                p0, (ImVec2){ p2.x, p0.y }, p2, (ImVec2){ p0.x, p2.y }
            };
            for (int i = 0; i < 4; i++) {
                ImDrawList_AddRectFilledEx(
                    dl, (ImVec2){ corners[i].x - h, corners[i].y - h },
                    (ImVec2){ corners[i].x + h, corners[i].y + h },
                    col32(SELECT_COL), 0.0f, 0);
            }
        }
    }
    if (show_guides) {
        Rect b = stairwell_bounds(sw);
        ImVec2 badge = world_to_screen(e, v2(b.min.x, b.min.y));
        char pair[24];
        snprintf(pair, sizeof pair, "%s<->%s", FLOOR_LABELS[sw->low_floor],
                 FLOOR_LABELS[sw->high_floor]);
        ImDrawList_AddTextImFontPtrEx(
            dl, igGetFont(), font_size,
            (ImVec2){ badge.x + 2.0f, badge.y - font_size - 2.0f },
            col32a(STAIR_FLIGHT_LINE_COL, (unsigned)(210.0f * a)), pair, NULL,
            0.0f, NULL);
    }
}

/* Draw every stairwell visible on `floor`. Edit mode draws all of them; play
   mode's cross-fade path passes a per-stairwell alpha instead. */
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

static void draw_door_bar(ImDrawList* dl, const Editor* e, const Wall* wall,
                          Vec2 a, Vec2 b, ImU32 col, float extra) {
    ImVec2 pa = world_to_screen(e, a);
    ImVec2 pb = world_to_screen(e, b);
    float th = DOOR_THICKNESS * e->camera.zoom;
    if (th < 2.0f) th = 2.0f;
    th += extra;
    if (wall_is_vertical(wall)) {
        float x = (pa.x + pb.x) * 0.5f;
        float y0 = pa.y < pb.y ? pa.y : pb.y;
        float y1 = pa.y > pb.y ? pa.y : pb.y;
        ImDrawList_AddRectFilledEx(dl, (ImVec2){ x - th * 0.5f, y0 },
                                   (ImVec2){ x + th * 0.5f, y1 }, col, 0.0f, 0);
    } else {
        float y = (pa.y + pb.y) * 0.5f;
        float x0 = pa.x < pb.x ? pa.x : pb.x;
        float x1 = pa.x > pb.x ? pa.x : pb.x;
        ImDrawList_AddRectFilledEx(dl, (ImVec2){ x0, y - th * 0.5f },
                                   (ImVec2){ x1, y + th * 0.5f }, col, 0.0f, 0);
    }
}

typedef struct {
    float a, b;
} DoorSpan;

static int wall_door_spans(const Level* level, const Wall* wall,
                           DoorSpan* spans) {
    float len = wall_length(wall);
    if (len <= 0.0001f) return 0;
    int n = 0;
    for (int i = 0; i < level->door_count; i++) {
        const Door* d = &level->doors[i];
        if (d->wall != wall->id) continue;
        float half = d->width / (2.0f * len);
        float a = d->t - half;
        float b = d->t + half;
        if (a < 0.0f) a = 0.0f;
        if (b > 1.0f) b = 1.0f;
        if (b > a) {
            spans[n].a = a;
            spans[n].b = b;
            n++;
        }
        if (n >= LEVEL_MAX_DOORS) break;
    }
    for (int i = 1; i < n; i++) {
        DoorSpan key = spans[i];
        int j = i - 1;
        while (j >= 0 && spans[j].a > key.a) {
            spans[j + 1] = spans[j];
            j--;
        }
        spans[j + 1] = key;
    }
    return n;
}

static void draw_wall_segment(const Editor* e, ImDrawList* dl, const Wall* wall,
                              float t0, float t1, ImU32 col, float thickness) {
    if (t1 - t0 <= 0.00001f) return;
    Vec2 a = segment_point(wall->a, wall->b, t0);
    Vec2 b = segment_point(wall->a, wall->b, t1);
    ImDrawList_AddLineEx(dl, world_to_screen(e, a), world_to_screen(e, b), col,
                         thickness, 0);
}

/* Every wall draws at the same faint alpha. A closed shape has no brighter
   or filled state, so history and selection cannot change a line's weight. */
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
        DoorSpan spans[LEVEL_MAX_DOORS];
        int n = wall_door_spans(level, w, spans);
        float cursor = 0.0f;
        for (int k = 0; k < n; k++) {
            if (spans[k].a > cursor) {
                draw_wall_segment(e, dl, w, cursor, spans[k].a, wall_col, wall_px);
            }
            if (spans[k].b > cursor) cursor = spans[k].b;
        }
        if (cursor < 1.0f) {
            draw_wall_segment(e, dl, w, cursor, 1.0f, wall_col, wall_px);
        }
    }
}

static EDITOR_UNUSED void draw_walls(const Editor* e) {
    draw_walls_level(e, &e->level, 1.0f);
}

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

static EDITOR_UNUSED void draw_doors(const Editor* e) {
    draw_doors_level(e, &e->level, 1.0f);
}

/* Every marked section draws over its wall in the accent colour at double the
   wall width, with a square cap at each end. The wall itself is untouched. */
static void draw_spans(const Editor* e) {
    if (e->span_count == 0) return;
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = col32(ACCENT_COL);
    const float h = 4.0f;
    for (int i = 0; i < e->span_count; i++) {
        const Span* span = &e->spans[i];
        const Wall* wall = level_wall_by_id_const(&e->level, span->wall);
        if (!wall) continue;
        float t0 = span->t0;
        float t1 = span->t1;
        if (t0 > t1) {
            float swap = t0;
            t0 = t1;
            t1 = swap;
        }
        if (t1 - t0 <= 0.0f) continue;
        ImVec2 a = world_to_screen(e, segment_point(wall->a, wall->b, t0));
        ImVec2 b = world_to_screen(e, segment_point(wall->a, wall->b, t1));
        ImDrawList_AddLineEx(dl, a, b, col, 4.0f, 0);
        ImDrawList_AddRectFilledEx(dl, (ImVec2){ a.x - h, a.y - h },
                                   (ImVec2){ a.x + h, a.y + h }, col, 0.0f, 0);
        ImDrawList_AddRectFilledEx(dl, (ImVec2){ b.x - h, b.y - h },
                                   (ImVec2){ b.x + h, b.y + h }, col, 0.0f, 0);
    }
}

/* The wall under the pointer and the centre parameter a door would take.
   Snap runs along the wall only, so the ghost stays on the wall line. */
static bool door_hover(const Editor* e, Vec2 world, int* out_wall, float* out_t) {
    float t = 0.0f;
    int wall = level_nearest_wall(&e->level, world,
                                  DOOR_HOVER_PX / e->camera.zoom, &t);
    if (wall < 0) return false;
    if (e->snap) t = snap_wall_t(&e->level.walls[wall], t, e->grid_size);
    if (out_wall) *out_wall = wall;
    if (out_t) *out_t = t;
    return true;
}

/* A white ghost at the current door width, centred on the projected point
   and clamped to the wall so it matches the door a click will place. */
static void draw_door_ghost(const Editor* e) {
    int wall = -1;
    float t = 0.0f;
    if (!door_hover(e, e->cursor_world, &wall, &t)) return;
    const Wall* w = &e->level.walls[wall];
    float len = wall_length(w);
    if (len <= 0.0001f) return;
    float width = fminf(e->door_width, len);
    width = fmaxf(width, fminf(DOOR_MIN_WIDTH, len));
    float half = width / (2.0f * len);
    float centre = clampf(t, half, 1.0f - half);
    Vec2 a = segment_point(w->a, w->b, centre - half);
    Vec2 b = segment_point(w->a, w->b, centre + half);
    draw_door_bar(igGetWindowDrawList(), e, w, a, b,
                  col32a(DOOR_WHITE_COL, 120), 0.0f);
}

static void draw_labels_level(const Editor* e, const Level* level,
                              float alpha_scale) {
    ImDrawList* dl = igGetWindowDrawList();
    unsigned alpha = (unsigned)(255.0f * alpha_scale + 0.5f);
    for (int i = 0; i < level->label_count; i++) {
        const Label* l = &level->labels[i];
        if (!l->text[0]) continue;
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
static void draw_image_onion(const Editor* e) {
    if (e->play_mode || !e->image_onion_on || !e->image_onion_texture ||
        e->image_onion_w <= 0 || e->image_onion_h <= 0) {
        return;
    }
    float alpha = clampf(e->image_onion_alpha, 0.0f, 1.0f);
    if (alpha <= 0.0f) return;
    Rect r = image_onion_visible_rect(e);
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2 p1 = world_to_screen(e, r.min);
    ImVec2 p2 = world_to_screen(e, v2(r.max.x, r.min.y));
    ImVec2 p3 = world_to_screen(e, r.max);
    ImVec2 p4 = world_to_screen(e, v2(r.min.x, r.max.y));
    ImTextureRef tex = { 0 };
    tex._TexID = e->image_onion_texture;
    ImDrawList_AddImageQuadEx(dl, tex, p1, p2, p3, p4,
                              (ImVec2){ 0, 0 }, (ImVec2){ 1, 0 },
                              (ImVec2){ 1, 1 }, (ImVec2){ 0, 1 },
                              col32a(0xffffff,
                                     (unsigned)(alpha * 255.0f + 0.5f)));
    if (e->image_onion_edit) {
        ImU32 outline = col32a(ACCENT_COL, 160);
        ImDrawList_AddRectEx(dl, p1, p3, outline, 0.0f, 2.0f, 0);
        const float h = 4.0f;
        ImVec2 handles[4] = { p1, p2, p3, p4 };
        for (int i = 0; i < 4; i++) {
            ImDrawList_AddRectFilledEx(
                dl, (ImVec2){ handles[i].x - h, handles[i].y - h },
                (ImVec2){ handles[i].x + h, handles[i].y + h },
                col32(ACCENT_COL), 0.0f, 0);
        }
        ImVec2 pivot = world_to_screen(e, image_onion_pivot_point(e));
        ImU32 pivot_col = col32(PIVOT_COL);
        ImDrawList_AddCircleEx(dl, pivot, 5.0f, pivot_col, 0, 1.5f, 0);
        ImDrawList_AddLineEx(dl, (ImVec2){ pivot.x - 9, pivot.y },
                             (ImVec2){ pivot.x + 9, pivot.y }, pivot_col,
                             1.5f, 0);
        ImDrawList_AddLineEx(dl, (ImVec2){ pivot.x, pivot.y - 9 },
                             (ImVec2){ pivot.x, pivot.y + 9 }, pivot_col,
                             1.5f, 0);
        ImDrawList_AddCircleFilled(dl, pivot, 1.5f, pivot_col, 0);
    }
}

/* A faint copy of the checked floor's linework, drawn under the active floor.
   The opacity slider scales every wall, tread, door, and label in the skin. */
static EDITOR_UNUSED void draw_onion_skin(const Editor* e) {
    if (e->play_mode || e->floor_count <= 1 || e->onion_floor < 0 ||
        e->onion_floor >= e->floor_count ||
        !e->floor_loaded[e->onion_floor]) {
        return;
    }
    float alpha = clampf(e->onion_alpha, 0.0f, 1.0f);
    if (alpha <= 0.0f) return;
    const Level* level = e->onion_floor == e->floor_index
                             ? &e->level
                             : &e->floor_levels[e->onion_floor];
    draw_stairs_level(e, level, alpha);
    draw_stairwells_for_floor(e, e->onion_floor, alpha, false);
    draw_walls_level(e, level, alpha);
    draw_doors_level(e, level, alpha);
    draw_labels_level(e, level, alpha);
}

/* Edit-mode nav-cell overlay, toggled with N. Open cells get a 50% cyan
   fill and cyan borders; solid cells stay empty. */
static void draw_nav_cells(Editor* e) {
    if (!e->show_nav_cells || e->play_mode) return;
    ensure_nav(e);
    if (!e->nav_ready) return;
    ImDrawList* dl = igGetWindowDrawList();
    float half = e->nav.cell * 0.5f;
    ImU32 fill = col32a(0x8be9fd, 128);
    ImU32 border = col32a(0x8be9fd, 220);
    for (int i = 0; i < e->nav.cols * e->nav.rows; i++) {
        if (!nav_cell_is_open(&e->nav, i)) continue;
        Vec2 c = nav_cell_center(&e->nav, i);
        ImVec2 a = world_to_screen(e, v2(c.x - half, c.y - half));
        ImVec2 b = world_to_screen(e, v2(c.x + half, c.y + half));
        if (b.x < e->canvas.min.x || a.x > e->canvas.max.x ||
            b.y < e->canvas.min.y || a.y > e->canvas.max.y) {
            continue;
        }
        ImDrawList_AddRectFilledEx(dl, a, b, fill, 0.0f, 0);
        ImDrawList_AddRectEx(dl, a, b, border, 0.0f, 1.0f, 0);
    }
}

static void draw_nav_hover(const Editor* e) {
    if ((!e->play_mode && !e->player_place_pending) || !e->nav_ready ||
        !e->cursor_valid) {
        return;
    }
    int cell = nav_cell_at_world(&e->nav, e->cursor_world);
    if (!nav_cell_valid(&e->nav, cell)) return;
    Vec2 c = nav_cell_center(&e->nav, cell);
    float half = e->nav.cell * 0.5f;
    ImVec2 a = world_to_screen(e, v2(c.x - half, c.y - half));
    ImVec2 b = world_to_screen(e, v2(c.x + half, c.y + half));
    bool open = nav_cell_is_open(&e->nav, cell);
    ImU32 fill = open ? col32a(0x2f8f5a, 30) : col32a(0x8f2f2f, 22);
    ImU32 edge = open ? col32a(0x58d68d, 220) : col32a(0xc06060, 170);
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilledEx(dl, a, b, fill, 0.0f, 0);
    ImDrawList_AddRectEx(dl, a, b, edge, 0.0f, 2.0f, 0);
}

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

static EDITOR_UNUSED void draw_player(const Editor* e) {
    if (!e->player_texture) return;
    const Level* owner =
        e->player_floor >= 0 ? level_for_floor_const(e, e->player_floor) : NULL;
    if (!owner || !owner->player_present) return;
    if (fabsf(e->player_z - (float)e->floor_index) >= 0.99f) return;
    ImDrawList* dl = igGetWindowDrawList();
    Vec2 pos = owner->player_pos;
    float heading = owner->player_heading;
    Vec2 fwd = v2(sinf(heading), -cosf(heading));
    Vec2 right = v2(cosf(heading), sinf(heading));
    /* Keep the arrow the size it has at the maximum zoom. The world footprint
       grows when zooming out; the on-screen marker stays legible. */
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

/* A small Dracula-purple dot marks where the active drawing tool will land
   after object and grid snapping. */
static void draw_snap_indicator(const Editor* e) {
    if (e->play_mode || e->image_onion_edit || !e->cursor_valid) return;
    if (!e->snap && !e->snap_objects) return;
    Vec2 p = e->cursor_world;
    bool show = false;
    const Gesture* g = &e->gesture;
    switch (e->tool) {
        case TOOL_LINE:
            if (g->kind == GESTURE_CHAIN && g->point_count > 0) {
                p = draw_snap_line_point(e, g->pts[g->point_count - 1],
                                         e->cursor_world);
            } else {
                p = draw_snap_point(e, e->cursor_world);
            }
            show = true;
            break;
        case TOOL_RECT:
            if (g->kind == GESTURE_RECT_DRAW) {
                p = g->cur_world;
            } else {
                p = draw_snap_point(e, e->cursor_world);
            }
            show = true;
            break;
        case TOOL_STAIRS:
            if (g->kind == GESTURE_STAIRWELL_DRAW) {
                p = g->cur_world;
            } else {
                p = draw_snap_point(e, e->cursor_world);
            }
            show = true;
            break;
        case TOOL_LABEL:
            p = draw_snap_point(e, e->cursor_world);
            show = true;
            break;
        case TOOL_DOOR: {
            int wall = -1;
            float t = 0.0f;
            if (door_hover(e, e->cursor_world, &wall, &t) && wall >= 0) {
                p = segment_point(e->level.walls[wall].a,
                                  e->level.walls[wall].b, t);
                show = true;
            }
            break;
        }
        case TOOL_SELECT:
            p = draw_snap_point(e, e->cursor_world);
            show = true;
            break;
        default:
            break;
    }
    if (!show) return;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2 screen = world_to_screen(e, p);
    ImDrawList_AddCircleFilled(dl, screen, 3.0f, col32(SNAP_DOT_COL), 0);
    ImDrawList_AddCircleEx(dl, screen, 3.5f, col32a(0x282a36, 210), 0, 1.0f, 0);
}

static void draw_selection_handles(ImDrawList* dl, ImVec2 pmin, ImVec2 pmax) {
    ImU32 col = col32(SELECT_COL);
    ImDrawList_AddRectEx(dl, pmin, pmax, col, 0.0f, 2.0f, 0);
    const float h = 4.0f;
    ImVec2 corners[4] = {
        pmin,
        (ImVec2){ pmax.x, pmin.y },
        pmax,
        (ImVec2){ pmin.x, pmax.y },
    };
    for (int i = 0; i < 4; i++) {
        ImDrawList_AddRectFilledEx(dl, (ImVec2){ corners[i].x - h, corners[i].y - h },
                                   (ImVec2){ corners[i].x + h, corners[i].y + h },
                                   col, 0.0f, 0);
    }
}

static void draw_selection_object(const Editor* e, SelKind kind, int index, bool primary) {
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = col32(SELECT_COL);
    switch (kind) {
        case SEL_DOOR: {
            const Door* d = &e->level.doors[index];
            const Wall* w = level_wall_by_id_const(&e->level, d->wall);
            if (!w) break;
            Vec2 a, b;
            level_door_span(&e->level, d, &a, &b);
            ImVec2 pa = world_to_screen(e, a);
            ImVec2 pb = world_to_screen(e, b);
            float pad = 3.0f;
            ImVec2 pmin = { (pa.x < pb.x ? pa.x : pb.x) - pad,
                            (pa.y < pb.y ? pa.y : pb.y) - pad };
            ImVec2 pmax = { (pa.x > pb.x ? pa.x : pb.x) + pad,
                            (pa.y > pb.y ? pa.y : pb.y) + pad };
            if (wall_is_vertical(w)) {
                float x = (pa.x + pb.x) * 0.5f;
                pmin = (ImVec2){ x - pad - 2.0f, pmin.y };
                pmax = (ImVec2){ x + pad + 2.0f, pmax.y };
            } else {
                float y = (pa.y + pb.y) * 0.5f;
                pmin = (ImVec2){ pmin.x, y - pad - 2.0f };
                pmax = (ImVec2){ pmax.x, y + pad + 2.0f };
            }
            if (primary) draw_selection_handles(dl, pmin, pmax);
            else ImDrawList_AddRectEx(dl, pmin, pmax, col, 0.0f, 2.0f, 0);
            break;
        }
        case SEL_LABEL: {
            Rect r = label_world_rect(e, &e->level.labels[index]);
            ImVec2 pmin = world_to_screen(e, r.min);
            ImVec2 pmax = world_to_screen(e, r.max);
            pmin.x -= 3.0f;
            pmin.y -= 3.0f;
            pmax.x += 3.0f;
            pmax.y += 3.0f;
            if (primary) draw_selection_handles(dl, pmin, pmax);
            else ImDrawList_AddRectEx(dl, pmin, pmax, col, 0.0f, 2.0f, 0);
            break;
        }
        case SEL_STAIRS: {
            Rect r = level_stairs_rect(&e->level.stairs[index]);
            ImVec2 pmin = world_to_screen(e, r.min);
            ImVec2 pmax = world_to_screen(e, r.max);
            pmin.x -= 3.0f;
            pmin.y -= 3.0f;
            pmax.x += 3.0f;
            pmax.y += 3.0f;
            if (primary) draw_selection_handles(dl, pmin, pmax);
            else ImDrawList_AddRectEx(dl, pmin, pmax, col, 0.0f, 2.0f, 0);
            break;
        }
        case SEL_STAIRWELL:
            /* draw_stairwell already outlines the selected components and
               draws their corner handles. */
            break;
        case SEL_WALL:
        case SEL_NONE:
        default: break;
    }
}

static void draw_marquee(const Editor* e) {
    if (e->gesture.kind != GESTURE_MARQUEE || !e->gesture.moved) return;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2 a = world_to_screen(e, e->gesture.press_world);
    ImVec2 b = world_to_screen(e, e->gesture.cur_world);
    ImVec2 pmin = { fminf(a.x, b.x), fminf(a.y, b.y) };
    ImVec2 pmax = { fmaxf(a.x, b.x), fmaxf(a.y, b.y) };
    ImDrawList_AddRectFilledEx(dl, pmin, pmax, col32a(ACCENT_COL, 36), 0.0f, 0);
    ImDrawList_AddRectEx(dl, pmin, pmax, col32a(ACCENT_COL, 220), 0.0f, 1.5f, 0);
}

static bool wall_selected(const Selection* s, int index) {
    return index >= 0 && index < LEVEL_MAX_WALLS && s->walls[index];
}

static bool endpoint_selected(const Editor* e, Vec2 p) {
    for (int i = 0; i < e->level.wall_count; i++) {
        if (!wall_selected(&e->selection, i)) continue;
        const Wall* w = &e->level.walls[i];
        if (v2_equal(w->a, p, 0.001f) || v2_equal(w->b, p, 0.001f)) return true;
    }
    return false;
}

static bool shape_selected(const Editor* e, ShapeId id) {
    for (int i = 0; i < e->level.wall_count; i++) {
        if (e->level.walls[i].shape == id && wall_selected(&e->selection, i)) {
            return true;
        }
    }
    return false;
}

static void add_vertex(Vec2* verts, int* count, Vec2 p) {
    if (*count >= LEVEL_MAX_WALLS * 2) return;
    for (int i = 0; i < *count; i++) {
        if (v2_equal(verts[i], p, 0.001f)) return;
    }
    verts[(*count)++] = p;
}

static void draw_selected_edges(const Editor* e) {
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 accent = col32(SELECT_COL);
    ImU32 dim = col32a(SELECT_COL, 80);
    ImU32 amber = col32(VERTEX_SELECT_COL);
    for (int s = 0; s < e->level.shape_count; s++) {
        const Shape* shape = &e->level.shapes[s];
        if (!shape_selected(e, shape->id)) continue;

        int indices[LEVEL_MAX_WALLS];
        int n = level_shape_wall_indices(&e->level, shape->id, indices,
                                         LEVEL_MAX_WALLS);
        Vec2 verts[LEVEL_MAX_WALLS * 2];
        int vertex_count = 0;
        for (int k = 0; k < n; k++) {
            int index = indices[k];
            const Wall* w = &e->level.walls[index];
            bool selected = wall_selected(&e->selection, index);
            bool primary = selected && e->selection.primary.kind == SEL_WALL &&
                           e->selection.primary.index == index;
            float thickness = selected ? (primary ? 3.5f : 3.0f) : 1.5f;
            ImDrawList_AddLineEx(dl, world_to_screen(e, w->a),
                                 world_to_screen(e, w->b),
                                 selected ? accent : dim, thickness, 0);
            add_vertex(verts, &vertex_count, w->a);
            add_vertex(verts, &vertex_count, w->b);
        }
        for (int k = 0; k < vertex_count; k++) {
            bool selected = endpoint_selected(e, verts[k]);
            ImDrawList_AddCircleFilled(dl, world_to_screen(e, verts[k]),
                                       selected ? 3.6f : 2.4f,
                                       selected ? amber : dim, 12);
        }
    }
}

/* Wall endpoints draw as small hollow squares in Select, so the corner handles
   are visible without competing with the selection accents. Coincident corners
   draw once. */
static void draw_vertex_handles(const Editor* e) {
    if (e->tool != TOOL_SELECT) return;
    Vec2 points[LEVEL_MAX_WALLS * 2];
    int count = 0;
    for (int i = 0; i < e->level.wall_count; i++) {
        add_vertex(points, &count, e->level.walls[i].a);
        add_vertex(points, &count, e->level.walls[i].b);
    }
    if (count == 0) return;
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = col32a(WALL_COL, 140);
    for (int i = 0; i < count; i++) {
        ImVec2 p = world_to_screen(e, points[i]);
        ImDrawList_AddRectEx(dl, (ImVec2){ p.x - 3.0f, p.y - 3.0f },
                             (ImVec2){ p.x + 3.0f, p.y + 3.0f }, col, 0.0f, 1.0f,
                             0);
    }
}

static void draw_selection(Editor* e) {
    sel_prune(e);
    draw_selected_edges(e);
    for (int k = SEL_WALL; k < SEL_KIND_COUNT; k++) {
        SelKind kind = (SelKind)k;
        if (kind == SEL_WALL) continue;
        int cap = sel_cap(kind);
        for (int i = 0; i < cap; i++) {
            if (!sel_has(&e->selection, kind, i)) continue;
            if (e->selection.primary.kind == kind && e->selection.primary.index == i) continue;
            draw_selection_object(e, kind, i, false);
        }
    }
    SelRef primary = e->selection.primary;
    if (primary.kind != SEL_WALL && sel_has(&e->selection, primary.kind, primary.index)) {
        draw_selection_object(e, primary.kind, primary.index, true);
    }
}

static void draw_chain_preview(Editor* e, ImVec2 mouse) {
    ImDrawList* dl = igGetWindowDrawList();
    Gesture* g = &e->gesture;
    if (g->point_count <= 0) return;
    Vec2 cursor = screen_to_world(e, mouse);
    Vec2 last_world = g->pts[g->point_count - 1];
    Vec2 first_world = g->pts[0];
    Vec2 next = draw_snap_line_point(e, last_world, cursor);
    ImVec2 last = world_to_screen(e, last_world);
    ImVec2 first = world_to_screen(e, first_world);
    bool near = screen_dist(mouse, first) <= CLOSE_TOL_PX && g->point_count >= 3;
    bool aligned = fabsf(last_world.x - first_world.x) <= 0.001f ||
                   fabsf(last_world.y - first_world.y) <= 0.001f;
    if (near && !aligned && g->point_count >= 2) {
        Vec2 prev = g->pts[g->point_count - 2];
        bool last_horizontal = fabsf(last_world.y - prev.y) <= 0.001f;
        Vec2 corner = last_horizontal ? v2(last_world.x, first_world.y)
                                      : v2(first_world.x, last_world.y);
        ImVec2 c = world_to_screen(e, corner);
        draw_dashed_line(dl, last, c, col32a(ACCENT_COL, 190), 1.5f, 6.0f, 4.0f);
        draw_dashed_line(dl, c, first, col32a(ACCENT_COL, 190), 1.5f, 6.0f, 4.0f);
    } else {
        ImVec2 np = world_to_screen(e, next);
        draw_dashed_line(dl, last, np, col32a(ACCENT_COL, 190), 1.5f, 6.0f, 4.0f);
    }

    for (int i = 0; i < g->point_count; i++) {
        ImVec2 p = world_to_screen(e, g->pts[i]);
        ImDrawList_AddCircleFilled(dl, p, 2.6f, col32(ACCENT_COL), 10);
    }
    ImDrawList_AddCircleEx(dl, first, near ? 9.0f : 6.0f,
                           near ? col32(ACCENT_COL) : col32a(ACCENT_COL, 150),
                           16, near ? 2.5f : 1.5f, 0);
    if (near) {
        ImDrawList_AddTextImFontPtrEx(dl, igGetFont(), 11.0f,
                                      (ImVec2){ first.x + 12.0f, first.y - 7.0f },
                                      col32(ACCENT_COL), "close", NULL, 0.0f, NULL);
    }
}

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

static int moved_objects(const Editor* e, int* left_behind) {
    const Selection* s = &e->selection;
    int moved = sel_count_kind(s, SEL_LABEL) + sel_count_kind(s, SEL_STAIRS) +
                sel_count_kind(s, SEL_STAIRWELL);
    for (int i = 0; i < e->level.wall_count; i++) {
        if (e->gesture.walls[i]) moved++;
    }
    *left_behind = 0;
    for (int i = 0; i < e->level.door_count; i++) {
        if (!s->doors[i]) continue;
        int wall = level_find_wall_index(&e->level, e->level.doors[i].wall);
        if (wall >= 0 && e->gesture.walls[wall]) moved++;
        else (*left_behind)++;
    }
    return moved;
}

/* Two rectangle rooms that now overlap after a move or a resize become one
   shape. Rectangles are the only drawing primitive, so the moved shape's
   bounds are the rect to union in; the emptied shape is then deleted. */
/* True when the rect covers real area of the polygon, not just its bounding
   box. Every shape is built from grid cells, so a positive overlap of two
   grid-aligned outlines always contains a full cell; a rect that only touches
   an edge contains none. */
static bool rect_covers_shape_area(const Editor* e, Rect r, const Vec2* pts,
                                   int count) {
    float g = e->grid_size > 1.0f ? e->grid_size : 1.0f;
    for (float y = r.min.y + g * 0.5f; y < r.max.y; y += g) {
        for (float x = r.min.x + g * 0.5f; x < r.max.x; x += g) {
            if (point_in_polygon(pts, count, v2(x, y))) return true;
        }
    }
    return false;
}

/* A rectangle strictly inside an existing room is a new nested outline, not a
   union. Corners must be strictly inside so sharing an outer edge still joins
   the normal way. */
static bool rect_inside_shape(const Editor* e, Rect r, const Vec2* pts,
                              int count) {
    float g = e->grid_size > 1.0f ? e->grid_size : 1.0f;
    for (float y = r.min.y + g * 0.25f; y < r.max.y; y += g * 0.5f) {
        for (float x = r.min.x + g * 0.25f; x < r.max.x; x += g * 0.5f) {
            if (!point_in_polygon(pts, count, v2(x, y))) return false;
        }
    }
    Vec2 corners[4] = {
        r.min, v2(r.max.x, r.min.y), r.max, v2(r.min.x, r.max.y)
    };
    for (int c = 0; c < 4; c++) {
        if (!point_in_polygon(pts, count, corners[c])) return false;
        for (int i = 0; i < count; i++) {
            if (point_segment_dist(corners[c], pts[i], pts[(i + 1) % count]) <
                0.01f) {
                return false;
            }
        }
    }
    return true;
}

/* True when a's outline already covered real area of b's outline. The merge
   after a drag is for a move that makes rectangles overlap; a shape that was
   already containing another must not swallow it just because it moved a
   little. */
static bool shape_already_covers(const Level* level, ShapeId a, ShapeId b) {
    Vec2 pa[LEVEL_MAX_WALLS];
    Vec2 pb[LEVEL_MAX_WALLS];
    int na = level_shape_polygon(level, a, pa, LEVEL_MAX_WALLS);
    int nb = level_shape_polygon(level, b, pb, LEVEL_MAX_WALLS);
    if (na < 3 || nb < 3) return false;
    Rect rb = polygon_bounds(pb, nb);
    const float step = 4.0f;
    for (float y = rb.min.y + step * 0.5f; y < rb.max.y; y += step) {
        for (float x = rb.min.x + step * 0.5f; x < rb.max.x; x += step) {
            if (point_in_polygon(pa, na, v2(x, y))) return true;
        }
    }
    return false;
}

static int merge_overlapping_shapes(Editor* e, const Level* before) {
    Vec2 poly[LEVEL_MAX_WALLS];
    int merges = 0;
    for (int i = 0; i < e->level.shape_count && merges < 8; i++) {
        const Shape* a = &e->level.shapes[i];
        if (!a->closed) continue;
        Rect ra = polygon_bounds(poly, level_shape_polygon(&e->level, a->id, poly,
                                                           LEVEL_MAX_WALLS));
        for (int j = i + 1; j < e->level.shape_count; j++) {
            const Shape* b = &e->level.shapes[j];
            if (!b->closed) continue;
            Rect rb = polygon_bounds(poly, level_shape_polygon(&e->level, b->id, poly,
                                                               LEVEL_MAX_WALLS));
            if (!rect_overlaps_area(ra, rb)) continue;
            if (before && (shape_already_covers(before, a->id, b->id) ||
                           shape_already_covers(before, b->id, a->id))) {
                continue;
            }
            /* Bounds alone would treat the empty corner of an L as filled, so
               the moved rect must cover real area of the other outline. */
            int an = level_shape_polygon(&e->level, a->id, poly, LEVEL_MAX_WALLS);
            if (an < 3 || !rect_covers_shape_area(e, rb, poly, an)) continue;
            ShapeId loser = b->id;
            int dropped = 0;
            if (level_union_rect(&e->level, a->id, rb, &dropped) != LEVEL_UNION_OK) {
                continue;
            }
            level_delete_shape(&e->level, loser);
            merges++;
            break;
        }
    }
    return merges;
}

static void finish_move(Editor* e) {
    if (e->gesture.moved) {
        bool active_touched = selection_touches_active_floor(e);
        for (int i = 0; i < e->level.wall_count && !active_touched; i++) {
            if (e->gesture.walls[i]) active_touched = true;
        }
        Level before;
        bool have_before =
            active_touched &&
            history_current_copy(&e->floor_history[e->floor_index], &before);
        int left = 0;
        int moved = moved_objects(e, &left);
        char message[256];
        if (left > 0) {
            snprintf(message, sizeof message,
                     "Moved %d object%s; %d selected door%s stayed put",
                     moved, moved == 1 ? "" : "s",
                     left, left == 1 ? "" : "s");
        } else {
            snprintf(message, sizeof message, "Moved %d object%s",
                     moved, moved == 1 ? "" : "s");
        }
        if (active_touched) {
            commit(e, message);
        } else {
            set_status(e, false, "%s", message);
        }
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            if (f == e->floor_index || !e->floor_loaded[f]) continue;
            bool touched = false;
            const Level* lv = &e->floor_levels[f];
            for (int i = 0; i < lv->stairwell_count; i++) {
                if (sel_has(&e->selection, SEL_STAIRWELL, sw_ref(f, i))) {
                    touched = true;
                    break;
                }
            }
            if (touched) commit_floor(e, f, NULL);
        }
        if (active_touched &&
            merge_overlapping_shapes(e, have_before ? &before : NULL) > 0) {
            set_status(e, false, "Overlapping rectangles joined");
        }
    }
    cancel_gesture(e);
}

static void begin_move(Editor* e, Vec2 world, Vec2 anchor) {
    Gesture* g = &e->gesture;
    g->kind = GESTURE_MOVE;
    g->press_world = world;
    g->anchor = anchor;
    g->move_applied = v2(0.0f, 0.0f);
    g->moved = false;
    memcpy(g->walls, e->selection.walls, sizeof g->walls);
}

static void begin_reshape(Editor* e, int wall_index, Vec2 world) {
    Gesture* g = &e->gesture;
    const Wall* wall = &e->level.walls[wall_index];
    g->kind = GESTURE_RESHAPE;
    g->press_world = world;
    g->move_applied = v2(0.0f, 0.0f);
    g->moved = false;
    memcpy(g->walls, e->selection.walls, sizeof g->walls);
    g->ref_wall_x = -1;
    g->ref_wall_y = -1;
    bool vertical = wall_is_vertical(wall);
    if (vertical) {
        g->ref_wall_x = wall_index;
        g->ref_start_x = wall->a.x;
    } else {
        g->ref_wall_y = wall_index;
        g->ref_start_y = wall->a.y;
    }
    for (int i = 0; i < e->level.wall_count; i++) {
        if (!g->walls[i]) continue;
        bool v = wall_is_vertical(&e->level.walls[i]);
        if (v && g->ref_wall_x < 0) {
            g->ref_wall_x = i;
            g->ref_start_x = e->level.walls[i].a.x;
        } else if (!v && g->ref_wall_y < 0) {
            g->ref_wall_y = i;
            g->ref_start_y = e->level.walls[i].a.y;
        }
    }
}

/* Nearest edge of a box within the screen-pixel grab tolerance, or
   STAIR_EDGE_NONE. Corners answer with whichever edge the press is closest to.
   Stairs and flights share the rule. */
static int rect_edge_at(const Editor* e, Rect r, ImVec2 mouse) {
    ImVec2 a = world_to_screen(e, r.min);
    ImVec2 b = world_to_screen(e, r.max);
    float tol = HIT_TOL_PX;
    int best = STAIR_EDGE_NONE;
    float best_dist = tol + 0.001f;
    if (mouse.y >= a.y - tol && mouse.y <= b.y + tol) {
        float d = fabsf(mouse.x - a.x);
        if (d <= tol && d < best_dist) { best = STAIR_EDGE_LEFT; best_dist = d; }
        d = fabsf(mouse.x - b.x);
        if (d <= tol && d < best_dist) { best = STAIR_EDGE_RIGHT; best_dist = d; }
    }
    if (mouse.x >= a.x - tol && mouse.x <= b.x + tol) {
        float d = fabsf(mouse.y - a.y);
        if (d <= tol && d < best_dist) { best = STAIR_EDGE_TOP; best_dist = d; }
        d = fabsf(mouse.y - b.y);
        if (d <= tol && d < best_dist) { best = STAIR_EDGE_BOTTOM; best_dist = d; }
    }
    return best;
}

static int stair_edge_at(const Editor* e, int idx, ImVec2 mouse) {
    if (idx < 0 || idx >= e->level.stairs_count) return STAIR_EDGE_NONE;
    return rect_edge_at(e, level_stairs_rect(&e->level.stairs[idx]), mouse);
}

/* Nearest resizable edge of any flight or landing in a stairwell. Writes the
   component kind (0 flight, 1 landing), its index, and the edge. */
static int stairwell_edge_at(const Editor* e, int ref, ImVec2 mouse,
                             int* out_kind, int* out_idx) {
    const Stairwell* sw = stairwell_by_ref_const(e, ref);
    if (!sw || !stairwell_visible_on(sw, e->floor_index)) {
        return STAIR_EDGE_NONE;
    }
    for (int k = 0; k < sw->flight_count; k++) {
        int edge = rect_edge_at(e, sw->flights[k].rect, mouse);
        if (edge != STAIR_EDGE_NONE) {
            if (out_kind) *out_kind = 0;
            if (out_idx) *out_idx = k;
            return edge;
        }
    }
    for (int k = 0; k < sw->landing_count; k++) {
        int edge = rect_edge_at(e, sw->landings[k].rect, mouse);
        if (edge != STAIR_EDGE_NONE) {
            if (out_kind) *out_kind = 1;
            if (out_idx) *out_idx = k;
            return edge;
        }
    }
    return STAIR_EDGE_NONE;
}

static void begin_stairwell_resize(Editor* e, int ref, int kind, int elem,
                                   int edge, Vec2 world, ImVec2 mouse) {
    Gesture* g = &e->gesture;
    const Stairwell* sw = stairwell_by_ref_const(e, ref);
    if (!sw) return;
    Rect r = kind == 0 ? sw->flights[elem].rect : sw->landings[elem].rect;
    g->kind = GESTURE_STAIRWELL_RESIZE;
    g->sw_ref = ref;
    g->sw_element_kind = kind;
    g->sw_element_idx = elem;
    g->stair_edge = edge;
    g->press_world = world;
    g->press_screen = v2(mouse.x, mouse.y);
    g->move_applied = v2(0.0f, 0.0f);
    g->moved = false;
    switch (edge) {
        case STAIR_EDGE_LEFT: g->stair_fixed = r.max.x; break;
        case STAIR_EDGE_RIGHT: g->stair_fixed = r.min.x; break;
        case STAIR_EDGE_TOP: g->stair_fixed = r.max.y; break;
        case STAIR_EDGE_BOTTOM:
        default: g->stair_fixed = r.min.y; break;
    }
    set_status(e, false, "Drag the stairwell edge to resize");
}

/* The edge under the press moves; the opposite edge is pinned for the whole
   drag, so the box only ever grows or shrinks along one axis. */
static void begin_stairs_resize(Editor* e, int idx, int edge, Vec2 world) {
    Gesture* g = &e->gesture;
    Rect r = level_stairs_rect(&e->level.stairs[idx]);
    g->kind = GESTURE_STAIRS_RESIZE;
    g->object_index = idx;
    g->stair_edge = edge;
    g->press_world = world;
    g->move_applied = v2(0.0f, 0.0f);
    g->moved = false;
    switch (edge) {
        case STAIR_EDGE_LEFT: g->stair_fixed = r.max.x; break;
        case STAIR_EDGE_RIGHT: g->stair_fixed = r.min.x; break;
        case STAIR_EDGE_TOP: g->stair_fixed = r.max.y; break;
        case STAIR_EDGE_BOTTOM:
        default: g->stair_fixed = r.min.y; break;
    }
    set_status(e, false, "Drag the stair edge to resize");
}

/* The part of a wall the box crosses, in wall parameters. A wall lying
   exactly on a box edge counts as inside, so a drag from the level bounds
   still picks up the outer walls instead of leaving them behind. */
static bool wall_section_in_rect(const Wall* wall, Rect box, float* out_t0,
                                 float* out_t1) {
    float len = wall_length(wall);
    if (len <= 1e-3f) return false;
    float lo, hi;
    if (wall_is_vertical(wall)) {
        float x = wall->a.x;
        if (!(box.min.x <= x + 1e-3f && x - 1e-3f <= box.max.x)) return false;
        lo = fmaxf(fminf(wall->a.y, wall->b.y), box.min.y);
        hi = fminf(fmaxf(wall->a.y, wall->b.y), box.max.y);
        if (hi - lo < 1e-3f) return false;
        *out_t0 = point_segment_t(v2(x, lo), wall->a, wall->b);
        *out_t1 = point_segment_t(v2(x, hi), wall->a, wall->b);
    } else {
        float y = wall->a.y;
        if (!(box.min.y <= y + 1e-3f && y - 1e-3f <= box.max.y)) return false;
        lo = fmaxf(fminf(wall->a.x, wall->b.x), box.min.x);
        hi = fminf(fmaxf(wall->a.x, wall->b.x), box.max.x);
        if (hi - lo < 1e-3f) return false;
        *out_t0 = point_segment_t(v2(lo, y), wall->a, wall->b);
        *out_t1 = point_segment_t(v2(hi, y), wall->a, wall->b);
    }
    if (*out_t0 > *out_t1) {
        float swap = *out_t0;
        *out_t0 = *out_t1;
        *out_t1 = swap;
    }
    /* A stub shorter than the level's minimum wall would make the cut fail, so
       a section that nearly reaches an end takes the whole end. */
    if (*out_t0 * len < 1e-3f) *out_t0 = 0.0f;
    if ((1.0f - *out_t1) * len < 1e-3f) *out_t1 = 1.0f;
    return (*out_t1 - *out_t0) * len >= 1e-3f;
}

/* Whole-wall marquee test. Both axes are inclusive so touching the box edge
   counts as a hit; a wall can never cross the box without its bounding box
   doing so because every stored wall is axis aligned. */
static bool wall_intersects_rect(const Wall* wall, Rect box) {
    float min_x = fminf(wall->a.x, wall->b.x);
    float max_x = fmaxf(wall->a.x, wall->b.x);
    float min_y = fminf(wall->a.y, wall->b.y);
    float max_y = fmaxf(wall->a.y, wall->b.y);
    return max_x >= box.min.x - 1e-3f && min_x <= box.max.x + 1e-3f &&
           max_y >= box.min.y - 1e-3f && min_y <= box.max.y + 1e-3f;
}

/* Marks every wall the box crosses. The box corners are already snapped when
   Snap is on, and nothing else is snapped, so each section is exactly the part
   of the wall inside the box. */
static void collect_sections(Editor* e, Rect box, bool additive) {
    if (!additive) span_clear(e);
    for (int i = 0; i < e->level.wall_count; i++) {
        if (e->level.walls[i].locked || wall_has_locked_door(e, i)) continue;
        float t0, t1;
        if (!wall_section_in_rect(&e->level.walls[i], box, &t0, &t1)) continue;
        span_add(e, e->level.walls[i].id, t0, t1);
    }
}

/* Partial mode selects whole non-wall objects inside the box and marks the
   crossed part of each wall for cutting. Full mode selects every wall the box
   touches as a whole object, so a box over the map takes every line too. */
static void marquee_select(Editor* e, Rect rect, bool additive) {
    if (!additive) {
        sel_clear(e);
        span_clear(e);
    }
    bool full = e->marquee_mode == MARQUEE_FULL;
    if (full) {
        for (int i = 0; i < e->level.wall_count; i++) {
            if (wall_intersects_rect(&e->level.walls[i], rect)) {
                sel_add(e, SEL_WALL, i);
            }
        }
    }
    for (int i = 0; i < e->level.door_count; i++) {
        const Door* door = &e->level.doors[i];
        if (!level_wall_by_id_const(&e->level, door->wall)) continue;
        Vec2 a, b;
        level_door_span(&e->level, door, &a, &b);
        if (segment_intersects_rect(a, b, rect)) sel_add(e, SEL_DOOR, i);
    }
    for (int i = 0; i < e->level.label_count; i++) {
        if (rect_overlaps(label_world_rect(e, &e->level.labels[i]), rect)) {
            sel_add(e, SEL_LABEL, i);
        }
    }
    for (int i = 0; i < e->level.stairs_count; i++) {
        if (rect_overlaps(level_stairs_rect(&e->level.stairs[i]), rect)) {
            sel_add(e, SEL_STAIRS, i);
        }
    }
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            if (!stairwell_visible_on(sw, e->floor_index)) continue;
            bool hit = false;
            for (int k = 0; k < sw->flight_count && !hit; k++) {
                if (rect_overlaps(sw->flights[k].rect, rect)) hit = true;
            }
            for (int k = 0; k < sw->landing_count && !hit; k++) {
                if (rect_overlaps(sw->landings[k].rect, rect)) hit = true;
            }
            if (hit) sel_add(e, SEL_STAIRWELL, sw_ref(f, i));
        }
    }
    if (!sel_has(&e->selection, e->selection.primary.kind, e->selection.primary.index)) {
        sel_promote(e);
    }
    if (!full) collect_sections(e, rect, additive);
    int objects = sel_count(&e->selection);
    if (!full && e->span_count > 0 && objects > 0) {
        set_status(e, false, "%d section%s and %d object%s selected",
                   e->span_count, e->span_count == 1 ? "" : "s", objects,
                   objects == 1 ? "" : "s");
    } else if (!full && e->span_count > 0) {
        set_status(e, false, "%d section%s marked, press Delete", e->span_count,
                   e->span_count == 1 ? "" : "s");
    } else {
        set_status(e, false, "%d object%s selected", objects,
                   objects == 1 ? "" : "s");
    }
}

/* ---- Line tool ------------------------------------------------------- */

static void begin_select(Editor* e, Vec2 world, ImVec2 mouse);

static void begin_marquee(Editor* e, Vec2 world, ImVec2 mouse, bool additive) {
    cancel_gesture(e);
    if (!additive) sel_clear(e);
    Gesture* g = &e->gesture;
    g->kind = GESTURE_MARQUEE;
    g->press_world = snapped(e, world);
    g->cur_world = g->press_world;
    g->press_screen = v2(mouse.x, mouse.y);
    g->additive = additive;
    g->moved = false;
    set_status(e, false, additive ? "Additive marquee" : "Marquee");
}
static void begin_wall_click(Editor* e, Vec2 world, ImVec2 mouse);

/* A plain Line drag does nothing. A plain Line click draws, and a click while
   a chain is open continues it; the chain's points ride under the pending
   gesture so the release can tell the two apart. */
static void line_finish_pending(Editor* e, ImVec2 mouse, bool moved) {
    Gesture* g = &e->gesture;
    bool had_chain = g->chain_active;
    Vec2 press = g->press_world;
    if (had_chain) g->kind = GESTURE_CHAIN;
    else cancel_gesture(e);
    if (!moved) {
        begin_wall_click(e, press, mouse);
    } else if (had_chain) {
        set_status(e, false, "Line draft continues; click to add a wall");
    } else {
        set_status(e, false, "Click to add a wall");
    }
}

/* Nearest unselected wall line or endpoint coordinate on one axis. */
static bool snap_axis_objects(const Editor* e, const bool* skip, float value,
                              bool x_axis, float tol, float* out) {
    bool found = false;
    float best = tol;
    for (int i = 0; i < e->level.wall_count; i++) {
        if (skip && skip[i]) continue;
        const Wall* w = &e->level.walls[i];
        bool vertical = wall_is_vertical(w);
        float line = x_axis ? w->a.x : w->a.y;
        bool line_matches = x_axis ? vertical : !vertical;
        if (line_matches && fabsf(line - value) < best) {
            best = fabsf(line - value);
            *out = line;
            found = true;
        }
        /* Endpoints act as vertex targets even on the perpendicular axis. */
        float va = x_axis ? w->a.x : w->a.y;
        float vb = x_axis ? w->b.x : w->b.y;
        if (fabsf(va - value) < best) {
            best = fabsf(va - value);
            *out = va;
            found = true;
        }
        if (fabsf(vb - value) < best) {
            best = fabsf(vb - value);
            *out = vb;
            found = true;
        }
    }
    return found;
}

/* Snap a point to an unselected vertex first, then to wall lines on each axis
   independently. out_hit_x/out_hit_y say which axes object snapping claimed. */
static Vec2 snap_point_objects(const Editor* e, const bool* skip, Vec2 p,
                               float tol, bool* out_hit_x, bool* out_hit_y) {
    Vec2 out = p;
    bool hit_x = false;
    bool hit_y = false;
    float best = tol;
    bool vertex = false;
    for (int i = 0; i < e->level.wall_count; i++) {
        if (skip && skip[i]) continue;
        const Wall* w = &e->level.walls[i];
        Vec2 ends[2] = { w->a, w->b };
        for (int k = 0; k < 2; k++) {
            float d = v2_dist(p, ends[k]);
            if (d < best) {
                best = d;
                out = ends[k];
                vertex = true;
            }
        }
    }
    if (vertex) {
        hit_x = true;
        hit_y = true;
    } else {
        float value = 0.0f;
        if (snap_axis_objects(e, skip, p.x, true, tol, &value)) {
            out.x = value;
            hit_x = true;
        }
        if (snap_axis_objects(e, skip, p.y, false, tol, &value)) {
            out.y = value;
            hit_y = true;
        }
    }
    if (out_hit_x) *out_hit_x = hit_x;
    if (out_hit_y) *out_hit_y = hit_y;
    return out;
}

/* Object snap wins on the axes it finds a target for; grid snap fills the
   rest. With both toggles off this returns p unchanged. */
static Vec2 snap_edit_point(const Editor* e, const bool* skip, Vec2 p) {
    Vec2 out = p;
    bool hit_x = false;
    bool hit_y = false;
    if (e->snap_objects) {
        float tol = OBJECT_SNAP_PX / (e->camera.zoom > 0.0001f ? e->camera.zoom : 1.0f);
        out = snap_point_objects(e, skip, p, tol, &hit_x, &hit_y);
    }
    if (e->snap) {
        Vec2 grid = snap_grid(p, e->grid_size);
        if (!hit_x) out.x = grid.x;
        if (!hit_y) out.y = grid.y;
    }
    return out;
}

static float snap_edit_axis(const Editor* e, const bool* skip, float value,
                            bool x_axis) {
    if (e->snap_objects) {
        float tol = OBJECT_SNAP_PX / (e->camera.zoom > 0.0001f ? e->camera.zoom : 1.0f);
        float snapped = value;
        if (snap_axis_objects(e, skip, value, x_axis, tol, &snapped)) {
            return snapped;
        }
    }
    if (e->snap) return snap_scalar(value, e->grid_size);
    return value;
}

/* New geometry uses the full snap chain: nearby object vertices and wall
   lines first, then the grid. Both toggles off leaves the raw cursor. */
static Vec2 draw_snap_point(const Editor* e, Vec2 p) {
    return snap_edit_point(e, NULL, p);
}

/* A line keeps its fixed coordinate and snaps only the free axis, so a
   horizontal or vertical run stays orthogonal. */
static Vec2 draw_snap_line_point(const Editor* e, Vec2 anchor, Vec2 cursor) {
    Vec2 d = v2_sub(cursor, anchor);
    bool horizontal = fabsf(d.x) > fabsf(d.y);
    if (!e->snap && !e->snap_objects) {
        return horizontal ? v2(cursor.x, anchor.y) : v2(anchor.x, cursor.y);
    }
    float free = horizontal ? cursor.x : cursor.y;
    float value = snap_edit_axis(e, NULL, free, horizontal);
    return horizontal ? v2(value, anchor.y) : v2(anchor.x, value);
}

/* Consider one moving edge coordinate as an object snap target and keep the
   translation offset of the nearest hit. */
static void snap_move_candidate(const Editor* e, const bool* skip, float base,
                                float shift, bool x_axis, float tol,
                                bool* found, float* best, float* offset) {
    float value = base + shift;
    float target;
    if (!snap_axis_objects(e, skip, value, x_axis, tol, &target)) return;
    float d = fabsf(target - value);
    if (!*found || d < *best) {
        *found = true;
        *best = d;
        *offset = target - value;
    }
}

/* Object snap for a rigid move checks every edge and endpoint that moves, not
   just the primary anchor, so a selection's top, left, right, and bottom can
   all land on a wall line or endpoint. The grid still snaps the primary
   anchor, which keeps a group's relative spacing intact. */
static Vec2 snap_move_point(const Editor* e, const bool* moving, Vec2 anchor,
                            Vec2 raw, Vec2 applied) {
    Vec2 shift = v2_sub(raw, applied);
    Vec2 goal = v2_add(anchor, raw);
    float tol = OBJECT_SNAP_PX / (e->camera.zoom > 0.0001f ? e->camera.zoom : 1.0f);
    bool found_x = false;
    bool found_y = false;
    float best_x = tol;
    float best_y = tol;
    float offset_x = 0.0f;
    float offset_y = 0.0f;

    if (e->snap_objects) {
        for (int i = 0; i < e->level.wall_count; i++) {
            if (!moving[i]) continue;
            const Wall* w = &e->level.walls[i];
            snap_move_candidate(e, moving, w->a.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, w->b.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, w->a.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
            snap_move_candidate(e, moving, w->b.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
        }
        for (int i = 0; i < e->level.label_count; i++) {
            if (!sel_has(&e->selection, SEL_LABEL, i)) continue;
            Rect r = label_world_rect(e, &e->level.labels[i]);
            snap_move_candidate(e, moving, r.min.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, r.max.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, r.min.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
            snap_move_candidate(e, moving, r.max.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
        }
        for (int i = 0; i < e->level.stairs_count; i++) {
            if (!sel_has(&e->selection, SEL_STAIRS, i)) continue;
            Rect r = level_stairs_rect(&e->level.stairs[i]);
            snap_move_candidate(e, moving, r.min.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, r.max.x, shift.x, true, tol,
                                &found_x, &best_x, &offset_x);
            snap_move_candidate(e, moving, r.min.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
            snap_move_candidate(e, moving, r.max.y, shift.y, false, tol,
                                &found_y, &best_y, &offset_y);
        }
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            const Level* lv = level_for_floor_const(e, f);
            if (!lv) continue;
            for (int i = 0; i < lv->stairwell_count; i++) {
                if (!sel_has(&e->selection, SEL_STAIRWELL, sw_ref(f, i))) {
                    continue;
                }
                Rect b = stairwell_bounds(&lv->stairwells[i]);
                snap_move_candidate(e, moving, b.min.x, shift.x, true, tol,
                                    &found_x, &best_x, &offset_x);
                snap_move_candidate(e, moving, b.max.x, shift.x, true, tol,
                                    &found_x, &best_x, &offset_x);
                snap_move_candidate(e, moving, b.min.y, shift.y, false, tol,
                                    &found_y, &best_y, &offset_y);
                snap_move_candidate(e, moving, b.max.y, shift.y, false, tol,
                                    &found_y, &best_y, &offset_y);
            }
        }
        /* The primary anchor stays a candidate so a door-only group keeps
           snapping from the door's centre. */
        snap_move_candidate(e, moving, anchor.x + applied.x, shift.x, true, tol,
                            &found_x, &best_x, &offset_x);
        snap_move_candidate(e, moving, anchor.y + applied.y, shift.y, false, tol,
                            &found_y, &best_y, &offset_y);
    }

    if (found_x) goal.x += offset_x;
    else if (e->snap) goal.x = snap_scalar(goal.x, e->grid_size);
    if (found_y) goal.y += offset_y;
    else if (e->snap) goal.y = snap_scalar(goal.y, e->grid_size);
    return goal;
}

/* True once the pointer has moved far enough for a press to count as a drag.
   Until then a press is a click and must leave the document untouched, even
   when the object is not on the current snap grid. */
static bool past_drag_start(const Editor* e, ImVec2 mouse) {
    return screen_dist(mouse, v2_to_im(e->gesture.press_screen)) >= DRAG_START_PX;
}

static void update_drag(Editor* e, bool have_pointer) {
    ImGuiIO* io = igGetIO();
    Gesture* g = &e->gesture;
    if (!gesture_is_drag(e)) return;
    bool down = have_pointer && io->MouseDown[0];
    Vec2 world = have_pointer ? screen_to_world(e, io->MousePos) : g->anchor;

    switch (g->kind) {
        case GESTURE_MARQUEE: {
            if (!have_pointer) {
                cancel_gesture(e);
                break;
            }
            g->cur_world = snapped(e, world);
            if (screen_dist(io->MousePos, v2_to_im(g->press_screen)) >= 4.0f) {
                g->moved = true;
            }
            if (down) break;
            if (g->moved) {
                marquee_select(e, rect_from_points(g->press_world, g->cur_world),
                               g->additive);
            } else {
                int n = sel_count(&e->selection);
                if (n == 0) set_status(e, false, "Selection cleared");
                else set_status(e, false, "%d object%s selected", n, n == 1 ? "" : "s");
            }
            cancel_gesture(e);
            break;
        }
        case GESTURE_MOVE: {
            if (down) {
                if (!have_pointer || !past_drag_start(e, io->MousePos)) break;
                Vec2 raw = v2_sub(world, g->press_world);
                Vec2 goal = snap_move_point(e, g->walls, g->anchor, raw,
                                            g->move_applied);
                Vec2 delta = v2_sub(goal, g->anchor);
                Vec2 step = v2_sub(delta, g->move_applied);
                if (fabsf(step.x) > 0.0001f || fabsf(step.y) > 0.0001f) {
                    bool moved_any = level_move_walls(&e->level, g->walls,
                                                      e->level.wall_count, step);
                    for (int i = 0; i < e->level.label_count; i++) {
                        if (!sel_has(&e->selection, SEL_LABEL, i)) continue;
                        if (level_move_label(&e->level, i,
                                             v2_add(e->level.labels[i].pos, step))) {
                            moved_any = true;
                        }
                    }
                    for (int i = 0; i < e->level.stairs_count; i++) {
                        if (!sel_has(&e->selection, SEL_STAIRS, i)) continue;
                        if (level_move_stairs(&e->level, i,
                                              v2_add(e->level.stairs[i].pos, step))) {
                            moved_any = true;
                        }
                    }
                    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
                        Level* lv = level_for_floor(e, f);
                        if (!lv) continue;
                        for (int i = 0; i < lv->stairwell_count; i++) {
                            if (!sel_has(&e->selection, SEL_STAIRWELL,
                                         sw_ref(f, i))) {
                                continue;
                            }
                            if (level_move_stairwell(lv, i, step)) {
                                moved_any = true;
                            }
                        }
                    }
                    if (moved_any) {
                        g->move_applied = delta;
                        g->moved = true;
                    }
                }
            }
            if (!down) {
                collapse_click(e);
                finish_move(e);
            }
            break;
        }
        case GESTURE_SPAN_END: {
            if (g->object_index < 0 || g->object_index >= e->span_count) {
                cancel_gesture(e);
                break;
            }
            if (down && have_pointer && past_drag_start(e, io->MousePos)) {
                Span* span = &e->spans[g->object_index];
                const Wall* w = level_wall_by_id_const(&e->level, span->wall);
                if (!w) {
                    cancel_gesture(e);
                    break;
                }
                float t = point_segment_t(world, w->a, w->b);
                if (e->snap) t = snap_wall_t(w, t, e->grid_size);
                const float min_span = 0.02f;
                if (g->span_end == 0) {
                    if (t > span->t1 - min_span) t = span->t1 - min_span;
                    if (t < 0.0f) t = 0.0f;
                    span->t0 = t;
                } else {
                    if (t < span->t0 + min_span) t = span->t0 + min_span;
                    if (t > 1.0f) t = 1.0f;
                    span->t1 = t;
                }
                g->moved = true;
            }
            if (!down) {
                const Wall* w = level_wall_by_id_const(
                    &e->level, e->spans[g->object_index].wall);
                float len = w ? wall_length(w) *
                                    fabsf(e->spans[g->object_index].t1 -
                                          e->spans[g->object_index].t0) : 0.0f;
                set_status(e, false, "Section of %.0f units", len);
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_VERTEX: {
            if (down) {
                if (!have_pointer || !past_drag_start(e, io->MousePos)) break;
                bool skip[LEVEL_MAX_WALLS] = { false };
                for (int i = 0; i < e->level.wall_count; i++) {
                    const Wall* w = &e->level.walls[i];
                    if (v2_equal(w->a, g->vertex, 0.0001f) ||
                        v2_equal(w->b, g->vertex, 0.0001f)) {
                        skip[i] = true;
                    }
                }
                Vec2 target = snap_edit_point(e, skip, world);
                if (!v2_equal(target, g->vertex, 0.0001f) &&
                    level_move_vertex(&e->level, g->vertex, target)) {
                    g->vertex = target;
                    g->moved = true;
                }
            }
            if (!down) {
                if (g->moved) {
                    commit(e, "Moved a corner");
                } else if (g->object_index >= 0 &&
                           g->object_index < e->level.wall_count) {
                    sel_only(e, SEL_WALL, g->object_index);
                    sel_set_primary(e, SEL_WALL, g->object_index);
                    set_status(e, false, "Edge selected");
                }
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_RESHAPE: {
            if (down) {
                if (!have_pointer || !past_drag_start(e, io->MousePos)) break;
                Vec2 raw = v2_sub(world, g->press_world);
                Vec2 total = raw;
                total.x = g->ref_wall_x >= 0
                              ? snap_edit_axis(e, g->walls,
                                               g->ref_start_x + raw.x, true) -
                                    g->ref_start_x
                              : 0.0f;
                total.y = g->ref_wall_y >= 0
                              ? snap_edit_axis(e, g->walls,
                                               g->ref_start_y + raw.y, false) -
                                    g->ref_start_y
                              : 0.0f;
                Vec2 step = v2_sub(total, g->move_applied);
                if (fabsf(step.x) > 0.0001f || fabsf(step.y) > 0.0001f) {
                    float before_x = g->ref_wall_x >= 0
                                         ? e->level.walls[g->ref_wall_x].a.x
                                         : 0.0f;
                    float before_y = g->ref_wall_y >= 0
                                         ? e->level.walls[g->ref_wall_y].a.y
                                         : 0.0f;
                    if (level_slide_edges(&e->level, g->walls,
                                          e->level.wall_count, step, 4.0f)) {
                        float after_x = g->ref_wall_x >= 0
                                            ? e->level.walls[g->ref_wall_x].a.x
                                            : 0.0f;
                        float after_y = g->ref_wall_y >= 0
                                            ? e->level.walls[g->ref_wall_y].a.y
                                            : 0.0f;
                        g->move_applied = v2_add(g->move_applied,
                                                 v2(after_x - before_x,
                                                    after_y - before_y));
                        g->moved = true;
                    }
                }
            }
            if (!down) {
                if (g->moved) {
                    Level before;
                    bool have_before = history_current_copy(&e->floor_history[e->floor_index], &before);
                    commit(e, "Reshaped");
                    if (merge_overlapping_shapes(e, have_before ? &before : NULL) > 0) {
                        set_status(e, false, "Overlapping rectangles joined");
                    }
                } else {
                    collapse_click(e);
                }
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_DOOR_SLIDE: {
            int idx = g->object_index;
            if (idx >= 0 && idx < e->level.door_count) {
                Door* d = &e->level.doors[idx];
                const Wall* w = level_wall_by_id_const(&e->level, d->wall);
                if (w) {
                    float t = point_segment_t(world, w->a, w->b);
                    if (e->snap) t = snap_wall_t(w, t, e->grid_size);
                    float old_t = d->t;
                    if (down && have_pointer && past_drag_start(e, io->MousePos)) {
                        level_set_door_span(&e->level, idx, t, d->width);
                        if (fabsf(e->level.doors[idx].t - old_t) > 0.0001f) g->moved = true;
                    }
                }
            }
            if (!down) {
                if (g->moved) commit(e, "Door moved");
                else collapse_click(e);
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_DOOR_RESIZE: {
            int idx = g->object_index;
            if (idx >= 0 && idx < e->level.door_count) {
                Door* d = &e->level.doors[idx];
                const Wall* w = level_wall_by_id_const(&e->level, d->wall);
                if (w) {
                    float len = wall_length(w);
                    if (len > 0.0001f) {
                        float tc = clampf(point_segment_t(world, w->a, w->b), 0.0f, 1.0f);
                        float width = fabsf(tc - g->fixed_t) * len;
                        if (e->snap) width = snap_scalar(width, e->grid_size);
                        width = clampf(width, DOOR_MIN_WIDTH, len);
                        float half = width / (2.0f * len);
                        float t = g->fixed_t + (tc >= g->fixed_t ? half : -half);
                        float old_t = d->t;
                        float old_w = d->width;
                        if (down && have_pointer &&
                            past_drag_start(e, io->MousePos)) {
                            level_set_door_span(&e->level, idx, t, width);
                            if (fabsf(e->level.doors[idx].t - old_t) > 0.0001f ||
                                fabsf(e->level.doors[idx].width - old_w) > 0.0001f) {
                                g->moved = true;
                            }
                        }
                    }
                }
            }
            if (!down) {
                if (g->moved) commit(e, "Door resized");
                else collapse_click(e);
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_STAIRS_RESIZE: {
            int idx = g->object_index;
            if (idx < 0 || idx >= e->level.stairs_count) {
                cancel_gesture(e);
                break;
            }
            if (down) {
                if (!have_pointer || !past_drag_start(e, io->MousePos)) break;
                Rect before = level_stairs_rect(&e->level.stairs[idx]);
                Rect next = before;
                /* Snap on keeps every edge on the grid, so the minimum is one
                   whole cell even when that is larger than STAIR_MIN_SIZE. */
                float min_size = e->snap ? fmaxf(STAIR_MIN_SIZE, e->grid_size)
                                         : STAIR_MIN_SIZE;
                if (g->stair_edge == STAIR_EDGE_LEFT ||
                    g->stair_edge == STAIR_EDGE_RIGHT) {
                    float x = snap_edit_axis(e, NULL, world.x, true);
                    if (g->stair_edge == STAIR_EDGE_LEFT) {
                        next.min.x = fminf(x, g->stair_fixed - min_size);
                    } else {
                        next.max.x = fmaxf(x, g->stair_fixed + min_size);
                    }
                } else if (g->stair_edge == STAIR_EDGE_TOP ||
                           g->stair_edge == STAIR_EDGE_BOTTOM) {
                    float y = snap_edit_axis(e, NULL, world.y, false);
                    if (g->stair_edge == STAIR_EDGE_TOP) {
                        next.min.y = fminf(y, g->stair_fixed - min_size);
                    } else {
                        next.max.y = fmaxf(y, g->stair_fixed + min_size);
                    }
                }
                if (level_set_stairs_rect(&e->level, idx, next)) {
                    Rect after = level_stairs_rect(&e->level.stairs[idx]);
                    if (fabsf(after.min.x - before.min.x) > 0.0001f ||
                        fabsf(after.min.y - before.min.y) > 0.0001f ||
                        fabsf(after.max.x - before.max.x) > 0.0001f ||
                        fabsf(after.max.y - before.max.y) > 0.0001f) {
                        g->moved = true;
                    }
                }
            }
            if (!down) {
                if (g->moved) commit(e, "Stairs resized");
                else collapse_click(e);
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_STAIRWELL_RESIZE: {
            int ref = g->sw_ref;
            int owner_floor = sw_ref_floor(ref);
            int idx = sw_ref_index(ref);
            Level* owner = level_for_floor(e, owner_floor);
            if (!owner || idx < 0 || idx >= owner->stairwell_count) {
                cancel_gesture(e);
                break;
            }
            if (down) {
                if (!have_pointer || !past_drag_start(e, io->MousePos)) break;
                Stairwell next = owner->stairwells[idx];
                bool is_flight = g->sw_element_kind == 0;
                int elem = g->sw_element_idx;
                if (is_flight ? (elem < 0 || elem >= next.flight_count)
                              : (elem < 0 || elem >= next.landing_count)) {
                    cancel_gesture(e);
                    break;
                }
                Rect* r = is_flight ? &next.flights[elem].rect
                                    : &next.landings[elem].rect;
                float min_dx = STAIRWELL_MIN_WIDTH;
                float min_dy = STAIRWELL_MIN_WIDTH;
                if (is_flight) {
                    bool horizontal = stairwell_flight_is_horizontal(
                        next.flights[elem].dir);
                    min_dx = horizontal ? STAIRWELL_MIN_RUN
                                        : STAIRWELL_MIN_WIDTH;
                    min_dy = horizontal ? STAIRWELL_MIN_WIDTH
                                        : STAIRWELL_MIN_RUN;
                }
                if (g->stair_edge == STAIR_EDGE_LEFT ||
                    g->stair_edge == STAIR_EDGE_RIGHT) {
                    float x = snap_edit_axis(e, NULL, world.x, true);
                    if (g->stair_edge == STAIR_EDGE_LEFT) {
                        r->min.x = fminf(x, g->stair_fixed - min_dx);
                    } else {
                        r->max.x = fmaxf(x, g->stair_fixed + min_dx);
                    }
                } else {
                    float y = snap_edit_axis(e, NULL, world.y, false);
                    if (g->stair_edge == STAIR_EDGE_TOP) {
                        r->min.y = fminf(y, g->stair_fixed - min_dy);
                    } else {
                        r->max.y = fmaxf(y, g->stair_fixed + min_dy);
                    }
                }
                if (level_set_stairwell(owner, idx, &next)) {
                    g->moved = true;
                }
            }
            if (!down) {
                if (g->moved) commit_floor(e, owner_floor, "Stairwell resized");
                else collapse_click(e);
                cancel_gesture(e);
            }
            break;
        }
        case GESTURE_LINE_PENDING: {
            if (!have_pointer) {
                cancel_gesture(e);
                break;
            }
            g->cur_world = world;
            if (screen_dist(io->MousePos, v2_to_im(g->press_screen)) >= 4.0f) {
                g->moved = true;
            }
            if (!down) line_finish_pending(e, io->MousePos, g->moved);
            break;
        }
        case GESTURE_NONE:
        case GESTURE_CHAIN:
        default: break;
    }
}

static void close_wall_chain(Editor* e, bool via_enter) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_CHAIN) return;
    if (g->point_count < 3) {
        if (via_enter) set_status(e, true, "A closed shape needs at least four walls");
        return;
    }
    Vec2 first = g->pts[0];
    Vec2 last = g->pts[g->point_count - 1];
    bool same_x = fabsf(last.x - first.x) <= 0.001f;
    bool same_y = fabsf(last.y - first.y) <= 0.001f;
    int closing_walls = same_x && same_y ? 0 : (same_x || same_y ? 1 : 2);
    if (g->wall_count + closing_walls < 4) {
        set_status(e, true, "A closed shape needs at least four walls");
        return;
    }
    if (e->level.wall_count + closing_walls > LEVEL_MAX_WALLS) {
        set_status(e, true, "Cannot close: wall limit reached");
        return;
    }

    if (closing_walls == 1) {
        if (level_add_wall_to_shape(&e->level, g->shape, last, first) < 0) {
            set_status(e, true, "Closing segment must be orthogonal and non-zero");
            return;
        }
    } else if (closing_walls == 2) {
        /* The last click is not axis-aligned with the first. Close with an
           L-shaped pair so the loop still closes with orthogonal walls. */
        Vec2 prev = g->pts[g->point_count - 2];
        bool last_horizontal = fabsf(last.y - prev.y) <= 0.001f;
        Vec2 corner = last_horizontal ? v2(last.x, first.y) : v2(first.x, last.y);
        if (level_add_wall_to_shape(&e->level, g->shape, last, corner) < 0) {
            set_status(e, true, "Closing segment must be orthogonal and non-zero");
            return;
        }
        if (level_add_wall_to_shape(&e->level, g->shape, corner, first) < 0) {
            level_delete_wall(&e->level, e->level.wall_count - 1);
            set_status(e, true, "Closing segment must be orthogonal and non-zero");
            return;
        }
    }

    if (!level_close_shape(&e->level, g->shape)) {
        for (int i = 0; i < closing_walls; i++) {
            level_delete_wall(&e->level, e->level.wall_count - 1);
        }
        set_status(e, true, "A closed shape needs at least four connected walls");
        cancel_gesture(e);
        return;
    }
    cancel_gesture(e);
    commit(e, "Shape closed");
    auto_select_after_action(e);
}

static void cancel_transient(Editor* e) {
    if (e->gesture.kind == GESTURE_LINE_PENDING) {
        cancel_gesture(e);
        set_status(e, false, "Cancelled");
    } else if (e->gesture.kind == GESTURE_MARQUEE) {
        cancel_gesture(e);
        set_status(e, false, "Marquee cancelled");
    } else if (e->gesture.kind == GESTURE_CHAIN) {
        discard_empty_chain_shape(e);
        cancel_gesture(e);
        set_status(e, false, "Draft cancelled");
    } else if (gesture_is_drag(e)) {
        restore_committed_floors(e);
        sel_prune(e);
        cancel_gesture(e);
        set_status(e, false, "Drag cancelled");
    }
}

/* ---- Rectangle and Stairs tools --------------------------------------- */

/* The Rectangle tool follows the same Snap setting as every other tool. */
static void begin_rect_drag(Editor* e, Vec2 world, ImVec2 mouse) {
    Gesture* g = &e->gesture;
    cancel_gesture(e);
    g->kind = GESTURE_RECT_DRAW;
    g->press_world = draw_snap_point(e, world);
    g->cur_world = g->press_world;
    g->press_screen = v2(mouse.x, mouse.y);
    set_status(e, false, "Drag a rectangle");
}

/* The newest closed shape whose area the rect overlaps takes the union. A rect
   that only touches an edge keeps its own outline, so two rooms that share a
   wall draw that wall once from each side instead of merging into one. */
static int union_rect_into_shapes(Editor* e, Rect r, int* dropped) {
    Vec2 polygon[LEVEL_MAX_WALLS];
    for (int i = e->level.shape_count - 1; i >= 0; i--) {
        const Shape* shape = &e->level.shapes[i];
        if (!shape->closed) continue;
        int count = level_shape_polygon(&e->level, shape->id, polygon,
                                        LEVEL_MAX_WALLS);
        if (count < 3) continue;
        if (rect_inside_shape(e, r, polygon, count)) continue;
        if (!rect_covers_shape_area(e, r, polygon, count)) continue;
        if (level_union_rect(&e->level, shape->id, r, dropped) == LEVEL_UNION_OK) {
            return 1;
        }
    }
    return 0;
}

static void finish_rect_drag(Editor* e, bool have_pointer) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_RECT_DRAW) return;
    if (have_pointer) {
        g->cur_world =
            draw_snap_point(e, screen_to_world(e, igGetIO()->MousePos));
    }
    Vec2 a = g->press_world;
    Vec2 b = g->cur_world;
    float min_size = e->snap ? e->grid_size : RECT_MIN_SIZE;
    if (fabsf(b.x - a.x) < min_size || fabsf(b.y - a.y) < min_size) {
        set_status(e, true,
                   e->snap ? "Rectangle needs one grid cell on each axis"
                           : "Rectangle is too small");
        cancel_gesture(e);
        return;
    }
    Rect r = rect_from_points(a, b);
    cancel_gesture(e);

    int dropped = 0;
    if (!union_rect_into_shapes(e, r, &dropped)) {
        if (level_add_rect_shape(&e->level, r) == 0) {
            set_status(e, true, "Could not add the rectangle");
            return;
        }
        commit(e, "Rectangle added");
        auto_select_after_action(e);
        return;
    }

    if (dropped > 0) {
        set_status(e, false, "Rectangle joined; %d door%s dropped",
                   dropped, dropped == 1 ? "" : "s");
        commit(e, NULL);
    } else {
        commit(e, "Rectangle joined");
    }
    auto_select_after_action(e);
}

static int stair_tool_low_floor(const Editor* e) {
    int low = e->stair_from_floor;
    if (low < 0) low = e->floor_index;
    if (low > e->floor_count - 2) low = e->floor_count > 1 ? e->floor_count - 2 : 0;
    return low;
}

static int stair_tool_high_floor(const Editor* e) {
    int low = stair_tool_low_floor(e);
    int high = e->stair_to_floor;
    if (high <= low) high = low + 1;
    if (high > e->floor_count - 1) high = e->floor_count - 1;
    return high;
}

static StairClimbDir stair_dir_from_drag(Vec2 delta) {
    if (fabsf(delta.x) > fabsf(delta.y)) {
        return delta.x >= 0.0f ? STAIR_CLIMB_EAST : STAIR_CLIMB_WEST;
    }
    return delta.y >= 0.0f ? STAIR_CLIMB_SOUTH : STAIR_CLIMB_NORTH;
}

static bool build_preset_from_rect(const Editor* e, Rect r, Stairwell* out) {
    return stairwell_build_preset(
        e->stair_preset, r, e->stair_climb, e->stair_turn_right,
        stair_tool_low_floor(e), stair_tool_high_floor(e), e->stair_well_steps,
        e->stair_landing_depth, e->stair_fade, e->stair_min_alpha,
        e->stair_max_alpha, out);
}

static bool build_draft_stairwell(const Editor* e, const StairChainDraft* d,
                                  Stairwell* out) {
    return stairwell_build_chain(d->rects, d->dirs, d->steps, d->count,
                                 d->low_floor, d->high_floor, e->stair_fade,
                                 e->stair_min_alpha, e->stair_max_alpha, out);
}

static void begin_stairs_drag(Editor* e, Vec2 world, ImVec2 mouse) {
    if (e->floor_count < 2) {
        set_status(e, true, "3D stairwells need a multi-floor level set");
        return;
    }
    Gesture* g = &e->gesture;
    cancel_gesture(e);
    g->kind = GESTURE_STAIRWELL_DRAW;
    g->press_world = draw_snap_point(e, world);
    g->cur_world = g->press_world;
    g->press_screen = v2(mouse.x, mouse.y);
    g->moved = false;
    set_status(e, false, e->stair_chain_mode
                             ? "Drag a flight; Enter finishes the stairwell"
                             : "Drag a stairwell box");
}

static void commit_stairwell(Editor* e, const Stairwell* sw, int owner_floor,
                             const char* message) {
    Level* owner = level_for_floor(e, owner_floor);
    if (!owner) {
        set_status(e, true, "Could not access %s", FLOOR_LABELS[owner_floor]);
        return;
    }
    int idx = level_add_stairwell(owner, sw);
    if (idx < 0) {
        set_status(e, true, "Could not add the stairwell");
        return;
    }
    cancel_gesture(e);
    sel_only(e, SEL_STAIRWELL, sw_ref(owner_floor, idx));
    commit_floor(e, owner_floor, message);
    auto_select_after_action(e);
}

static void finish_stairs_drag(Editor* e, bool have_pointer) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_STAIRWELL_DRAW) return;
    if (e->floor_count < 2) {
        cancel_gesture(e);
        set_status(e, true, "3D stairwells need a multi-floor level set");
        return;
    }
    if (have_pointer) {
        g->cur_world =
            draw_snap_point(e, screen_to_world(e, igGetIO()->MousePos));
    }
    Rect r = rect_from_points(g->press_world, g->cur_world);
    float min_size = e->snap ? e->grid_size : STAIR_MIN_SIZE;
    if (r.max.x - r.min.x < min_size || r.max.y - r.min.y < min_size) {
        set_status(e, true, e->snap ? "Stairs need one grid cell on each axis"
                                    : "Stairs are too small");
        cancel_gesture(e);
        return;
    }

    if (!e->stair_chain_mode) {
        Stairwell sw;
        if (!build_preset_from_rect(e, r, &sw)) {
            set_status(e, true,
                       "That box is too small for the selected stairwell layout");
            cancel_gesture(e);
            return;
        }
        cancel_gesture(e);
        commit_stairwell(e, &sw, sw.low_floor, "Stairwell added");
        return;
    }

    StairChainDraft* d = &e->stair_draft;
    if (!d->active) {
        d->active = true;
        d->low_floor = stair_tool_low_floor(e);
        d->high_floor = stair_tool_high_floor(e);
        d->count = 0;
    }
    if (d->count >= STAIRWELL_MAX_FLIGHTS) {
        set_status(e, true, "A stairwell can hold at most %d flights",
                   STAIRWELL_MAX_FLIGHTS);
        cancel_gesture(e);
        return;
    }
    Vec2 delta = v2_sub(g->cur_world, g->press_world);
    d->rects[d->count] = r;
    d->dirs[d->count] = stair_dir_from_drag(delta);
    d->steps[d->count] = e->stair_well_steps;
    d->count++;
    cancel_gesture(e);
    set_status(e, false, "%d flight%s drawn; Enter finishes, Backspace removes",
               d->count, d->count == 1 ? "" : "s");
}

static void finish_stair_draft(Editor* e) {
    StairChainDraft* d = &e->stair_draft;
    if (!d->active || d->count <= 0) {
        set_status(e, true, "Draw at least one flight first");
        return;
    }
    Stairwell sw;
    if (!build_draft_stairwell(e, d, &sw)) {
        set_status(e, true,
                   "Those flights do not make a valid stairwell; adjust them");
        return;
    }
    int owner = d->low_floor;
    cancel_stair_draft(e);
    commit_stairwell(e, &sw, owner, "Stairwell added");
}

static void update_shape_drag(Editor* e, bool have_pointer) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_RECT_DRAW && g->kind != GESTURE_STAIRWELL_DRAW) {
        return;
    }
    if (have_pointer && igGetIO()->MouseDown[0]) {
        g->cur_world =
            draw_snap_point(e, screen_to_world(e, igGetIO()->MousePos));
        g->moved = true;
        return;
    }
    if (g->kind == GESTURE_STAIRWELL_DRAW) finish_stairs_drag(e, have_pointer);
    else finish_rect_drag(e, have_pointer);
}

static void draw_shape_preview(const Editor* e) {
    const Gesture* g = &e->gesture;
    if (g->kind != GESTURE_RECT_DRAW && g->kind != GESTURE_STAIRWELL_DRAW &&
        !(e->stair_draft.active && e->tool == TOOL_STAIRS &&
          !e->play_mode)) {
        return;
    }
    ImDrawList* dl = igGetWindowDrawList();
    if (g->kind == GESTURE_RECT_DRAW) {
        Rect r = rect_from_points(g->press_world, g->cur_world);
        ImDrawList_AddRectEx(dl, world_to_screen(e, r.min),
                             world_to_screen(e, r.max), col32(ACCENT_COL),
                             0.0f, 1.0f, 0);
        return;
    }
    if (e->stair_draft.active) {
        Stairwell preview;
        if (build_draft_stairwell(e, &e->stair_draft, &preview)) {
            draw_stairwell(e, &preview, 0.9f, false, true);
        }
    }
    if (g->kind == GESTURE_STAIRWELL_DRAW) {
        Rect r = rect_from_points(g->press_world, g->cur_world);
        ImDrawList_AddRectEx(dl, world_to_screen(e, r.min),
                             world_to_screen(e, r.max),
                             col32a(ACCENT_COL, 220), 0.0f, 1.2f, 0);
        Stairwell ghost;
        if (e->stair_chain_mode) {
            StairChainDraft temp = e->stair_draft;
            if (!temp.active) {
                temp.active = true;
                temp.low_floor = stair_tool_low_floor(e);
                temp.high_floor = stair_tool_high_floor(e);
                temp.count = 0;
            }
            if (temp.count < STAIRWELL_MAX_FLIGHTS) {
                Vec2 delta = v2_sub(g->cur_world, g->press_world);
                temp.rects[temp.count] = r;
                temp.dirs[temp.count] = stair_dir_from_drag(delta);
                temp.steps[temp.count] = e->stair_well_steps;
                temp.count++;
                if (build_draft_stairwell(e, &temp, &ghost)) {
                    draw_stairwell(e, &ghost, 0.55f, false, true);
                }
            }
        } else if (build_preset_from_rect(e, r, &ghost)) {
            draw_stairwell(e, &ghost, 0.75f, false, true);
        }
    }
}

/* Nearest wall endpoint to the pointer within the grab radius. Coincident
   corners are one handle, so the wall that answers only names a click target;
   the move itself covers every wall at that point. */
/* The marked section's end handle under the pointer, or 0. A section end is a
   draggable handle, so it is picked before the wall and before the clear that a
   plain press would otherwise do. */
static int nearest_span_end(const Editor* e, ImVec2 mouse, int* out_span,
                            int* out_end) {
    float best = SPAN_END_GRAB_PX + 0.001f;
    int found = 0;
    for (int i = 0; i < e->span_count; i++) {
        const Wall* wall = level_wall_by_id_const(&e->level, e->spans[i].wall);
        if (!wall) continue;
        float ends[2] = { e->spans[i].t0, e->spans[i].t1 };
        for (int k = 0; k < 2; k++) {
            ImVec2 p = world_to_screen(e, segment_point(wall->a, wall->b, ends[k]));
            float d = screen_dist(mouse, p);
            if (d < best) {
                best = d;
                found = 1;
                if (out_span) *out_span = i;
                if (out_end) *out_end = k;
            }
        }
    }
    return found;
}

static void begin_span_end(Editor* e, int span_index, int end) {
    Gesture* g = &e->gesture;
    cancel_gesture(e);
    g->kind = GESTURE_SPAN_END;
    g->object_index = span_index;
    g->span_end = end;
    g->moved = false;
    set_status(e, false, "Drag to resize the section");
}

static int nearest_vertex(const Editor* e, ImVec2 mouse, Vec2* out) {
    int best = -1;
    float best_dist = VERTEX_GRAB_PX + 0.001f;
    for (int i = e->level.wall_count - 1; i >= 0; i--) {
        const Wall* wall = &e->level.walls[i];
        Vec2 ends[2] = { wall->a, wall->b };
        for (int k = 0; k < 2; k++) {
            float d = screen_dist(mouse, world_to_screen(e, ends[k]));
            if (d < best_dist) {
                best_dist = d;
                best = i;
                if (out) *out = ends[k];
            }
        }
    }
    return best;
}

static void begin_vertex(Editor* e, int wall_index, Vec2 vertex) {
    Gesture* g = &e->gesture;
    cancel_gesture(e);
    g->kind = GESTURE_VERTEX;
    g->object_index = wall_index;
    g->vertex = vertex;
    g->moved = false;
    set_status(e, false, "Drag the corner");
}

static void begin_select(Editor* e, Vec2 world, ImVec2 mouse) {
    ImGuiIO* io = igGetIO();
    bool shift = io->KeyShift;
    bool ctrl = io->KeyCtrl;

    if (e->marquee_armed && !ctrl) {
        e->marquee_armed = false;
        begin_marquee(e, world, mouse, shift);
        return;
    }

    Hit hit = { HIT_NONE, -1 };

    /* A section end is a handle: grabbing it resizes the section instead of
       clearing it or starting a marquee. */
    if (!shift && !ctrl) {
        int span_index = -1;
        int end = -1;
        if (nearest_span_end(e, mouse, &span_index, &end)) {
            const Wall* span_wall = level_wall_by_id_const(
                &e->level, e->spans[span_index].wall);
            if (span_wall && !span_wall->locked) {
                begin_span_end(e, span_index, end);
                e->gesture.press_screen = v2(mouse.x, mouse.y);
                return;
            }
        }
    }

    /* A plain press drops the marked sections. Shift and Ctrl presses keep
       them, because those add to the selection instead of starting over. */
    if (!shift && !ctrl) span_clear(e);

    /* A selected stairwell's flight or landing edge wins over the wall
       corners and the room interior underneath it so it stays easy to drag. */
    if (!shift && !ctrl && e->selection.primary.kind == SEL_STAIRWELL &&
        sel_count(&e->selection) == 1) {
        int ref = e->selection.primary.index;
        if (!object_locked(e, SEL_STAIRWELL, ref)) {
            int kind = 0;
            int elem = 0;
            int edge = stairwell_edge_at(e, ref, mouse, &kind, &elem);
            if (edge != STAIR_EDGE_NONE) {
                begin_stairwell_resize(e, ref, kind, elem, edge, world, mouse);
                return;
            }
        }
    }

    /* A corner wins over the wall it ends, because a reshape press would
       otherwise swallow the small handle. */
    if (!shift && !ctrl) {
        Vec2 vertex = world;
        int wall = nearest_vertex(e, mouse, &vertex);
        if (wall >= 0 && !e->level.walls[wall].locked) {
            begin_vertex(e, wall, vertex);
            e->gesture.press_screen = v2(mouse.x, mouse.y);
            return;
        }
    }

    hit = hit_test(e, world);
    if (hit.kind == HIT_STAIRWELL && !shift && !ctrl) {
        int refs[STAIRWELL_REF_MAX];
        float tol = HIT_TOL_PX / (e->camera.zoom > 0.0001f ? e->camera.zoom
                                                            : 1.0f);
        int n = stairwell_refs_at(e, world, tol, refs, STAIRWELL_REF_MAX);
        if (n > 1) {
            int current = -1;
            for (int k = 0; k < n; k++) {
                if (refs[k] == e->selection.primary.index &&
                    sel_has(&e->selection, SEL_STAIRWELL, refs[k])) {
                    current = k;
                    break;
                }
            }
            if (current >= 0) hit.index = refs[(current + 1) % n];
        }
    }
    if (hit.kind == HIT_NONE) {
        /* A press just outside a stair box still grabs its edge, the way a wall
           line is grabbable from either side. */
        if (!shift && !ctrl) {
            for (int i = e->level.stairs_count - 1; i >= 0; i--) {
                int edge = stair_edge_at(e, i, mouse);
                if (edge == STAIR_EDGE_NONE) continue;
                sel_only(e, SEL_STAIRS, i);
                if (e->level.stairs[i].locked) {
                    set_status(e, false, "Selection is locked; press L to unlock");
                    return;
                }
                cancel_gesture(e);
                begin_stairs_resize(e, i, edge, world);
                e->gesture.press_screen = v2(mouse.x, mouse.y);
                return;
            }
        }
        begin_marquee(e, world, mouse, shift);
        return;
    }

    Target target;
    target_from_hit(e, hit, &target);
    if (target.kind == SEL_NONE ||
        (target.kind == SEL_WALL && target.wall_count <= 0)) {
        cancel_gesture(e);
        set_status(e, true, "That object has no selectable contents");
        return;
    }

    bool already = target_selected(e, &target);
    if (ctrl) {
        cancel_gesture(e);
        target_toggle(e, &target);
        if (target.index >= 0) sel_set_primary(e, target.kind, target.index);
        int n = sel_count(&e->selection);
        if (n == 0) set_status(e, false, "Selection cleared");
        else set_status(e, false, "%d object%s selected", n, n == 1 ? "" : "s");
        return;
    }
    if (shift) {
        cancel_gesture(e);
        target_add(e, &target);
        if (target.index >= 0) sel_set_primary(e, target.kind, target.index);
        int n = sel_count(&e->selection);
        set_status(e, false, "%d object%s selected", n, n == 1 ? "" : "s");
        return;
    }

    bool in_group = sel_count(&e->selection) > 1 && already;
    if (in_group) {
        if (target.index >= 0) sel_set_primary(e, target.kind, target.index);
    } else {
        target_only(e, &target);
        if (target.index >= 0) sel_set_primary(e, target.kind, target.index);
    }
    cancel_gesture(e);
    e->gesture.press_screen = v2(mouse.x, mouse.y);
    e->gesture.collapse = target;
    e->gesture.collapse_on_release = in_group;
    if (selection_has_locked(e)) {
        set_status(e, false, "Selection is locked; press L to unlock");
        return;
    }

    if (target.kind == SEL_WALL) {
        int edges = sel_count_kind(&e->selection, SEL_WALL);
        bool only_walls = edges == sel_count(&e->selection);
        if (only_walls && !selection_walls_whole_shape(e)) {
            begin_reshape(e, target.index, world);
            if (edges == 1) set_status(e, false, "Edge selected");
            else set_status(e, false, "%d edges selected", edges);
            return;
        }
        Vec2 anchor;
        if (!primary_anchor(e, &anchor)) return;
        begin_move(e, world, anchor);
        if (edges == sel_count(&e->selection)) {
            set_status(e, false, "%d edges selected", edges);
        } else {
            set_status(e, false, "%d objects selected", sel_count(&e->selection));
        }
        return;
    }

    if (target.kind == SEL_DOOR) {
        int door_index = target.index;
        Door* d = &e->level.doors[door_index];
        const Wall* w = level_wall_by_id_const(&e->level, d->wall);
        if (!w) return;
        float len = wall_length(w);
        if (len <= 0.0001f) return;
        Vec2 a, b;
        level_door_span(&e->level, d, &a, &b);
        float da = screen_dist(mouse, world_to_screen(e, a));
        float db = screen_dist(mouse, world_to_screen(e, b));
        float half = d->width / (2.0f * len);
        if (da <= DRAG_END_PX) {
            e->gesture.kind = GESTURE_DOOR_RESIZE;
            e->gesture.fixed_t = d->t + half;
        } else if (db <= DRAG_END_PX) {
            e->gesture.kind = GESTURE_DOOR_RESIZE;
            e->gesture.fixed_t = d->t - half;
        } else if (sel_count(&e->selection) > 1) {
            Vec2 anchor;
            if (!primary_anchor(e, &anchor)) return;
            begin_move(e, world, anchor);
            set_status(e, false, "%d objects selected", sel_count(&e->selection));
            return;
        } else {
            e->gesture.kind = GESTURE_DOOR_SLIDE;
        }
        e->gesture.object_index = door_index;
        e->gesture.moved = false;
        set_status(e, false, "Door %d selected", door_index + 1);
        return;
    }

    if (target.kind == SEL_STAIRWELL && !in_group) {
        int kind = 0;
        int elem = 0;
        int edge = stairwell_edge_at(e, target.index, mouse, &kind, &elem);
        if (edge != STAIR_EDGE_NONE) {
            begin_stairwell_resize(e, target.index, kind, elem, edge, world,
                                   mouse);
            return;
        }
    }

    if (target.kind == SEL_STAIRS && !in_group) {
        int edge = stair_edge_at(e, target.index, mouse);
        if (edge != STAIR_EDGE_NONE) {
            begin_stairs_resize(e, target.index, edge, world);
            return;
        }
    }

    Vec2 anchor;
    if (!primary_anchor(e, &anchor)) return;
    begin_move(e, world, anchor);
    set_status(e, false, "%s selected",
               target.kind == SEL_LABEL ? "Label"
               : target.kind == SEL_STAIRWELL ? "Stairwell"
                                              : "Stairs");
}

static void begin_wall_click(Editor* e, Vec2 world, ImVec2 mouse) {
    Gesture* g = &e->gesture;
    if (g->kind != GESTURE_CHAIN) {
        cancel_gesture(e);
        sel_clear(e);
        ShapeId shape = level_add_shape(&e->level);
        if (shape == 0) {
            set_status(e, true, "Could not start a shape: level is full");
            return;
        }
        g = &e->gesture;
        g->kind = GESTURE_CHAIN;
        g->shape = shape;
        g->point_count = 1;
        g->pts[0] = draw_snap_point(e, world);
        g->wall_count = 0;
        set_status(e, false, "Shape started");
        return;
    }
    ImVec2 first = world_to_screen(e, g->pts[0]);
    if (g->point_count >= 3 && screen_dist(mouse, first) <= CLOSE_TOL_PX) {
        close_wall_chain(e, false);
        return;
    }
    Vec2 next = draw_snap_line_point(e, g->pts[g->point_count - 1], world);
    if (v2_equal(next, g->pts[g->point_count - 1], 0.0001f)) {
        set_status(e, false, "Click farther from the last point");
        return;
    }
    int wall = level_add_wall_to_shape(&e->level, g->shape,
                                       g->pts[g->point_count - 1], next);
    if (wall < 0) {
        set_status(e, true, "Could not add wall (capacity or invalid segment)");
        return;
    }
    g->wall_count++;
    g->pts[g->point_count++] = next;
    /* A line chain that has returned to its start is a closed room without
       requiring the explicit first-point click or Enter. */
    if (level_close_shape(&e->level, g->shape)) {
        cancel_gesture(e);
        commit(e, "Shape closed");
        auto_select_after_action(e);
        return;
    }
    commit(e, "Wall added");
}

static void begin_label_click(Editor* e, Vec2 world) {
    Vec2 p = draw_snap_point(e, world);
    int idx = level_add_label(&e->level, p, "Label", e->label_size);
    if (idx < 0) {
        set_status(e, true, "Could not add label: level is full");
        return;
    }
    sel_only(e, SEL_LABEL, idx);
    e->focus_label_input = true;
    commit(e, "Label added");
    auto_select_after_action(e);
}

/* A Line press either continues an open chain or waits for the release so a
   plain drag stays a no-op. */
static void line_press(Editor* e, Vec2 world, ImVec2 mouse) {
    Gesture* g = &e->gesture;
    bool had_chain = g->kind == GESTURE_CHAIN;

    if (!had_chain) cancel_gesture(e);
    g = &e->gesture;
    g->kind = GESTURE_LINE_PENDING;
    g->press_world = world;
    g->cur_world = world;
    g->press_screen = v2(mouse.x, mouse.y);
    g->moved = false;
    g->chain_active = had_chain;
    set_status(e, false, had_chain ? "Press" : "Press: click draws");
}

/* The wall under the pointer answers. A click places a white door centred on
   the projected point. No marquee and no menu. */
static void begin_door_click(Editor* e, Vec2 world) {
    int wall = -1;
    float t = 0.0f;
    if (!door_hover(e, world, &wall, &t)) {
        set_status(e, false, "Hover a wall to place a door");
        return;
    }
    int idx = level_add_door(&e->level, e->level.walls[wall].id, t, e->door_width);
    if (idx < 0) {
        set_status(e, true, "Could not add the door: level is full");
        return;
    }
    sel_only(e, SEL_DOOR, idx);
    commit(e, "Door added");
    auto_select_after_action(e);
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
        switch (e->tool) {
            case TOOL_SELECT: begin_select(e, world, io->MousePos); break;
            case TOOL_LINE: line_press(e, world, io->MousePos); break;
            case TOOL_RECT: begin_rect_drag(e, world, io->MousePos); break;
            case TOOL_DOOR: begin_door_click(e, world); break;
            case TOOL_STAIRS: begin_stairs_drag(e, world, io->MousePos); break;
            case TOOL_LABEL: begin_label_click(e, world); break;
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

static bool floor_check_rect(const Editor* e, int index, ImVec2* out_min,
                            ImVec2* out_max) {
    ImVec2 a, b;
    if (!floor_tab_rect(e, index, &a, &b)) return false;
    float cy = (a.y + b.y) * 0.5f;
    *out_min = (ImVec2){ a.x - FLOOR_CHECK_GAP - FLOOR_CHECK_W,
                         cy - FLOOR_CHECK_W * 0.5f };
    *out_max = (ImVec2){ a.x - FLOOR_CHECK_GAP,
                         cy + FLOOR_CHECK_W * 0.5f };
    return true;
}

static int floor_check_at(const Editor* e, ImVec2 p) {
    for (int i = 0; i < e->floor_count; i++) {
        ImVec2 a, b;
        if (!floor_check_rect(e, i, &a, &b)) continue;
        if (p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y) return i;
    }
    return -1;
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
    int check_hover = have_pointer && (!e->play_mode || e->view_3d)
                          ? floor_check_at(e, mouse)
                          : -1;
    ImFont* font = igGetFont();
    bool crossfading = e->play_mode && !e->view_manual_floor &&
                       !e->view_3d && e->player_floor >= 0;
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

        ImVec2 ca, cb;
        if (e->play_mode && !e->view_3d) continue;
        if (!floor_check_rect(e, i, &ca, &cb)) continue;
        bool checked = e->view_3d ? !e->view3d_floor_hidden[i]
                                  : e->onion_floor == i;
        bool check_lit = checked || i == check_hover;
        ImU32 box_fill = checked ? col32a(ACCENT_UI, 230)
                                 : col32a(0x0d0f12, 210);
        ImU32 box_border = checked ? col32(ACCENT_COL)
                                   : (check_lit ? col32(0x8b9097)
                                                : col32(0x3a4048));
        ImDrawList_AddRectFilled(dl, ca, cb, box_fill);
        ImDrawList_AddRectEx(dl, ca, cb, box_border, 3.0f, 1.0f, 0);
        if (checked) {
            ImVec2 c0 = { ca.x + 4.0f, ca.y + 9.0f };
            ImVec2 c1 = { ca.x + 7.0f, ca.y + 13.0f };
            ImVec2 c2 = { ca.x + 14.0f, ca.y + 5.0f };
            ImDrawList_AddLineEx(dl, c0, c1, col32(0xf3f3f3), 2.2f, 0);
            ImDrawList_AddLineEx(dl, c1, c2, col32(0xf3f3f3), 2.2f, 0);
        }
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
static EDITOR_UNUSED void draw_play_floors_crossfade(Editor* e) {
    bool crossfading = e->play_mode && !e->view_manual_floor &&
                       e->player_floor >= 0 && e->floor_count > 1;
    float view_z = current_view_z(e);
    int f_lo = (int)floorf(view_z);
    if (f_lo < 0) f_lo = 0;
    if (f_lo > e->floor_count - 1) f_lo = e->floor_count - 1;
    int f_hi = f_lo + 1;
    if (f_hi > e->floor_count - 1) f_hi = e->floor_count - 1;
    float frac = f_lo == f_hi ? 0.0f : clampf(view_z - (float)f_lo, 0.0f, 1.0f);
    if (frac <= 0.001f) {
        const Level* lv = level_for_floor_const(e, f_lo);
        if (lv) {
            draw_stairs_level(e, lv, 1.0f);
            draw_walls_level(e, lv, 1.0f);
            draw_doors_level(e, lv, 1.0f);
            draw_labels_level(e, lv, 1.0f);
        }
    } else {
        const Level* lo = level_for_floor_const(e, f_lo);
        const Level* hi = level_for_floor_const(e, f_hi);
        if (lo) {
            draw_stairs_level(e, lo, 1.0f - frac);
            draw_walls_level(e, lo, 1.0f - frac);
            draw_doors_level(e, lo, 1.0f - frac);
            draw_labels_level(e, lo, 1.0f - frac);
        }
        if (hi) {
            draw_stairs_level(e, hi, frac);
            draw_walls_level(e, hi, frac);
            draw_doors_level(e, hi, frac);
            draw_labels_level(e, hi, frac);
        }
    }
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            const Stairwell* sw = &lv->stairwells[i];
            int ref = sw_ref(f, i);
            bool active = crossfading && ref == e->player_sw_ref;
            bool spans = sw->low_floor <= f_hi && sw->high_floor >= f_lo;
            if (!spans && !active) continue;
            float alpha = 1.0f;
            if (!active) {
                float dist = 0.0f;
                if (view_z < (float)sw->low_floor) {
                    dist = (float)sw->low_floor - view_z;
                } else if (view_z > (float)sw->high_floor) {
                    dist = view_z - (float)sw->high_floor;
                }
                alpha = clampf(1.0f - dist, 0.0f, 1.0f);
            }
            draw_stairwell(e, sw, alpha, false, e->play_debug);
        }
    }
}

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

static bool floor_hidden_3d(const Editor* e, int floor) {
    return floor >= 0 && floor < FLOOR_MAX && e->view3d_floor_hidden[floor];
}

static bool project3d(const View3DBasis* b, Vec3 p, ImVec2* out) {
    Vec2 s;
    if (!view3d_project_point(b, p, &s, NULL)) return false;
    *out = (ImVec2){ s.x, s.y };
    return true;
}

static void line3d(ImDrawList* dl, const View3DBasis* b, Vec3 a, Vec3 c,
                   ImU32 col, float thickness) {
    Vec2 sa, sb;
    if (!view3d_clip_segment(b, a, c, &sa, &sb, NULL)) return;
    ImDrawList_AddLineEx(dl, (ImVec2){ sa.x, sa.y }, (ImVec2){ sb.x, sb.y },
                         col, thickness, 0);
}

static int poly3d_depth_cmp(const void* pa, const void* pb) {
    const Poly3D* a = (const Poly3D*)pa;
    const Poly3D* b = (const Poly3D*)pb;
    if (a->depth > b->depth) return -1;
    if (a->depth < b->depth) return 1;
    return 0;
}

static void poly3d_add(Poly3D* polys, int* count, int max,
                       const View3DBasis* b, const Vec3* world, int wc,
                       ImU32 fill, ImU32 edge, float edge_px) {
    if (*count >= max) return;
    Vec2 screen[8];
    if (wc > 8) wc = 8;
    int n = view3d_clip_poly(b, world, wc, screen, 8, &polys[*count].depth);
    if (n < 3) return;
    Poly3D* p = &polys[*count];
    p->count = n;
    for (int i = 0; i < n; i++) {
        p->pts[i] = (ImVec2){ screen[i].x, screen[i].y };
    }
    p->fill = fill;
    p->edge = edge;
    p->edge_px = edge_px;
    (*count)++;
}

static void draw_polys3d(ImDrawList* dl, Poly3D* polys, int count) {
    if (count <= 0) return;
    qsort(polys, (size_t)count, sizeof polys[0], poly3d_depth_cmp);
    for (int i = 0; i < count; i++) {
        const Poly3D* p = &polys[i];
        if (p->fill != 0) {
            ImDrawList_AddConvexPolyFilled(dl, p->pts, p->count, p->fill, 0);
        }
        if (p->edge != 0) {
            ImDrawList_AddPolyline(dl, p->pts, p->count, p->edge, p->edge_px,
                                   ImDrawFlags_Closed);
        }
    }
}

typedef struct {
    Vec3 pts[ROUTE3D_MAX];
    unsigned rgb[ROUTE3D_MAX];
    int count;
} Route3D;

static void collect_route_3d(const Editor* e, Route3D* route) {
    route->count = 0;
    if (!e->play_mode || e->player_floor < 0) return;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return;
    int n = 0;
    if (e->player_moving && e->player_path_count > 0) {
        route->pts[n++] = v3(owner->player_pos.x, owner->player_pos.y,
                             e->player_z);
        for (int i = e->player_path_index; i < e->player_path_count &&
                                         n < ROUTE3D_MAX;
             i++) {
            route->pts[n++] = v3(e->player_path[i].x, e->player_path[i].y,
                                 e->player_path_z[i]);
        }
    } else if (!e->player_moving && e->preview_count > 0) {
        route->pts[n++] = v3(owner->player_pos.x, owner->player_pos.y,
                             e->player_z);
        for (int i = 0; i < e->preview_count && n < ROUTE3D_MAX; i++) {
            route->pts[n++] = v3(e->preview_path[i].x, e->preview_path[i].y,
                                 e->preview_z[i]);
        }
    }
    if (n < 2) return;
    int target[ROUTE3D_MAX];
    int wp = 0;
    for (int i = 0; i < n; i++) {
        target[i] = wp < e->player_waypoint_count ? wp : -1;
        if (wp < e->player_waypoint_count) {
            int fl = floor_of_z(e, route->pts[i].z);
            if (e->player_waypoint_floors[wp] == fl &&
                fabsf(e->player_waypoint_z[wp] - route->pts[i].z) < 0.75f &&
                v2_dist(v3_xy(route->pts[i]), e->player_waypoints[wp]) <=
                    2.5f) {
                wp++;
            }
        }
    }
    route->count = n;
    for (int i = 0; i + 1 < n; i++) {
        int t = target[i + 1];
        route->rgb[i] = t >= 0 ? e->player_waypoint_colors[t] : 0x7df0aa;
    }
}

static void draw_route_segment3d(ImDrawList* dl, const View3DBasis* b,
                                 Vec3 a, Vec3 c, unsigned rgb, float lift,
                                 float glow_px, unsigned glow_a,
                                 float core_px, unsigned core_a) {
    a.z += lift;
    c.z += lift;
    Vec2 sa, sb;
    if (!view3d_clip_segment(b, a, c, &sa, &sb, NULL)) return;
    ImVec2 pa = { sa.x, sa.y };
    ImVec2 pb = { sb.x, sb.y };
    ImDrawList_AddLineEx(dl, pa, pb, col32a(rgb, glow_a), glow_px, 0);
    ImDrawList_AddLineEx(dl, pa, pb, col32a(rgb, core_a), core_px, 0);
}

static void draw_route_xray_3d(Editor* e, ImDrawList* dl,
                               const View3DBasis* b, const Route3D* r) {
    (void)e;
    for (int i = 0; i + 1 < r->count; i++) {
        Vec3 a = r->pts[i];
        Vec3 c = r->pts[i + 1];
        a.z += 0.03f;
        c.z += 0.03f;
        line3d(dl, b, a, c, col32a(r->rgb[i], 55), 2.0f);
    }
}

static EDITOR_UNUSED void draw_route_floor_3d(ImDrawList* dl, const View3DBasis* b,
                                const Route3D* r, int floor) {
    for (int i = 0; i + 1 < r->count; i++) {
        float mid = 0.5f * (r->pts[i].z + r->pts[i + 1].z);
        if (fabsf(mid - (float)floor) > 0.08f) continue;
        draw_route_segment3d(dl, b, r->pts[i], r->pts[i + 1], r->rgb[i], 0.03f,
                             5.0f, 80, 2.4f, 240);
    }
}

static EDITOR_UNUSED void draw_route_band_3d(ImDrawList* dl, const View3DBasis* b,
                               const Route3D* r, int floor) {
    for (int i = 0; i + 1 < r->count; i++) {
        float mid = 0.5f * (r->pts[i].z + r->pts[i + 1].z);
        if (mid <= (float)floor + 0.08f || mid > (float)(floor + 1) - 0.08f) {
            continue;
        }
        draw_route_segment3d(dl, b, r->pts[i], r->pts[i + 1], r->rgb[i], 0.04f,
                             5.5f, 95, 2.6f, 250);
    }
}

static void draw_ground_grid_3d(const Editor* e, ImDrawList* dl,
                                const View3DBasis* b) {
    if (!e->show_grid) return;
    Rect bounds = floor_set_bounds(e);
    float step = e->grid_size * 4.0f;
    if (step < 16.0f) step = 64.0f;
    ImU32 col = col32a(0x506070, 26);
    float x0 = floorf(bounds.min.x / step) * step;
    float y0 = floorf(bounds.min.y / step) * step;
    for (float x = x0; x <= bounds.max.x; x += step) {
        line3d(dl, b, v3(x, bounds.min.y, 0.0f),
               v3(x, bounds.max.y, 0.0f), col, 1.0f);
    }
    for (float y = y0; y <= bounds.max.y; y += step) {
        line3d(dl, b, v3(bounds.min.x, y, 0.0f),
               v3(bounds.max.x, y, 0.0f), col, 1.0f);
    }
}

static EDITOR_UNUSED void draw_floor_3d(Editor* e, ImDrawList* dl, const View3DBasis* b,
                          int floor) {
    if (floor_hidden_3d(e, floor)) return;
    const Level* lv = level_for_floor_const(e, floor);
    if (!lv) return;
    bool active = e->play_mode ? fabsf(current_view_z(e) - (float)floor) < 0.6f
                               : floor == e->floor_index;
    unsigned plane_alpha = (unsigned)(e->view3d_floor_alpha * 110.0f);
    Rect bb = level_bounds(lv);
    bb.min.x -= 12.0f;
    bb.min.y -= 12.0f;
    bb.max.x += 12.0f;
    bb.max.y += 12.0f;
    Vec3 plate[4] = {
        v3(bb.min.x, bb.min.y, (float)floor),
        v3(bb.max.x, bb.min.y, (float)floor),
        v3(bb.max.x, bb.max.y, (float)floor),
        v3(bb.min.x, bb.max.y, (float)floor),
    };
    Vec2 sp[VIEW3D_MAX_CLIP_VERTS];
    int pn = view3d_clip_poly(b, plate, 4, sp, VIEW3D_MAX_CLIP_VERTS, NULL);
    if (pn >= 3) {
        ImVec2 pts[VIEW3D_MAX_CLIP_VERTS];
        for (int i = 0; i < pn; i++) {
            pts[i] = (ImVec2){ sp[i].x, sp[i].y };
        }
        ImDrawList_AddConvexPolyFilled(dl, pts, pn,
                                       col32a(0x2a3442, plane_alpha), 0);
        ImDrawList_AddPolyline(dl, pts, pn,
                               col32a(active ? ACCENT_COL : WALL_COL,
                                      active ? 95 : 42),
                               1.0f, ImDrawFlags_Closed);
    }
    ImVec2 badge;
    if (project3d(b, v3(bb.min.x + 6.0f, bb.min.y + 6.0f, (float)floor),
                  &badge)) {
        ImDrawList_AddTextImFontPtrEx(dl, igGetFont(), 15.0f, badge,
                                      col32a(active ? ACCENT_COL : 0x9aa0a7,
                                             active ? 235 : 150),
                                      FLOOR_LABELS[floor], NULL, 0.0f, NULL);
    }
    /* Closed room fills. */
    for (int si = 0; si < lv->shape_count; si++) {
        const Shape* shape = &lv->shapes[si];
        if (!shape->closed) continue;
        Vec2 poly[VIEW3D_MAX_CLIP_VERTS];
        int n = level_shape_polygon(lv, shape->id, poly,
                                    VIEW3D_MAX_CLIP_VERTS);
        if (n < 3) continue;
        Vec3 wp[VIEW3D_MAX_CLIP_VERTS];
        for (int i = 0; i < n; i++) {
            wp[i] = v3(poly[i].x, poly[i].y, (float)floor);
        }
        Vec2 sp2[VIEW3D_MAX_CLIP_VERTS];
        int m = view3d_clip_poly(b, wp, n, sp2, VIEW3D_MAX_CLIP_VERTS, NULL);
        if (m < 3) continue;
        ImVec2 pts[VIEW3D_MAX_CLIP_VERTS];
        for (int i = 0; i < m; i++) pts[i] = (ImVec2){ sp2[i].x, sp2[i].y };
        ImDrawList_AddConcavePolyFilled(
            dl, pts, m,
            col32a(active ? 0x263242 : 0x1a202a,
                   (unsigned)(e->view3d_floor_alpha *
                              (active ? 255.0f : 180.0f))));
    }
    /* Legacy 2D stair footprints and treads. */
    for (int i = 0; i < lv->stairs_count; i++) {
        const Stairs* st = &lv->stairs[i];
        Rect r = level_stairs_rect(st);
        ImU32 scol = col32a(STAIR_COL, 70);
        line3d(dl, b, v3(r.min.x, r.min.y, (float)floor),
               v3(r.max.x, r.min.y, (float)floor), scol, 1.0f);
        line3d(dl, b, v3(r.max.x, r.min.y, (float)floor),
               v3(r.max.x, r.max.y, (float)floor), scol, 1.0f);
        line3d(dl, b, v3(r.max.x, r.max.y, (float)floor),
               v3(r.min.x, r.max.y, (float)floor), scol, 1.0f);
        line3d(dl, b, v3(r.min.x, r.max.y, (float)floor),
               v3(r.min.x, r.min.y, (float)floor), scol, 1.0f);
        bool horizontal = st->dir == STAIRS_H;
        float run = horizontal ? r.max.x - r.min.x : r.max.y - r.min.y;
        int steps = st->steps > 0 ? st->steps : 1;
        for (int k = 0; k <= steps; k++) {
            float t = (float)k / (float)steps;
            if (horizontal) {
                float x = r.min.x + run * t;
                line3d(dl, b, v3(x, r.min.y, (float)floor),
                       v3(x, r.max.y, (float)floor), scol, 1.0f);
            } else {
                float y = r.min.y + run * t;
                line3d(dl, b, v3(r.min.x, y, (float)floor),
                       v3(r.max.x, y, (float)floor), scol, 1.0f);
            }
        }
    }
    for (int i = 0; i < lv->wall_count; i++) {
        const Wall* w = &lv->walls[i];
        line3d(dl, b, v3(w->a.x, w->a.y, (float)floor),
               v3(w->b.x, w->b.y, (float)floor),
               col32a(WALL_COL, active ? 185 : 105),
               active ? 1.5f : 1.0f);
    }
    for (int i = 0; i < lv->door_count; i++) {
        const Door* d = &lv->doors[i];
        if (d->hidden) continue;
        Vec2 a, c;
        level_door_span(lv, d, &a, &c);
        line3d(dl, b, v3(a.x, a.y, (float)floor),
               v3(c.x, c.y, (float)floor),
               col32a(DOOR_WHITE_COL, active ? 235 : 140),
               active ? 2.6f : 1.8f);
    }
}

static EDITOR_UNUSED void draw_stairwells_band_3d(Editor* e, ImDrawList* dl,
                                    const View3DBasis* b, int band) {
    static Poly3D polys[POLY3D_MAX];
    int pn = 0;
    float f = (float)band;
    for (int lf = 0; lf < e->floor_count && lf < FLOOR_MAX; lf++) {
        const Level* lv = level_for_floor_const(e, lf);
        if (!lv) continue;
        for (int si = 0; si < lv->stairwell_count; si++) {
            const Stairwell* sw = &lv->stairwells[si];
            if (floor_hidden_3d(e, sw->low_floor) &&
                floor_hidden_3d(e, sw->high_floor)) {
                continue;
            }
            if (sw->high_floor <= band || sw->low_floor >= band + 1) continue;
            int ref = sw_ref(lf, si);
            bool hot = e->play_mode ? ref == e->player_sw_ref
                                    : sel_has(&e->selection, SEL_STAIRWELL,
                                              ref);
            for (int k = 0; k < sw->flight_count; k++) {
                const StairwellFlight* fl = &sw->flights[k];
                if (fl->z_low >= f + 1.0f - 1e-4f ||
                    fl->z_high <= f + 1e-4f) {
                    continue;
                }
                bool horizontal = stairwell_flight_is_horizontal(fl->dir);
                Rect r = fl->rect;
                float low = horizontal
                                ? (fl->dir == STAIR_CLIMB_EAST ? r.min.x
                                                               : r.max.x)
                                : (fl->dir == STAIR_CLIMB_NORTH ? r.max.y
                                                                : r.min.y);
                float high = horizontal
                                 ? (fl->dir == STAIR_CLIMB_EAST ? r.max.x
                                                                : r.min.x)
                                 : (fl->dir == STAIR_CLIMB_NORTH ? r.min.y
                                                                 : r.max.y);
                int steps = fl->steps;
                if (steps < 1) steps = 1;
                if (steps > 24) steps = 24;
                ImU32 riser = col32a(hot ? 0x4c5a6b : 0x3a4350, 215);
                ImU32 tread = col32a(hot ? 0x8ab8d8 : 0x6f7b8a, 230);
                ImU32 edge = col32a(hot ? ACCENT_COL : STAIR_COL, 235);
                for (int step = 0; step < steps; step++) {
                    float t0 = (float)step / (float)steps;
                    float t1 = (float)(step + 1) / (float)steps;
                    float z0 = lerpf(fl->z_low, fl->z_high, t0);
                    float z1 = lerpf(fl->z_low, fl->z_high, t1);
                    float mid = 0.5f * (z0 + z1);
                    if (mid <= f || mid > f + 1.0f) continue;
                    float c0 = lerpf(low, high, t0);
                    float c1 = lerpf(low, high, t1);
                    Vec3 riser_pts[4];
                    Vec3 tread_pts[4];
                    if (horizontal) {
                        riser_pts[0] = v3(c0, r.min.y, z0);
                        riser_pts[1] = v3(c0, r.max.y, z0);
                        riser_pts[2] = v3(c0, r.max.y, z1);
                        riser_pts[3] = v3(c0, r.min.y, z1);
                        tread_pts[0] = v3(c0, r.min.y, z1);
                        tread_pts[1] = v3(c1, r.min.y, z1);
                        tread_pts[2] = v3(c1, r.max.y, z1);
                        tread_pts[3] = v3(c0, r.max.y, z1);
                    } else {
                        riser_pts[0] = v3(r.min.x, c0, z0);
                        riser_pts[1] = v3(r.max.x, c0, z0);
                        riser_pts[2] = v3(r.max.x, c0, z1);
                        riser_pts[3] = v3(r.min.x, c0, z1);
                        tread_pts[0] = v3(r.min.x, c0, z1);
                        tread_pts[1] = v3(r.max.x, c0, z1);
                        tread_pts[2] = v3(r.max.x, c1, z1);
                        tread_pts[3] = v3(r.min.x, c1, z1);
                    }
                    poly3d_add(polys, &pn, POLY3D_MAX, b, riser_pts, 4, riser,
                               col32a(0x232a33, 180), 0.7f);
                    poly3d_add(polys, &pn, POLY3D_MAX, b, tread_pts, 4, tread,
                               edge, 1.0f);
                }
            }
            for (int k = 0; k < sw->landing_count; k++) {
                const StairwellLanding* ld = &sw->landings[k];
                if (ld->z <= f || ld->z > f + 1.0f) continue;
                Rect r = ld->rect;
                float z = ld->z;
                Vec3 top[4] = {
                    v3(r.min.x, r.min.y, z),
                    v3(r.max.x, r.min.y, z),
                    v3(r.max.x, r.max.y, z),
                    v3(r.min.x, r.max.y, z),
                };
                poly3d_add(polys, &pn, POLY3D_MAX, b, top, 4,
                           col32a(0x4b4a56, 225), col32a(0xffb86c, 230), 1.6f);
                float zb = z - 0.06f;
                Vec3 sides[4][4] = {
                    { v3(r.min.x, r.min.y, zb), v3(r.max.x, r.min.y, zb),
                      v3(r.max.x, r.min.y, z), v3(r.min.x, r.min.y, z) },
                    { v3(r.max.x, r.min.y, zb), v3(r.max.x, r.max.y, zb),
                      v3(r.max.x, r.max.y, z), v3(r.max.x, r.min.y, z) },
                    { v3(r.max.x, r.max.y, zb), v3(r.min.x, r.max.y, zb),
                      v3(r.min.x, r.max.y, z), v3(r.max.x, r.max.y, z) },
                    { v3(r.min.x, r.max.y, zb), v3(r.min.x, r.min.y, zb),
                      v3(r.min.x, r.min.y, z), v3(r.min.x, r.max.y, z) },
                };
                for (int side = 0; side < 4; side++) {
                    poly3d_add(polys, &pn, POLY3D_MAX, b, sides[side], 4,
                               col32a(0x282b34, 220), 0, 0.0f);
                }
            }
        }
    }
    draw_polys3d(dl, polys, pn);

    /* Sloped rails, landing labels, and floor-pair badges. */
    for (int lf = 0; lf < e->floor_count && lf < FLOOR_MAX; lf++) {
        const Level* lv = level_for_floor_const(e, lf);
        if (!lv) continue;
        for (int si = 0; si < lv->stairwell_count; si++) {
            const Stairwell* sw = &lv->stairwells[si];
            if (floor_hidden_3d(e, sw->low_floor) &&
                floor_hidden_3d(e, sw->high_floor)) {
                continue;
            }
            if (sw->high_floor <= band || sw->low_floor >= band + 1) continue;
            int ref = sw_ref(lf, si);
            bool hot = e->play_mode ? ref == e->player_sw_ref
                                    : sel_has(&e->selection, SEL_STAIRWELL,
                                              ref);
            for (int k = 0; k < sw->flight_count; k++) {
                const StairwellFlight* fl = &sw->flights[k];
                if (fl->z_low >= f + 1.0f - 1e-4f ||
                    fl->z_high <= f + 1e-4f) {
                    continue;
                }
                Rect r = fl->rect;
                float low = stairwell_flight_is_horizontal(fl->dir)
                                ? (fl->dir == STAIR_CLIMB_EAST ? r.min.x
                                                               : r.max.x)
                                : (fl->dir == STAIR_CLIMB_NORTH ? r.max.y
                                                                : r.min.y);
                float high = stairwell_flight_is_horizontal(fl->dir)
                                 ? (fl->dir == STAIR_CLIMB_EAST ? r.max.x
                                                                : r.min.x)
                                 : (fl->dir == STAIR_CLIMB_NORTH ? r.min.y
                                                                 : r.max.y);
                ImU32 rail = col32a(hot ? ACCENT_COL : STAIR_COL, 210);
                float rail_px = hot ? 2.4f : 2.0f;
                if (stairwell_flight_is_horizontal(fl->dir)) {
                    line3d(dl, b, v3(low, r.min.y, fl->z_low),
                           v3(high, r.min.y, fl->z_high), rail, rail_px);
                    line3d(dl, b, v3(low, r.max.y, fl->z_low),
                           v3(high, r.max.y, fl->z_high), rail, rail_px);
                } else {
                    line3d(dl, b, v3(r.min.x, low, fl->z_low),
                           v3(r.min.x, high, fl->z_high), rail, rail_px);
                    line3d(dl, b, v3(r.max.x, low, fl->z_low),
                           v3(r.max.x, high, fl->z_high), rail, rail_px);
                }
            }
            for (int k = 0; k < sw->landing_count; k++) {
                const StairwellLanding* ld = &sw->landings[k];
                if (ld->z <= f || ld->z > f + 1.0f) continue;
                ImVec2 p;
                if (project3d(b, v3(0.5f * (ld->rect.min.x + ld->rect.max.x),
                                    0.5f * (ld->rect.min.y + ld->rect.max.y),
                                    ld->z + 0.04f),
                              &p)) {
                    char label[16];
                    snprintf(label, sizeof label, "%.1fF", ld->z + 1.0f);
                    ImDrawList_AddTextImFontPtrEx(
                        dl, igGetFont(), 12.0f,
                        (ImVec2){ p.x - 10.0f, p.y - 6.0f },
                        col32a(0xffb86c, 235), label, NULL, 0.0f, NULL);
                }
            }
            if (!e->play_mode || e->play_debug) {
                Rect sb = stairwell_bounds(sw);
                ImVec2 p;
                if (project3d(b, v3(0.5f * (sb.min.x + sb.max.x),
                                    0.5f * (sb.min.y + sb.max.y),
                                    0.5f * (f + f + 1.0f)),
                              &p)) {
                    char pair[24];
                    snprintf(pair, sizeof pair, "%s<->%s",
                             FLOOR_LABELS[sw->low_floor],
                             FLOOR_LABELS[sw->high_floor]);
                    ImDrawList_AddTextImFontPtrEx(
                        dl, igGetFont(), 11.0f, (ImVec2){ p.x + 4.0f, p.y },
                        col32a(STAIR_FLIGHT_LINE_COL, 210), pair, NULL, 0.0f,
                        NULL);
                }
            }
        }
    }
}

static void draw_waypoint_3d(const Editor* e, ImDrawList* dl,
                             const View3DBasis* b, int i) {
    ImVec2 base, top;
    Vec3 p = v3(e->player_waypoints[i].x, e->player_waypoints[i].y,
                e->player_waypoint_z[i]);
    if (!project3d(b, p, &base) ||
        !project3d(b, v3(p.x, p.y, p.z + 0.10f), &top)) {
        return;
    }
    unsigned rgb = e->player_waypoint_colors[i];
    ImDrawList_AddLineEx(dl, base, top, col32a(rgb, 190), 1.6f, 0);
    const float half = 7.0f;
    ImDrawList_AddRectFilledEx(dl, (ImVec2){ top.x - half, top.y - half },
                               (ImVec2){ top.x + half, top.y + half },
                               col32a(rgb, 235), 0.0f, 0);
    ImDrawList_AddRectEx(dl, (ImVec2){ top.x - half - 1.0f, top.y - half - 1.0f },
                         (ImVec2){ top.x + half + 1.0f, top.y + half + 1.0f },
                         col32a(0xf8f8f2, 220), 0.0f, 1.2f, 0);
    char label[8];
    snprintf(label, sizeof label, "%d", i + 1);
    ImVec2 sz = ImFont_CalcTextSizeA(igGetFont(), 10.0f, FLT_MAX, 0.0f, label);
    ImDrawList_AddTextImFontPtrEx(
        dl, igGetFont(), 10.0f,
        (ImVec2){ top.x - sz.x * 0.5f, top.y - sz.y * 0.5f },
        col32(0x282a36), label, NULL, 0.0f, NULL);
}

static EDITOR_UNUSED bool z_on_floor_3d(float z, int floor) {
    return fabsf(z - (float)floor) <= 0.08f;
}

static EDITOR_UNUSED bool z_in_band_3d(float z, int band) {
    return z > (float)band + 0.08f && z <= (float)(band + 1) - 0.08f;
}

static float pixels_per_world_3d(const View3DBasis* b, Vec3 p) {
    ImVec2 a, c;
    if (!project3d(b, p, &a) ||
        !project3d(b, v3(p.x + 1.0f, p.y, p.z), &c)) {
        return 0.0f;
    }
    return screen_dist(a, c);
}

static void draw_player_ring_3d(const Editor* e, ImDrawList* dl,
                                const View3DBasis* b, unsigned alpha) {
    if (e->player_floor < 0) return;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return;
    Vec3 center = v3(owner->player_pos.x, owner->player_pos.y,
                     e->player_z + 0.015f);
    ImVec2 c;
    if (!project3d(b, center, &c)) return;
    float ps = pixels_per_world_3d(b, center);
    float radius = fmaxf(6.0f, 2.6f * ps);
    ImDrawList_AddCircleEx(dl, c, radius, col32a(0x8be9fd, alpha), 16, 1.0f,
                           0);
}

static EDITOR_UNUSED void draw_player_3d(const Editor* e, ImDrawList* dl,
                           const View3DBasis* b) {
    if (e->player_floor < 0) return;
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return;
    float heading = owner->player_heading;
    Vec2 pos = owner->player_pos;
    Vec2 fwd = v2(sinf(heading), -cosf(heading));
    float z = e->player_z + 0.03f;
    ImVec2 center, ahead;
    if (!project3d(b, v3(pos.x, pos.y, z), &center) ||
        !project3d(b, v3(pos.x + fwd.x, pos.y + fwd.y, z), &ahead)) {
        return;
    }
    float dir_len = screen_dist(center, ahead);
    ImVec2 sd = { 1.0f, 0.0f };
    if (dir_len > 0.01f) {
        sd.x = (ahead.x - center.x) / dir_len;
        sd.y = (ahead.y - center.y) / dir_len;
    }
    float ps = pixels_per_world_3d(b, v3(pos.x, pos.y, z));
    float size = clampf(3.0f * ps, 6.0f, 16.0f);
    ImVec2 side = { -sd.y * size * 0.55f, sd.x * size * 0.55f };
    ImVec2 tip = { center.x + sd.x * size, center.y + sd.y * size };
    ImVec2 base = { center.x - sd.x * size * 0.55f,
                    center.y - sd.y * size * 0.55f };
    ImVec2 tris[3] = {
        tip,
        { base.x + side.x, base.y + side.y },
        { base.x - side.x, base.y - side.y },
    };
    ImDrawList_AddConvexPolyFilled(dl, tris, 3, col32a(0xf3f3f3, 235), 0);
    ImDrawList_AddPolyline(dl, tris, 3, col32a(0x1e2028, 230), 1.4f,
                           ImDrawFlags_Closed);
    line3d(dl, b, v3(pos.x, pos.y, e->player_z),
           v3(pos.x, pos.y, e->player_z + 0.12f), col32a(0x8be9fd, 210),
           1.6f);
    draw_player_ring_3d(e, dl, b, 120);
}

static void draw_tag3d(ImDrawList* dl, ImVec2 anchor, const char* text,
                       ImU32 text_col) {
    ImVec2 sz = ImFont_CalcTextSizeA(igGetFont(), 11.0f, FLT_MAX, 0.0f, text);
    ImVec2 p0 = { anchor.x - 2.0f, anchor.y - sz.y - 3.0f };
    ImVec2 p1 = { p0.x + sz.x + 6.0f, p0.y + sz.y + 3.0f };
    ImDrawList_AddRectFilledEx(dl, p0, p1, col32a(0x101114, 210), 3.0f, 0);
    ImDrawList_AddRectEx(dl, p0, p1, col32a(0x3a4048, 210), 3.0f, 1.0f, 0);
    ImDrawList_AddTextImFontPtrEx(
        dl, igGetFont(), 11.0f, (ImVec2){ p0.x + 3.0f, p0.y + 1.0f },
        text_col, text, NULL, 0.0f, NULL);
}

static void draw_hover3d(const Editor* e, ImDrawList* dl,
                         const View3DBasis* b) {
    if (!e->play_mode || !e->hover3d_valid || e->view3d_orbit_active ||
        e->view3d_pan_active || e->view3d_dragged) {
        return;
    }
    const RouteEndpoint3D* ep = &e->hover3d_ep;
    if (ep->sw_ref >= 0) {
        ImVec2 p;
        if (!project3d(b, v3(ep->pos.x, ep->pos.y, ep->pos.z + 0.03f), &p)) {
            return;
        }
        float r = 7.0f;
        ImDrawList_AddQuadFilled(dl, (ImVec2){ p.x, p.y - r },
                                 (ImVec2){ p.x + r, p.y },
                                 (ImVec2){ p.x, p.y + r },
                                 (ImVec2){ p.x - r, p.y },
                                 col32a(0x8be9fd, 90));
        ImDrawList_AddQuadEx(dl, (ImVec2){ p.x, p.y - r },
                             (ImVec2){ p.x + r, p.y },
                             (ImVec2){ p.x, p.y + r },
                             (ImVec2){ p.x - r, p.y },
                             col32a(0x58d68d, 210), 2.0f, 0);
        char label[16];
        snprintf(label, sizeof label, "%.1fF", ep->pos.z + 1.0f);
        draw_tag3d(dl, (ImVec2){ p.x + 9.0f, p.y - 4.0f }, label,
                   col32(0x8be9fd));
        return;
    }
    float half = NAV_CELL_SIZE * 0.5f;
    Vec3 cell[4] = {
        v3(ep->pos.x - half, ep->pos.y - half, ep->pos.z + 0.02f),
        v3(ep->pos.x + half, ep->pos.y - half, ep->pos.z + 0.02f),
        v3(ep->pos.x + half, ep->pos.y + half, ep->pos.z + 0.02f),
        v3(ep->pos.x - half, ep->pos.y + half, ep->pos.z + 0.02f),
    };
    Vec2 sp[8];
    int n = view3d_clip_poly(b, cell, 4, sp, 8, NULL);
    if (n >= 3) {
        ImVec2 pts[8];
        for (int i = 0; i < n; i++) pts[i] = (ImVec2){ sp[i].x, sp[i].y };
        ImDrawList_AddConvexPolyFilled(dl, pts, n, col32a(0x2f8f5a, 70), 0);
        ImDrawList_AddPolyline(dl, pts, n, col32a(0x58d68d, 220), 1.8f,
                               ImDrawFlags_Closed);
        char label[8];
        snprintf(label, sizeof label, "%s",
                 FLOOR_LABELS[floor_of_z(e, ep->pos.z)]);
        draw_tag3d(dl, (ImVec2){ pts[0].x, pts[0].y - 4.0f }, label,
                   col32(0x58d68d));
    }
}

static bool pick_point_3d(Editor* e, const View3DBasis* b, ImVec2 mouse,
                          RouteEndpoint3D* out) {
    Vec2 screen = { mouse.x, mouse.y };
    Vec3 ro, rd;
    view3d_screen_ray(b, screen, &ro, &rd);
    ensure_nav(e);
    float best_t = FLT_MAX;
    bool found = false;
    RouteEndpoint3D best;
    /* Landings. */
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int si = 0; si < lv->stairwell_count; si++) {
            const Stairwell* sw = &lv->stairwells[si];
            if (floor_hidden_3d(e, sw->low_floor) &&
                floor_hidden_3d(e, sw->high_floor)) {
                continue;
            }
            for (int k = 0; k < sw->landing_count; k++) {
                const StairwellLanding* ld = &sw->landings[k];
                Vec2 xy;
                float t = 0.0f;
                if (!view3d_ray_plane_z(ro, rd, ld->z * b->floor_spacing,
                                        VIEW3D_NEAR_Z, &xy, &t)) {
                    continue;
                }
                Rect r = ld->rect;
                r.min.x -= 0.5f;
                r.min.y -= 0.5f;
                r.max.x += 0.5f;
                r.max.y += 0.5f;
                if (!rect_contains(r, xy) || t >= best_t) continue;
                RouteEndpoint3D ep;
                if (resolve_endpoint_3d(e, ld->z, xy, false, &ep)) {
                    best = ep;
                    best_t = t;
                    found = true;
                }
            }
        }
    }
    /* Exact sloped flights. */
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int si = 0; si < lv->stairwell_count; si++) {
            const Stairwell* sw = &lv->stairwells[si];
            if (floor_hidden_3d(e, sw->low_floor) &&
                floor_hidden_3d(e, sw->high_floor)) {
                continue;
            }
            for (int k = 0; k < sw->flight_count; k++) {
                const StairwellFlight* fl = &sw->flights[k];
                Vec2 dir = stairwell_flight_dir_vec(fl->dir);
                Vec2 xy;
                float zw = 0.0f;
                float t = 0.0f;
                if (!view3d_ray_sloped_rect(
                        ro, rd, fl->rect, dir, fl->z_low * b->floor_spacing,
                        fl->z_high * b->floor_spacing, VIEW3D_NEAR_Z, &xy,
                        &zw, &t)) {
                    continue;
                }
                if (t >= best_t) continue;
                RouteEndpoint3D ep;
                if (resolve_endpoint_3d(e, zw / b->floor_spacing, xy, false,
                                        &ep)) {
                    best = ep;
                    best_t = t;
                    found = true;
                }
            }
        }
    }
    /* Flat floor planes, top floor first. */
    for (int f = e->floor_count - 1; f >= 0; f--) {
        if (floor_hidden_3d(e, f)) continue;
        Vec2 xy;
        float t = 0.0f;
        if (!view3d_ray_plane_z(ro, rd, (float)f * b->floor_spacing,
                                VIEW3D_NEAR_Z, &xy, &t)) {
            continue;
        }
        if (t >= best_t) continue;
        RouteEndpoint3D ep;
        if (resolve_endpoint_3d(e, (float)f, xy, false, &ep)) {
            best = ep;
            best_t = t;
            found = true;
        }
    }
    if (found && out) *out = best;
    return found;
}

static void handle_canvas_input_3d(Editor* e, bool hovered,
                                   bool have_pointer) {
    ImGuiIO* io = igGetIO();
    if (e->modal != MODAL_NONE) return;
    e->cursor_valid = false;
    if (!have_pointer) {
        e->view3d_orbit_active = false;
        e->view3d_pan_active = false;
        e->view3d_dragged = false;
        e->hover3d_valid = false;
        return;
    }
    View3DBasis b;
    view3d_basis(&e->cam3d, e->canvas, &b);
    if (hovered && io->MouseWheel != 0.0f) {
        view3d_zoom(&e->cam3d, io->MouseWheel);
        return;
    }
    bool space = igIsKeyDown(ImGuiKey_Space);
    bool down0 = io->MouseDown[0];
    bool down1 = io->MouseDown[1];
    bool down2 = io->MouseDown[2];
    if (!e->view3d_orbit_active && !e->view3d_pan_active && hovered) {
        bool want_pan = down2 || (down1 && io->KeyShift) ||
                        (down0 && space && !e->play_mode);
        bool want_orbit = down1 || down0;
        if (want_pan || want_orbit) {
            e->view3d_press_screen = v2(io->MousePos.x, io->MousePos.y);
            e->view3d_dragged = false;
            e->view3d_click_double =
                down0 && (io->MouseDoubleClicked[0] != false);
            if (want_pan) {
                e->view3d_pan_active = true;
                e->view3d_pan_vertical = down2 && io->KeyShift;
                e->view3d_button = down2 ? 2 : (down1 ? 1 : 0);
            } else {
                e->view3d_orbit_active = true;
                e->view3d_button = down1 ? 1 : 0;
            }
        }
    }
    if (e->view3d_orbit_active || e->view3d_pan_active) {
        bool held = e->view3d_button == 0
                        ? down0
                        : (e->view3d_button == 1 ? down1 : down2);
        if (held) {
            float moved = screen_dist(io->MousePos,
                                      v2_to_im(e->view3d_press_screen));
            if (moved >= DRAG_START_PX) e->view3d_dragged = true;
            float dx = io->MouseDelta.x;
            float dy = io->MouseDelta.y;
            if (e->view3d_pan_active) {
                if (e->view3d_pan_vertical) {
                    e->cam3d.target.z =
                        clampf(e->cam3d.target.z - dy * 0.01f, 0.0f,
                               (float)(e->floor_count > 1
                                           ? e->floor_count - 1
                                           : 0));
                } else {
                    view3d_pan(&e->cam3d, &b, dx, dy);
                }
            } else if (e->view3d_dragged) {
                view3d_orbit(&e->cam3d, dx, dy);
            }
        } else {
            bool was_click = !e->view3d_dragged;
            int button = e->view3d_button;
            e->view3d_orbit_active = false;
            e->view3d_pan_active = false;
            e->view3d_dragged = false;
            if (was_click && e->play_mode && button == 0) {
                if (e->paused) {
                    set_status(e, false, "Paused; press Space to resume");
                } else {
                    RouteEndpoint3D ep;
                    view3d_basis(&e->cam3d, e->canvas, &b);
                    if (pick_point_3d(e, &b, io->MousePos, &ep)) {
                        player_click_endpoint_3d(
                            e, ep, e->view3d_click_double);
                    }
                }
            }
        }
    }
    e->hover3d_valid = false;
    if (e->play_mode && hovered && !e->view3d_orbit_active &&
        !e->view3d_pan_active && !e->view3d_dragged) {
        RouteEndpoint3D ep;
        if (pick_point_3d(e, &b, io->MousePos, &ep)) {
            e->hover3d_valid = true;
            e->hover3d_ep = ep;
        }
    }
}

static void view3d_pill_rect(const Editor* e, ImVec2* pmin, ImVec2* pmax) {
    *pmin = (ImVec2){ e->canvas.min.x + 10.0f, e->canvas.min.y + 8.0f };
    *pmax = (ImVec2){ pmin->x + 74.0f, pmin->y + 22.0f };
}

static void view3d_controls_rect(const Editor* e, ImVec2* pmin,
                                 ImVec2* pmax) {
    *pmin = (ImVec2){ e->canvas.min.x + 8.0f, e->canvas.min.y + 36.0f };
    *pmax = (ImVec2){ pmin->x + 226.0f, pmin->y + 140.0f };
}

static bool im_rect_has(ImVec2 a, ImVec2 b, ImVec2 p) {
    return p.x >= a.x && p.x <= b.x && p.y >= a.y && p.y <= b.y;
}

static void draw_view3d_hud(Editor* e, ImVec2 mouse, bool have_pointer) {
    (void)mouse;
    (void)have_pointer;
    ImDrawList* dl = igGetWindowDrawList();
    ImVec2 pmin, pmax;
    view3d_pill_rect(e, &pmin, &pmax);
    float mid = (pmin.x + pmax.x) * 0.5f;
    ImDrawList_AddRectFilledEx(dl, pmin, pmax, col32a(0x16181c, 220), 4.0f,
                               0);
    ImDrawList_AddRectEx(dl, pmin, pmax, col32a(0x5aa0c8, 180), 4.0f, 1.0f, 0);
    ImVec2 hi_min = e->view_3d ? (ImVec2){ mid, pmin.y } : pmin;
    ImVec2 hi_max = e->view_3d ? pmax : (ImVec2){ mid, pmax.y };
    ImDrawList_AddRectFilledEx(dl, hi_min, hi_max, col32a(ACCENT_UI, 220),
                               4.0f, 0);
    ImFont* font = igGetFont();
    ImDrawList_AddTextImFontPtrEx(
        dl, font, 13.0f, (ImVec2){ pmin.x + 11.0f, pmin.y + 4.0f },
        col32a(0xf3f3f3, e->view_3d ? 150 : 245), "2D", NULL, 0.0f, NULL);
    ImDrawList_AddTextImFontPtrEx(
        dl, font, 13.0f, (ImVec2){ mid + 11.0f, pmin.y + 4.0f },
        col32a(0xf3f3f3, e->view_3d ? 245 : 150), "3D", NULL, 0.0f, NULL);
    if (!e->view_3d) return;
    ImVec2 cmin, cmax;
    view3d_controls_rect(e, &cmin, &cmax);
    ImDrawList_AddRectFilledEx(dl, cmin, cmax, col32a(0x101114, 210), 4.0f,
                               0);
    ImDrawList_AddRectEx(dl, cmin, cmax, col32a(0x2a2e34, 230), 4.0f, 1.0f, 0);
    igSetCursorScreenPos((ImVec2){ cmin.x + 8.0f, cmin.y + 6.0f });
    igBeginGroup();
    igPushItemWidth(92.0f);
    igSliderFloatEx("Spacing##3d", &e->cam3d.floor_spacing,
                    VIEW3D_SPACING_MIN, VIEW3D_SPACING_MAX, "%.0f", 0);
    igSliderFloatEx("Floor opacity##3d", &e->view3d_floor_alpha, 0.15f, 1.00f,
                    "%.2f", 0);
    igSliderFloatEx("Wall height##3d", &e->wall_height_frac, 0.30f, 1.00f,
                    "%.2f", 0);
    igPopItemWidth();
    if (igButtonEx("Fit", (ImVec2){ 64.0f, 20.0f })) fit_camera_3d(e);
    igSameLineEx(0.0f, 6.0f);
    if (igButtonEx("Reset", (ImVec2){ 64.0f, 20.0f })) {
        view3d_reset_angles(&e->cam3d);
    }
    igEndGroup();
}

static void draw_canvas_3d(Editor* e) {
    ImDrawList* dl = igGetWindowDrawList();
    View3DBasis b;
    view3d_basis(&e->cam3d, e->canvas, &b);
    draw_ground_grid_3d(e, dl, &b);
    static Route3D route;
    collect_route_3d(e, &route);
    draw_route_xray_3d(e, dl, &b, &route);
    /* Floor badges. */
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        if (floor_hidden_3d(e, f)) continue;
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        Rect bb = level_bounds(lv);
        ImVec2 p;
        bool active = e->play_mode
                          ? fabsf(current_view_z(e) - (float)f) < 0.6f
                          : f == e->floor_index;
        if (project3d(&b, v3(bb.min.x - 6.0f, bb.min.y - 6.0f, (float)f),
                      &p)) {
            ImDrawList_AddTextImFontPtrEx(
                dl, igGetFont(), 15.0f, p,
                col32a(active ? ACCENT_COL : 0x9aa0a7, active ? 235 : 150),
                FLOOR_LABELS[f], NULL, 0.0f, NULL);
        }
    }
    /* Landing labels and stairwell pair badges. */
    for (int lf = 0; lf < e->floor_count && lf < FLOOR_MAX; lf++) {
        const Level* lv = level_for_floor_const(e, lf);
        if (!lv) continue;
        for (int si = 0; si < lv->stairwell_count; si++) {
            const Stairwell* sw = &lv->stairwells[si];
            if (floor_hidden_3d(e, sw->low_floor) &&
                floor_hidden_3d(e, sw->high_floor)) {
                continue;
            }
            for (int k = 0; k < sw->landing_count; k++) {
                const StairwellLanding* ld = &sw->landings[k];
                ImVec2 p;
                if (!project3d(&b, v3(0.5f * (ld->rect.min.x + ld->rect.max.x),
                                      0.5f * (ld->rect.min.y + ld->rect.max.y),
                                      ld->z + 0.04f),
                               &p)) {
                    continue;
                }
                char label[16];
                snprintf(label, sizeof label, "%.1fF", ld->z + 1.0f);
                ImDrawList_AddTextImFontPtrEx(
                    dl, igGetFont(), 12.0f, (ImVec2){ p.x - 10.0f, p.y - 6.0f },
                    col32a(0xffb86c, 235), label, NULL, 0.0f, NULL);
            }
            if (!e->play_mode || e->play_debug) {
                Rect sb = stairwell_bounds(sw);
                ImVec2 p;
                if (project3d(&b, v3(0.5f * (sb.min.x + sb.max.x),
                                    0.5f * (sb.min.y + sb.max.y),
                                    0.5f * (sw->low_floor + sw->high_floor)),
                              &p)) {
                    char pair[24];
                    snprintf(pair, sizeof pair, "%s<->%s",
                             FLOOR_LABELS[sw->low_floor],
                             FLOOR_LABELS[sw->high_floor]);
                    ImDrawList_AddTextImFontPtrEx(
                        dl, igGetFont(), 11.0f, (ImVec2){ p.x + 4.0f, p.y },
                        col32a(STAIR_FLIGHT_LINE_COL, 210), pair, NULL, 0.0f,
                        NULL);
                }
            }
        }
    }
    for (int i = 0; i < e->player_waypoint_count; i++) {
        if (!floor_hidden_3d(e, e->player_waypoint_floors[i])) {
            draw_waypoint_3d(e, dl, &b, i);
        }
    }
    if (e->player_floor >= 0) {
        draw_player_ring_3d(e, dl, &b, 70);
    }
    if (e->play_mode && e->hover3d_valid) {
        draw_hover3d(e, dl, &b);
    }
}

static void update_camera_3d(Editor* e, float dt) {
    if (!e->view_3d || !e->play_mode || !e->follow_player ||
        e->view3d_orbit_active || e->view3d_pan_active ||
        e->player_floor < 0) {
        return;
    }
    const Level* owner = level_for_floor_const(e, e->player_floor);
    if (!owner || !owner->player_present) return;
    Vec3 target = v3(owner->player_pos.x, owner->player_pos.y, e->player_z);
    float t = dt > 0.0f ? 1.0f - expf(-10.0f * dt) : 1.0f;
    e->cam3d.target.x = lerpf(e->cam3d.target.x, target.x, t);
    e->cam3d.target.y = lerpf(e->cam3d.target.y, target.y, t);
    e->cam3d.target.z = lerpf(e->cam3d.target.z, target.z, t);
}

/* GPU geometry replaces the old 2D stairwell pass, so keep its selection
   outline and corner handles in the ImDrawList overlay. */
static void draw_stairwell_selection_2d(Editor* e) {
    if (sel_count(&e->selection) <= 0) return;
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = col32(SELECT_COL);
    for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
        const Level* lv = level_for_floor_const(e, f);
        if (!lv) continue;
        for (int i = 0; i < lv->stairwell_count; i++) {
            if (!sel_has(&e->selection, SEL_STAIRWELL, sw_ref(f, i))) continue;
            Rect b = stairwell_bounds(&lv->stairwells[i]);
            ImVec2 pmin = world_to_screen(e, b.min);
            ImVec2 pmax = world_to_screen(e, b.max);
            ImDrawList_AddRectEx(dl, pmin, pmax, col, 0.0f, 2.0f, 0);
            float h = 4.0f;
            ImVec2 corners[4] = { pmin, { pmax.x, pmin.y }, pmax,
                                  { pmin.x, pmax.y } };
            for (int k = 0; k < 4; k++) {
                ImDrawList_AddRectFilledEx(
                    dl, (ImVec2){ corners[k].x - h, corners[k].y - h },
                    (ImVec2){ corners[k].x + h, corners[k].y + h }, col, 0.0f,
                    0);
            }
        }
    }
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
    igSetNextItemAllowOverlap();
    igInvisibleButton("##canvas_input",
                      (ImVec2){ e->canvas.max.x - e->canvas.min.x,
                                e->canvas.max.y - e->canvas.min.y },
                      0);
    bool hovered = have_pointer && igIsItemHovered(0);
    bool inside = have_pointer && rect_contains(e->canvas, v2(mouse.x, mouse.y));
    if (e->fit_pending) {
        if (e->view_3d) fit_camera_3d(e);
        else fit_camera(e);
        e->fit_pending = false;
    }

    ImVec2 pill_min, pill_max, ctl_min, ctl_max;
    view3d_pill_rect(e, &pill_min, &pill_max);
    view3d_controls_rect(e, &ctl_min, &ctl_max);
    bool over_pill = have_pointer && im_rect_has(pill_min, pill_max, mouse);
    bool over_controls = e->view_3d && have_pointer &&
                         im_rect_has(ctl_min, ctl_max, mouse);
    bool over_hud = over_pill || over_controls;
    if (over_pill && igIsMouseClicked(0)) {
        set_view_3d(e, !e->view_3d);
        over_controls = e->view_3d && have_pointer &&
                        im_rect_has(ctl_min, ctl_max, mouse);
        over_hud = true;
    }

    bool over_floors = false;
    if (have_pointer && e->floor_count > 1) {
        int check = (e->play_mode && !e->view_3d) ? -1
                                                   : floor_check_at(e, mouse);
        int tab = floor_tab_at(e, mouse);
        if (check >= 0) {
            over_floors = true;
            if (igIsMouseClicked(0)) {
                if (e->view_3d) {
                    e->view3d_floor_hidden[check] =
                        !e->view3d_floor_hidden[check];
                    e->hover3d_valid = false;
                    e->preview_count = 0;
                } else {
                    e->onion_floor = e->onion_floor == check ? -1 : check;
                }
            }
        } else if (tab >= 0) {
            over_floors = true;
            if (igIsMouseClicked(0)) {
                if (e->play_mode) e->view_manual_floor = true;
                enter_floor(e, tab);
                if (e->view_3d) {
                    e->cam3d.target.z = (float)e->floor_index;
                    e->cam3d.initialized = true;
                    e->follow_player = false;
                }
            }
        }
    }
    if (e->view_3d) {
        handle_canvas_input_3d(e, hovered && inside && !over_floors &&
                                      !over_hud,
                               have_pointer);
    } else {
        handle_canvas_input(e, hovered && inside && !over_floors && !over_hud,
                            have_pointer);
    }

    ImDrawList* dl = igGetWindowDrawList();
    if (e->view_3d) {
        draw_canvas_3d(e);
    } else {
        draw_grid(e);
        draw_image_onion(e);
        draw_nav_cells(e);
        draw_nav_hover(e);
        draw_shape_preview(e);
        draw_spans(e);
        draw_vertex_handles(e);
        if (e->tool == TOOL_DOOR && e->cursor_valid && !gesture_active(e)) {
            draw_door_ghost(e);
        }
        if (!e->play_mode) draw_labels(e);
        draw_player_path(e);
        draw_waypoints(e);
        draw_snap_indicator(e);

        if (have_pointer && e->gesture.kind == GESTURE_CHAIN) {
            draw_chain_preview(e, mouse);
        }
        draw_stairwell_selection_2d(e);
        draw_selection(e);
        draw_marquee(e);
    }
    draw_view3d_hud(e, mouse, have_pointer);
    draw_floor_selector(e, mouse, have_pointer);
    draw_status_strip(e);
    /* Frame rate sits in the top right corner of the canvas, away from the
       status strip, so it never moves while the status text changes. */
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
            igSeparator();
            bool has_marks = e->span_count > 0;
            if (igMenuItemEx("Delete##menu", "Del", false,
                             has_marks || sel_count(&e->selection) > 0)) {
                delete_selection(e);
            }
            if (igMenuItemEx("Deselect", "Esc", false,
                             has_marks || sel_count(&e->selection) > 0)) {
                sel_clear(e);
                span_clear(e);
            }
            if (igMenuItemEx("Select All", "Ctrl+A", false,
                             !e->play_mode &&
                                 (e->level.wall_count > 0 ||
                                  e->level.door_count > 0 ||
                                  e->level.label_count > 0 ||
                                  e->level.stairs_count > 0 ||
                                  visible_stairwell_count(e, e->floor_index) >
                                      0))) {
                select_all(e);
            }
            igSeparator();
            if (igMenuItemEx("Copy", "Ctrl+C", false,
                             sel_count(&e->selection) > 0)) {
                copy_selection(e);
            }
            if (igMenuItemEx("Paste", "Ctrl+V", false,
                             e->clipboard_has_content)) {
                paste_clipboard(e);
            }
            igEndMenu();
        }
        if (igBeginMenu("View")) {
            if (igMenuItemEx("Fit level", "F", false, true)) e->fit_pending = true;
            if (igMenuItemEx("Show grid##menu", "G", e->show_grid, true)) e->show_grid = !e->show_grid;
            if (igMenuItemEx("3D View", "V", e->view_3d, true)) {
                set_view_3d(e, !e->view_3d);
            }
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
    for (int i = 0; i < TOOL_COUNT; i++) {
        if (tool_button(e, (Tool)i)) switch_tool(e, (Tool)i);
    }

    /* The Q lock row is always present so the panel does not jump while the
       key is held; it lights up when the drawing tool will stay active. */
    bool locked = q_lock_held(e);
    igPushStyleColorImVec4(ImGuiCol_Text, v4c(locked ? ACCENT_COL : MUTED_COL, 1.0f));
    igTextUnformatted(locked ? "Q lock: on" : "Q lock: off");
    igPopStyleColorEx(1);

    igDummy((ImVec2){ 0.0f, 4.0f });
    heading("Tool options");

    static const float grid_sizes[4] = { 4.0f, 8.0f, 16.0f, 32.0f };
    int grid_index = 1;
    for (int i = 0; i < 4; i++) {
        if (fabsf(grid_sizes[i] - e->grid_size) < 0.01f) grid_index = i;
    }
    igSetNextItemWidth(88.0f);
    if (igCombo("Grid", &grid_index, "4\0" "8\0" "16\0" "32\0")) {
        e->grid_size = grid_sizes[grid_index];
    }
    igCheckbox("Snap", &e->snap);
    igSameLineEx(0.0f, 12.0f);
    igCheckbox("Show grid##panel", &e->show_grid);
    igCheckbox("Snap objects", &e->snap_objects);

    switch (e->tool) {
        case TOOL_LINE:
            igDummy((ImVec2){ 0.0f, 3.0f });
            small_note("Click to add a wall, then click the first point or press Enter to close the chain.");
            break;
        case TOOL_RECT:
            igDummy((ImVec2){ 0.0f, 3.0f });
            small_note("Drag a grid-aligned rectangle. Overlapping rectangles union; one that only touches or sits fully inside keeps its own outline.");
            break;
        case TOOL_DOOR:
            igDummy((ImVec2){ 0.0f, 3.0f });
            igSetNextItemWidth(84.0f);
            igSliderFloatEx("Door width", &e->door_width, DOOR_MIN_WIDTH, 200.0f,
                            "%.0f", 0);
            small_note("Hover a wall and click to place a white door at the panel width.");
            break;
        case TOOL_STAIRS: {
            igDummy((ImVec2){ 0.0f, 3.0f });
            if (e->floor_count < 2) {
                small_note("3D stairwells need a multi-floor level set. Open "
                           "the three-floor RE2 library set to draw one.");
                break;
            }
            float full = igGetContentRegionAvail().x;
            float half = (full - 6.0f) * 0.5f;
            if (dir_button("Preset", !e->stair_chain_mode, half)) {
                e->stair_chain_mode = false;
            }
            igSameLineEx(0.0f, 6.0f);
            if (dir_button("Chain", e->stair_chain_mode, half)) {
                e->stair_chain_mode = true;
            }
            igBeginDisabled(e->stair_draft.active);
            int from = e->stair_from_floor;
            if (from < 0) from = e->floor_index;
            if (from > e->floor_count - 1) from = e->floor_count - 1;
            char floor_items[64];
            floor_combo_items(floor_items, sizeof floor_items,
                              e->floor_count);
            int to = e->stair_to_floor;
            if (to <= from) to = from + 1;
            if (to > e->floor_count - 1) to = e->floor_count - 1;
            igSetNextItemWidth(78.0f);
            if (igCombo("From##stair", &from, floor_items)) {
                e->stair_from_floor = from;
                if (e->stair_to_floor <= from) {
                    e->stair_to_floor = from + 1;
                }
            }
            igSetNextItemWidth(78.0f);
            if (igCombo("To##stair", &to, floor_items)) {
                e->stair_to_floor = to;
                if (to <= from) e->stair_from_floor = to - 1;
                if (e->stair_from_floor < 0) e->stair_from_floor = 0;
            }
            igEndDisabled();
            if (!e->stair_chain_mode) {
                if (dir_button("Straight", e->stair_preset == STAIRWELL_STRAIGHT,
                               full)) {
                    e->stair_preset = STAIRWELL_STRAIGHT;
                }
                if (dir_button("L-Turn", e->stair_preset == STAIRWELL_L_TURN,
                               full)) {
                    e->stair_preset = STAIRWELL_L_TURN;
                }
                if (dir_button("U-Switchback",
                               e->stair_preset == STAIRWELL_U_TURN, full)) {
                    e->stair_preset = STAIRWELL_U_TURN;
                }
                int climb = (int)e->stair_climb;
                igSetNextItemWidth(104.0f);
                if (igCombo("Climb##stair", &climb, "North\0East\0South\0West\0")) {
                    e->stair_climb = (StairClimbDir)climb;
                }
                if (e->stair_preset != STAIRWELL_STRAIGHT) {
                    if (dir_button(e->stair_turn_right ? "Turn right (CW)"
                                                       : "Turn left (CCW)",
                                   true, full)) {
                        e->stair_turn_right = !e->stair_turn_right;
                    }
                }
            }
            igSetNextItemWidth(84.0f);
            igSliderInt("Steps##stair", &e->stair_well_steps, 4, 32);
            if (!e->stair_chain_mode) {
                igSetNextItemWidth(84.0f);
                igSliderFloatEx("Landing", &e->stair_landing_depth, 8.0f, 48.0f,
                                "%.0f", 0);
            }
            int fade = (int)e->stair_fade;
            igSetNextItemWidth(104.0f);
            if (igCombo("Falloff##stair", &fade, "Linear\0Ease in\0Ease out\0Smooth\0")) {
                e->stair_fade = (StairFade)fade;
            }
            igSetNextItemWidth(84.0f);
            igSliderFloatEx("Min##stair", &e->stair_min_alpha, 0.0f, 1.0f,
                            "%.2f", 0);
            igSetNextItemWidth(84.0f);
            igSliderFloatEx("Max##stair", &e->stair_max_alpha, 0.0f, 1.0f,
                            "%.2f", 0);
            if (e->stair_min_alpha > e->stair_max_alpha) {
                float swap = e->stair_min_alpha;
                e->stair_min_alpha = e->stair_max_alpha;
                e->stair_max_alpha = swap;
            }
            if (e->stair_chain_mode && e->stair_draft.active) {
                igTextColored(v4c(STAIR_FLIGHT_ENTRY_COL, 1.0f),
                              "Draft: %d flight%s", e->stair_draft.count,
                              e->stair_draft.count == 1 ? "" : "s");
                if (igButtonEx("Finish stairwell", (ImVec2){ -FLT_MIN, 24.0f })) {
                    finish_stair_draft(e);
                }
                if (igButtonEx("Cancel draft", (ImVec2){ -FLT_MIN, 22.0f })) {
                    cancel_stair_draft(e);
                    set_status(e, false, "Stairwell draft cancelled");
                }
            }
            small_note(e->stair_chain_mode
                           ? "Drag one flight at a time. Connecting landings and the elevation split are generated automatically; Enter finishes, Backspace removes."
                           : "Drag one box; the chosen layout generates every flight and intermediate landing.");
            break;
        }
        case TOOL_LABEL:
            igDummy((ImVec2){ 0.0f, 3.0f });
            igSetNextItemWidth(84.0f);
            igSliderFloatEx("Label size", &e->label_size, 8.0f, 48.0f, "%.1f", 0);
            small_note("Click the canvas to place a label, then type its text.");
            break;
        case TOOL_SELECT: {
            igDummy((ImVec2){ 0.0f, 3.0f });
            igCheckbox("Marquee next drag", &e->marquee_armed);
            int marquee_mode = (int)e->marquee_mode;
            igSetNextItemWidth(104.0f);
            if (igCombo("Mode##marquee", &marquee_mode, "Partial\0Full\0")) {
                e->marquee_mode = (MarqueeMode)marquee_mode;
                span_clear(e);
                set_status(e, false, e->marquee_mode == MARQUEE_FULL
                                         ? "Marquee selects whole objects"
                                         : "Marquee marks wall sections");
            }
            if (e->marquee_mode == MARQUEE_FULL) {
                small_note("Press M, then drag, to start a marquee from inside a shape. Full selects every wall and object the box touches as a whole.");
            } else {
                small_note("Press M, then drag, to start a marquee from inside a shape. A drag on empty canvas also starts one. Picks wall sections; press Delete to cut them.");
            }
            break;
        }
        case TOOL_COUNT:
        default:
            break;
    }
    igDummy((ImVec2){ 0.0f, 8.0f });
    heading("Grid display");
    igSetNextItemWidth(84.0f);
    igSliderFloatEx("Opacity##grid", &e->grid_alpha, 0.0f, 1.0f, "%.2f", 0);
    e->grid_alpha = clampf(e->grid_alpha, 0.0f, 1.0f);
    igColorEdit3("Grid colour", e->grid_color, ImGuiColorEditFlags_NoInputs);

    if (!e->play_mode) {
        igDummy((ImVec2){ 0.0f, 8.0f });
        heading("Image onion");
        if (e->image_onion_texture) {
            igCheckbox("Show image", &e->image_onion_on);
            igSetNextItemWidth(84.0f);
            igSliderFloatEx("Opacity##image_onion", &e->image_onion_alpha,
                            0.05f, 1.0f, "%.2f", 0);
            igCheckbox("Transform", &e->image_onion_edit);
            igSameLineEx(0.0f, 6.0f);
            if (igButtonEx("Reset", (ImVec2){ 56.0f, 0.0f })) {
                e->image_onion_offset = v2(0.0f, 0.0f);
                e->image_onion_scale = 1.0f;
                Rect base = image_onion_rect(e);
                e->image_onion_pivot =
                    v2((base.min.x + base.max.x) * 0.5f,
                       (base.min.y + base.max.y) * 0.5f);
                e->image_onion_pivot_custom = false;
                e->image_onion_dragging = false;
                e->image_onion_scaling = false;
                e->image_onion_pivot_dragging = false;
                set_status(e, false, "Image transform reset");
            }
            if (!e->image_onion_edit) {
                e->image_onion_dragging = false;
                e->image_onion_scaling = false;
                e->image_onion_pivot_dragging = false;
            }
            float offset[2] = { e->image_onion_offset.x,
                                e->image_onion_offset.y };
            igSetNextItemWidth(112.0f);
            if (igDragFloat2Ex("Move", offset, 1.0f, -20000.0f, 20000.0f,
                               "%.1f", 0)) {
                e->image_onion_offset = v2(offset[0], offset[1]);
            }
            float scale_edit = e->image_onion_scale;
            igSetNextItemWidth(84.0f);
            if (igSliderFloatEx("Scale", &scale_edit, 0.05f, 20.0f,
                                "%.2f", 0)) {
                scale_image_onion_about(e, image_onion_pivot_point(e),
                                        scale_edit / e->image_onion_scale);
            }
            if (e->image_onion_edit) {
                small_note("Drag the canvas to move; drag a corner to scale; the wheel scales around the cursor.");
            }
            char image_note[640];
            snprintf(image_note, sizeof image_note, "%s (%d x %d)",
                     path_leaf(e->image_onion_path), e->image_onion_w,
                     e->image_onion_h);
            small_note(image_note);
            if (igButtonEx("Replace image...", (ImVec2){ -FLT_MIN, 24.0f })) {
                e->request_modal = MODAL_IMAGE;
                e->modal_error[0] = '\0';
                if (e->image_onion_path[0]) {
                    snprintf(e->image_path_buf, sizeof e->image_path_buf, "%s",
                             e->image_onion_path);
                }
            }
            if (igButtonEx("Clear image", (ImVec2){ -FLT_MIN, 24.0f })) {
                release_image_onion(e);
                set_status(e, false, "Image onion cleared");
            }
        } else {
            if (igButtonEx("Load image...", (ImVec2){ -FLT_MIN, 24.0f })) {
                e->request_modal = MODAL_IMAGE;
                e->modal_error[0] = '\0';
                e->image_path_buf[0] = '\0';
            }
            small_note("Pick a PNG, JPEG, BMP, TGA, or GIF, or drop one on the window.");
        }
    }
    if (e->floor_count > 1 && !e->play_mode) {
        igDummy((ImVec2){ 0.0f, 8.0f });
        heading("Floor onion");
        if (e->onion_floor >= 0 && e->onion_floor < e->floor_count) {
            igText("Showing %s under %s", FLOOR_LABELS[e->onion_floor],
                   FLOOR_LABELS[e->floor_index]);
        } else {
            igTextDisabled("No floor checked");
        }
        igSetNextItemWidth(84.0f);
        igSliderFloatEx("Opacity##floor_onion", &e->onion_alpha, 0.05f, 1.0f,
                        "%.2f", 0);
        small_note("Check a box left of a floor tab to overlay that floor.");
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

static void object_delete_button(Editor* e) {
    igPushStyleColorImVec4(ImGuiCol_Button, v4c(0x4a2028, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonHovered, v4c(0x5c2832, 1.0f));
    igPushStyleColorImVec4(ImGuiCol_ButtonActive, v4c(0x6d303b, 1.0f));
    if (igButtonEx("Delete##object", (ImVec2){ -FLT_MIN, 28.0f })) delete_selection(e);
    igPopStyleColorEx(3);
}

static void inspector_edge(Editor* e, int idx) {
    if (idx < 0 || idx >= e->level.wall_count) return;
    const Wall* wall = &e->level.walls[idx];
    Shape* shape = level_shape_by_id(&e->level, wall->shape);
    if (!shape) return;
    int indices[LEVEL_MAX_WALLS];
    int walls = level_shape_wall_indices(&e->level, shape->id, indices,
                                         LEVEL_MAX_WALLS);
    int edge = 0;
    for (int i = 0; i < walls; i++) {
        if (indices[i] == idx) {
            edge = i + 1;
            break;
        }
    }
    heading("Wall shape");
    igText("Shape %u", (unsigned)shape->id);
    igText("%s", shape->closed ? "Closed" : "Open");
    igText("Walls %d", walls);
    igText("Edge %d of %d", edge, walls);
    igDummy((ImVec2){ 0.0f, 4.0f });
    object_delete_button(e);
}

static void inspector_door(Editor* e, int idx) {
    Door* d = &e->level.doors[idx];
    const Wall* w = level_wall_by_id_const(&e->level, d->wall);
    if (!w) return;
    float len = wall_length(w);
    heading("Door");
    igText("Door %d of %d", idx + 1, e->level.door_count);
    igText("Wall id %u", (unsigned)d->wall);

    float half = d->width / (2.0f * fmaxf(len, 0.0001f));
    float lo = half;
    float hi = 1.0f - half;
    if (hi < lo) { lo = hi = 0.5f; }
    float t = d->t;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Position", &t, lo, hi, "%.3f", 0)) {
        level_set_door_span(&e->level, idx, t, d->width);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Door position changed");

    float width = d->width;
    float wmax = fmaxf(len, DOOR_MIN_WIDTH);
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Width", &width, DOOR_MIN_WIDTH, wmax, "%.1f", 0)) {
        level_set_door_span(&e->level, idx, d->t, width);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Door width changed");
    igText("Thickness %.0f", DOOR_THICKNESS);
    object_delete_button(e);
}

static void inspector_label(Editor* e, int idx) {
    Label* label = &e->level.labels[idx];
    heading("Label");
    igText("Label %d of %d", idx + 1, e->level.label_count);
    if (!e->label_buf_ready) {
        snprintf(e->label_buf, sizeof e->label_buf, "%s", label->text);
        e->label_buf_ready = true;
    }
    if (e->focus_label_input) {
        igSetKeyboardFocusHere();
    }
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue;
    if (e->focus_label_input) flags |= ImGuiInputTextFlags_AutoSelectAll;
    igSetNextItemWidth(-FLT_MIN);
    bool enter = igInputText("Text", e->label_buf, sizeof e->label_buf, flags);
    bool deactivated = igIsItemDeactivatedAfterEdit();
    if (enter || deactivated) {
        level_set_label_text(&e->level, idx, e->label_buf);
        commit(e, "Label text changed");
    }
    e->focus_label_input = false;

    float size = label->size;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Size", &size, 8.0f, 48.0f, "%.0f", 0)) {
        level_set_label_size(&e->level, idx, size);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Label size changed");
    igText("Position %.1f, %.1f", label->pos.x, label->pos.y);
    object_delete_button(e);
}

static void inspector_stairs(Editor* e, int idx) {
    Stairs* s = &e->level.stairs[idx];
    heading("Stairs");
    igText("Stairs %d of %d", idx + 1, e->level.stairs_count);
    igTextDisabled("Direction");
    float dir_half = (igGetContentRegionAvail().x - 6.0f) * 0.5f;
    if (dir_button("Horizontal", s->dir == STAIRS_H, dir_half)) {
        level_set_stairs(&e->level, idx, STAIRS_H, s->steps);
        commit(e, "Stairs direction changed");
    }
    igSameLineEx(0.0f, 6.0f);
    if (dir_button("Vertical", s->dir == STAIRS_V, dir_half)) {
        level_set_stairs(&e->level, idx, STAIRS_V, s->steps);
        commit(e, "Stairs direction changed");
    }
    int steps = s->steps;
    igSetNextItemWidth(128.0f);
    if (igSliderInt("Steps##inspector", &steps, STAIR_MIN_STEPS, STAIR_MAX_STEPS)) {
        level_set_stairs(&e->level, idx, s->dir, steps);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Stairs step count changed");
    bool flip = s->bottom;
    if (igCheckbox("Flip##inspector", &flip)) {
        s->bottom = flip;
        commit(e, "Stairs flip changed");
    }
    int fade = (int)s->fade;
    igSetNextItemWidth(128.0f);
    if (igCombo("Falloff##inspector", &fade, "Linear\0Ease in\0Ease out\0Smooth\0")) {
        level_set_stairs_fade(&e->level, idx, (StairFade)fade, s->min_alpha,
                              s->max_alpha);
        commit(e, "Stairs falloff changed");
    }
    float min_alpha = s->min_alpha;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Min opacity", &min_alpha, 0.0f, 1.0f, "%.2f", 0)) {
        level_set_stairs_fade(&e->level, idx, s->fade, min_alpha, s->max_alpha);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Stairs opacity changed");
    float max_alpha = s->max_alpha;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Max opacity", &max_alpha, 0.0f, 1.0f, "%.2f", 0)) {
        level_set_stairs_fade(&e->level, idx, s->fade, s->min_alpha, max_alpha);
    }
    if (igIsItemDeactivatedAfterEdit()) commit(e, "Stairs opacity changed");
    igText("Width   %.1f", s->width);
    igText("Length  %.1f", s->length);
    igText("Position %.1f, %.1f", s->pos.x, s->pos.y);
    object_delete_button(e);
}

/* Builds a NUL-separated floor combo list for the inspector and tool panel. */
static void floor_combo_items(char* out, size_t cap, int floor_count) {
    size_t off = 0;
    if (cap == 0) return;
    out[0] = '\0';
    for (int i = 0; i < floor_count && i < FLOOR_MAX && off + 4 < cap; i++) {
        int n = snprintf(out + off, cap - off, "%s", FLOOR_LABELS[i]);
        if (n < 0) break;
        off += (size_t)n + 1;
    }
    if (off < cap) out[off] = '\0';
}

/* Moves a stairwell to another floor pair, rescaling its elevations and its
   owning Level. */
static void stairwell_change_floors(Editor* e, int ref, int new_low,
                                    int new_high) {
    int owner_floor = sw_ref_floor(ref);
    int idx = sw_ref_index(ref);
    Level* owner = level_for_floor(e, owner_floor);
    if (!owner || idx < 0 || idx >= owner->stairwell_count) return;
    if (new_low < 0) new_low = 0;
    if (new_low > e->floor_count - 2) new_low = e->floor_count - 2;
    if (new_high <= new_low) new_high = new_low + 1;
    if (new_high > e->floor_count - 1) new_high = e->floor_count - 1;
    Stairwell next = owner->stairwells[idx];
    int old_low = next.low_floor;
    int old_high = next.high_floor;
    if (new_low == old_low && new_high == old_high) return;
    float old_span = (float)(old_high - old_low);
    float new_span = (float)(new_high - new_low);
    for (int k = 0; k < next.flight_count; k++) {
        float fl = old_span > 0.0f
                       ? (next.flights[k].z_low - (float)old_low) / old_span
                       : 0.0f;
        float fh = old_span > 0.0f
                       ? (next.flights[k].z_high - (float)old_low) / old_span
                       : 0.0f;
        next.flights[k].z_low = (float)new_low + fl * new_span;
        next.flights[k].z_high = (float)new_low + fh * new_span;
    }
    for (int k = 0; k < next.landing_count; k++) {
        float f = old_span > 0.0f
                      ? (next.landings[k].z - (float)old_low) / old_span
                      : 0.0f;
        next.landings[k].z = (float)new_low + f * new_span;
    }
    next.low_floor = new_low;
    next.high_floor = new_high;
    if (!level_stairwell_valid(&next)) {
        set_status(e, true, "That floor pair would break the stairwell");
        return;
    }
    Level* dest = level_for_floor(e, new_low);
    if (!dest) {
        set_status(e, true, "Floor %s has no level file", FLOOR_LABELS[new_low]);
        return;
    }
    invalidate_stairwell_range(e, old_low, old_high);
    invalidate_stairwell_range(e, new_low, new_high);
    if (new_low == owner_floor) {
        level_set_stairwell(owner, idx, &next);
        commit_floor(e, owner_floor, "Stairwell floors changed");
        return;
    }
    /* Add before delete: a full destination floor must not destroy the
       record. */
    int nidx = level_add_stairwell(dest, &next);
    if (nidx < 0) {
        set_status(e, true, "Destination floor has too many stairwells");
        return;
    }
    dest->stairwells[nidx].locked = next.locked;
    level_delete_stairwell(owner, idx);
    int old_ref = sw_ref(owner_floor, idx);
    int new_ref = sw_ref(new_low, nidx);
    if (e->player_sw_ref == old_ref) e->player_sw_ref = new_ref;
    sel_remove(e, SEL_STAIRWELL, old_ref);
    sel_only(e, SEL_STAIRWELL, new_ref);
    commit_floor(e, owner_floor, NULL);
    commit_floor(e, new_low, "Stairwell moved");
}

static void inspector_stairwell(Editor* e, int ref) {
    int owner_floor = sw_ref_floor(ref);
    int idx = sw_ref_index(ref);
    Level* owner = level_for_floor(e, owner_floor);
    if (!owner || idx < 0 || idx >= owner->stairwell_count) return;
    Stairwell sw = owner->stairwells[idx];
    static int flight_sel = 0;
    static int landing_sel = 0;
    heading("Stairwell");
    igText("%s <-> %s", FLOOR_LABELS[sw.low_floor],
           FLOOR_LABELS[sw.high_floor]);
    igTextDisabled("Stored on %s", FLOOR_LABELS[sw.low_floor]);
    static const char* preset_names[4] = { "Straight", "L-Turn",
                                           "U-Switchback", "Custom" };
    igText("Layout %s", preset_names[(int)sw.preset]);

    char items[64];
    floor_combo_items(items, sizeof items, e->floor_count);
    int from = sw.low_floor;
    int to = sw.high_floor;
    igSetNextItemWidth(86.0f);
    if (igCombo("From##sw", &from, items)) {
        stairwell_change_floors(e, ref, from, sw.high_floor);
        return;
    }
    igSameLineEx(0.0f, 6.0f);
    igSetNextItemWidth(86.0f);
    if (igCombo("To##sw", &to, items)) {
        stairwell_change_floors(e, ref, sw.low_floor, to);
        return;
    }

    float half = (igGetContentRegionAvail().x - 6.0f) * 0.5f;
    if (dir_button("Flip Climb", false, half)) {
        Stairwell next = sw;
        stairwell_flip_direction(&next);
        if (level_set_stairwell(owner, idx, &next)) {
            commit_floor(e, owner_floor, "Stairwell climb flipped");
            return;
        }
        set_status(e, true, "Could not flip the stairwell");
    }
    igSameLineEx(0.0f, 6.0f);
    if (dir_button("Mirror Turn", false, half)) {
        Stairwell next = sw;
        stairwell_mirror_turn(&next);
        if (level_set_stairwell(owner, idx, &next)) {
            commit_floor(e, owner_floor, "Stairwell turn mirrored");
            return;
        }
        set_status(e, true, "Could not mirror the stairwell");
    }

    if (flight_sel >= sw.flight_count) flight_sel = 0;
    if (flight_sel < 0) flight_sel = 0;
    igTextDisabled("Flights");
    for (int k = 0; k < sw.flight_count; k++) {
        char label[12];
        snprintf(label, sizeof label, "F%d", k + 1);
        if (k > 0) igSameLineEx(0.0f, 4.0f);
        if (dir_button(label, flight_sel == k, 38.0f)) flight_sel = k;
    }
    StairwellFlight* fl = &sw.flights[flight_sel];
    int dir = (int)fl->dir;
    igSetNextItemWidth(104.0f);
    if (igCombo("Direction##swf", &dir, "North\0East\0South\0West\0")) {
        Stairwell next = sw;
        next.flights[flight_sel].dir = (StairClimbDir)dir;
        if (level_set_stairwell(owner, idx, &next)) {
            commit_floor(e, owner_floor, "Flight direction changed");
            return;
        }
        set_status(e, true, "That direction does not fit the volume");
    }
    int steps = fl->steps;
    igSetNextItemWidth(128.0f);
    if (igSliderInt("Steps##swf", &steps, STAIR_MIN_STEPS, STAIR_MAX_STEPS)) {
        Stairwell next = sw;
        next.flights[flight_sel].steps = steps;
        if (level_set_stairwell(owner, idx, &next)) sw = next;
    }
    if (igIsItemDeactivatedAfterEdit()) {
        commit_floor(e, owner_floor, "Flight steps changed");
    }
    igText("z %.2f -> %.2f", sw.flights[flight_sel].z_low,
           sw.flights[flight_sel].z_high);

    if (sw.landing_count > 0) {
        if (landing_sel >= sw.landing_count) landing_sel = 0;
        igTextDisabled("Landings");
        for (int k = 0; k < sw.landing_count; k++) {
            char label[12];
            snprintf(label, sizeof label, "L%d", k + 1);
            if (k > 0) igSameLineEx(0.0f, 4.0f);
            if (dir_button(label, landing_sel == k, 38.0f)) landing_sel = k;
        }
        float span = (float)(sw.high_floor - sw.low_floor);
        if (span <= 0.0f) span = 1.0f;
        float lo = (landing_sel > 0 ? sw.landings[landing_sel - 1].z
                                    : (float)sw.low_floor) +
                   0.05f;
        float hi = (landing_sel + 1 < sw.landing_count
                        ? sw.landings[landing_sel + 1].z
                        : (float)sw.high_floor) -
                   0.05f;
        if (hi < lo) hi = lo;
        float rel_lo = clampf((lo - (float)sw.low_floor) / span, 0.0f, 1.0f);
        float rel_hi = clampf((hi - (float)sw.low_floor) / span, 0.0f, 1.0f);
        if (rel_hi < rel_lo) rel_hi = rel_lo;
        float rel = (sw.landings[landing_sel].z - (float)sw.low_floor) / span;
        rel = clampf(rel, rel_lo, rel_hi);
        igSetNextItemWidth(128.0f);
        if (igSliderFloatEx("Elevation", &rel, rel_lo, rel_hi, "%.2f", 0)) {
            Stairwell next = sw;
            float z = (float)next.low_floor + rel * span;
            next.landings[landing_sel].z = z;
            if (landing_sel < next.flight_count) {
                next.flights[landing_sel].z_high = z;
            }
            if (landing_sel + 1 < next.flight_count) {
                next.flights[landing_sel + 1].z_low = z;
            }
            if (level_set_stairwell(owner, idx, &next)) sw = next;
        }
        if (igIsItemDeactivatedAfterEdit()) {
            commit_floor(e, owner_floor, "Landing elevation changed");
        }
        char level_label[16];
        snprintf(level_label, sizeof level_label, "%.1fF",
                 sw.landings[landing_sel].z + 1.0f);
        igText("At %s", level_label);
    }

    int fade = (int)sw.fade;
    igSetNextItemWidth(128.0f);
    if (igCombo("Falloff##sw", &fade, "Linear\0Ease in\0Ease out\0Smooth\0")) {
        Stairwell next = sw;
        next.fade = (StairFade)fade;
        if (level_set_stairwell(owner, idx, &next)) {
            commit_floor(e, owner_floor, "Stairwell falloff changed");
        }
    }
    float min_alpha = sw.min_alpha;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Min opacity##sw", &min_alpha, 0.0f, 1.0f, "%.2f", 0)) {
        Stairwell next = sw;
        next.min_alpha = min_alpha;
        if (next.min_alpha > next.max_alpha) next.max_alpha = next.min_alpha;
        if (level_set_stairwell(owner, idx, &next)) sw = next;
    }
    if (igIsItemDeactivatedAfterEdit()) {
        commit_floor(e, owner_floor, "Stairwell opacity changed");
    }
    float max_alpha = sw.max_alpha;
    igSetNextItemWidth(128.0f);
    if (igSliderFloatEx("Max opacity##sw", &max_alpha, 0.0f, 1.0f, "%.2f", 0)) {
        Stairwell next = sw;
        next.max_alpha = max_alpha;
        if (next.max_alpha < next.min_alpha) next.min_alpha = next.max_alpha;
        if (level_set_stairwell(owner, idx, &next)) sw = next;
    }
    if (igIsItemDeactivatedAfterEdit()) {
        commit_floor(e, owner_floor, "Stairwell opacity changed");
    }

    int other_floor = e->floor_index == sw.low_floor ? sw.high_floor
                                                     : sw.low_floor;
    if (other_floor < 0 || other_floor >= e->floor_count) other_floor = sw.low_floor;
    char sw_btn[48];
    snprintf(sw_btn, sizeof sw_btn, "Switch to %s", FLOOR_LABELS[other_floor]);
    if (igButtonEx(sw_btn, (ImVec2){ -FLT_MIN, 24.0f })) {
        if (other_floor != e->floor_index && enter_floor(e, other_floor)) {
            sel_only(e, SEL_STAIRWELL, ref);
        }
    }
    small_note("Drag any flight or landing edge to resize. Flip reverses the climb; Mirror swaps the turn side.");
    object_delete_button(e);
}

static void inspector_many(Editor* e) {
    Selection* s = &e->selection;
    heading("Selection");
    igText("%d objects selected", sel_count(s));
    igDummy((ImVec2){ 0.0f, 4.0f });
    if (sel_count_kind(s, SEL_WALL)) igText("Edges   %d", sel_count_kind(s, SEL_WALL));
    if (sel_count_kind(s, SEL_DOOR)) igText("Doors   %d", sel_count_kind(s, SEL_DOOR));
    if (sel_count_kind(s, SEL_LABEL)) igText("Labels  %d", sel_count_kind(s, SEL_LABEL));
    if (sel_count_kind(s, SEL_STAIRS)) igText("Stairs  %d", sel_count_kind(s, SEL_STAIRS));
    if (sel_count_kind(s, SEL_STAIRWELL)) {
        igText("Stairs  %d", sel_count_kind(s, SEL_STAIRWELL));
    }
    igDummy((ImVec2){ 0.0f, 6.0f });
    small_note("Walls and doors move with the group. Drag an edge to reshape the selected edges.");
    igDummy((ImVec2){ 0.0f, 6.0f });
    object_delete_button(e);
}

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

    sel_prune(e);
    bool have_selection = sel_count(&e->selection) > 0;
    bool any_locked = have_selection && selection_has_locked(e);
    if (have_selection) {
        bool locked = selection_all_locked(e);
        if (igCheckbox("Lock selection", &locked)) {
            set_selection_locked(e, locked);
            set_status(e, false, locked ? "Selection locked"
                                        : "Selection unlocked");
        }
    }
    if (any_locked) {
        small_note("Locked objects stay put while you select and edit others. Press L or the checkbox to unlock the selected objects.");
    }
    igBeginDisabled(any_locked);
    SelRef single;
    if (sel_single(&e->selection, &single)) {
        switch (single.kind) {
            case SEL_WALL: inspector_edge(e, single.index); break;
            case SEL_DOOR: inspector_door(e, single.index); break;
            case SEL_LABEL: inspector_label(e, single.index); break;
            case SEL_STAIRS: inspector_stairs(e, single.index); break;
            case SEL_STAIRWELL: inspector_stairwell(e, single.index); break;
            case SEL_NONE:
            default: break;
        }
    } else if (sel_count(&e->selection) > 1) {
        inspector_many(e);
    } else {
        heading("Inspector");
        igTextDisabled("Nothing selected");
        igDummy((ImVec2){ 0.0f, 4.0f });
        heading("Level");
        int visible_doors = 0;
        for (int i = 0; i < e->level.door_count; i++) {
            if (!e->level.doors[i].hidden) visible_doors++;
        }
        igText("Walls   %d", e->level.wall_count);
        igText("Shapes  %d", e->level.shape_count);
        igText("Doors   %d", visible_doors);
        igText("Labels  %d", e->level.label_count);
        igText("Stairs  %d", e->level.stairs_count);
        igText("Stairwells %d", visible_stairwell_count(e, e->floor_index));
        igDummy((ImVec2){ 0.0f, 4.0f });
        heading("Controls");
        igPushFontFloat(igGetFont(), 12.0f);
        igTextDisabled("1 Select, 2 Line, 3 Rectangle, 4 Door, 5 Stairs, 6 Label");
        igTextDisabled("Up/Down arrow changes floors in edit mode (wraps)");
        igTextDisabled("F fit level, G toggle grid");
        igTextDisabled("Shift-click adds; Ctrl-click toggles");
        igTextDisabled("Drag a box to mark wall sections for cutting");
        igTextDisabled("Drag selected edges to reshape them");
        igTextDisabled("Drag a wall corner to resize the walls that meet there");
        igTextDisabled("Drag a stair edge to resize its footprint");
        igTextDisabled("Drag a stairwell flight or landing edge to resize");
        igTextDisabled("Drag a group to move walls, doors, labels, or stairs");
        igTextDisabled("Drag a door to slide; drag an end to resize");
        igTextDisabled("Delete removes every selected object");
        igTextDisabled("Ctrl+C copy, Ctrl+V paste across floors");
        igTextDisabled("L locks or unlocks the selection");
        igTextDisabled("Esc deselects then cancels a draft");
        igTextDisabled("Ctrl+Z undo, Ctrl+Shift+Z redo");
        igTextDisabled("Ctrl+S save, Ctrl+O open");
        igTextDisabled("P play mode   Space pause   C center player   Esc stop");
        igTextDisabled("V 2D/3D   R reset 3D angle   [ ] spacing");
        igTextDisabled("D in play mode toggles the stair guide drawing");
        igTextDisabled("Play: click waypoints, double-click to walk");
        igTextDisabled("Middle-drag or Space+drag pans");
        igTextDisabled("Wheel zooms around the cursor");
        igTextDisabled("Ctrl+0 resets the zoom to 100 percent");
        igPopFont();
        igDummy((ImVec2){ 0.0f, 6.0f });
        igTextDisabled("%s", e->current_path);
    }
    igEndDisabled();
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
    igText("3D View");
    igBullet();
    igText("V toggles the stacked 3D map view; drag orbits, middle-drag pans, wheel zooms.");
    igBullet();
    igText("R resets the 3D camera angle, F fits all floors, [ and ] change floor spacing.");
    igBullet();
    igText("In 3D Play mode, hover any floor, landing, or sloped flight to preview, then click to queue and double-click to walk.");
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
static void duplicate_selection(Editor* e) {
    sel_prune(e);
    if (selection_has_locked(e)) {
        set_status(e, true, "Selection contains locked objects");
        return;
    }
    Selection* sel = &e->selection;
    if (sel_count(sel) == 0) {
        set_status(e, true, "Nothing selected to duplicate");
        return;
    }
    /* Stairwells have no duplicate support yet. Refuse a stairwell-only
       selection instead of silently copying nothing. */
    if (sel_count_kind(sel, SEL_STAIRWELL) == sel_count(sel)) {
        set_status(e, true, "Stairwells are not duplicated yet");
        return;
    }
    Vec2 off = v2(e->grid_size, e->grid_size);
    int made = 0;
    int wall_map[LEVEL_MAX_WALLS];
    for (int i = 0; i < LEVEL_MAX_WALLS; i++) wall_map[i] = -1;
    int old_door_count = e->level.door_count;

    for (int i = e->level.stairs_count - 1; i >= 0; i--) {
        if (!sel->stairs[i]) continue;
        const Stairs src = e->level.stairs[i];
        Rect r = level_stairs_rect(&src);
        Rect copy = { v2_add(r.min, off), v2_add(r.max, off) };
        int idx = level_add_stairs(&e->level, copy, src.dir, src.steps);
        if (idx < 0) break;
        /* Copy every creation setting, including falloff and both opacities. */
        e->level.stairs[idx] = src;
        e->level.stairs[idx].pos = copy.min;
        e->level.stairs[idx].locked = false;
        sel_add(e, SEL_STAIRS, idx);
        made++;
    }
    for (int i = e->level.label_count - 1; i >= 0; i--) {
        if (!sel->labels[i]) continue;
        const Label* src = &e->level.labels[i];
        int idx = level_add_label(&e->level, v2_add(src->pos, off), src->text,
                                  src->size);
        if (idx < 0) break;
        sel_add(e, SEL_LABEL, idx);
        made++;
    }
    for (int i = e->level.shape_count - 1; i >= 0; i--) {
        const Shape* shape = &e->level.shapes[i];
        int indices[LEVEL_MAX_WALLS];
        int count = level_shape_wall_indices(&e->level, shape->id, indices,
                                             LEVEL_MAX_WALLS);
        if (count <= 0) continue;
        bool hit = false;
        for (int k = 0; k < count; k++) {
            if (sel->walls[indices[k]]) { hit = true; break; }
        }
        if (!hit) continue;
        ShapeId copy = level_add_shape(&e->level);
        if (copy == 0) break;
        for (int k = 0; k < count; k++) {
            int old_index = indices[k];
            const Wall* w = &e->level.walls[old_index];
            int new_index = level_add_wall_to_shape(
                &e->level, copy, v2_add(w->a, off), v2_add(w->b, off));
            if (new_index >= 0) wall_map[old_index] = new_index;
        }
        if (shape->closed) level_close_shape(&e->level, copy);
        int copy_idx[LEVEL_MAX_WALLS];
        int copy_count = level_shape_wall_indices(&e->level, copy, copy_idx,
                                                  LEVEL_MAX_WALLS);
        for (int k = 0; k < copy_count; k++) sel_add(e, SEL_WALL, copy_idx[k]);
        made++;
    }

    /* A selected door whose wall wasn't part of a copied shape still gets a
       usable duplicate: copy its host wall as an open shape under the door. */
    for (int d = 0; d < old_door_count; d++) {
        if (!sel->doors[d]) continue;
        int old_wall = level_find_wall_index(&e->level, e->level.doors[d].wall);
        if (old_wall < 0 || wall_map[old_wall] >= 0) continue;
        const Wall src = e->level.walls[old_wall];
        ShapeId copy = level_add_shape(&e->level);
        if (copy == 0) break;
        int new_wall = level_add_wall_to_shape(&e->level, copy,
                                               v2_add(src.a, off),
                                               v2_add(src.b, off));
        if (new_wall < 0) {
            level_delete_shape(&e->level, copy);
            continue;
        }
        wall_map[old_wall] = new_wall;
    }

    /* Doors follow their duplicated walls, and a selected door is selected
       again on the copy. */
    for (int d = 0; d < old_door_count; d++) {
        const Door src = e->level.doors[d];
        int old_wall = level_find_wall_index(&e->level, src.wall);
        if (old_wall < 0 || wall_map[old_wall] < 0) continue;
        int idx = level_add_door(&e->level, e->level.walls[wall_map[old_wall]].id,
                                 src.t, src.width);
        if (idx < 0) break;
        if (sel->doors[d]) sel_add(e, SEL_DOOR, idx);
        made++;
    }

    if (made == 0) {
        set_status(e, true, "Nothing selected to duplicate");
        return;
    }
    if (made == 1) commit(e, "Duplicated 1 object");
    else {
        char msg[64];
        snprintf(msg, sizeof msg, "Duplicated %d objects", made);
        commit(e, msg);
    }
}

/* Ctrl+C copies the selected objects into the Editor-owned clipboard. The
   clipboard is a detached Level holding shapes, walls, doors, labels, and
   stairs only. Copy does not commit history and does not touch the level. */
static void copy_selection(Editor* e) {
    sel_prune(e);
    if (sel_count(&e->selection) == 0) {
        set_status(e, true, "Nothing selected to copy");
        return;
    }
    Selection* sel = &e->selection;
    if (sel_count_kind(sel, SEL_STAIRWELL) == sel_count(sel)) {
        set_status(e, true, "Stairwells are not copied yet");
        return;
    }
    level_init(&e->clipboard);
    e->clipboard_has_content = false;

    int wall_map[LEVEL_MAX_WALLS];
    for (int i = 0; i < LEVEL_MAX_WALLS; i++) wall_map[i] = -1;

    /* A shape with any selected wall comes whole, exactly like Ctrl+D. */
    for (int i = 0; i < e->level.shape_count; i++) {
        const Shape* shape = &e->level.shapes[i];
        int indices[LEVEL_MAX_WALLS];
        int count = level_shape_wall_indices(&e->level, shape->id, indices,
                                             LEVEL_MAX_WALLS);
        if (count <= 0) continue;
        bool hit = false;
        for (int k = 0; k < count; k++) {
            if (sel->walls[indices[k]]) { hit = true; break; }
        }
        if (!hit) continue;
        ShapeId copy = level_add_shape(&e->clipboard);
        if (copy == 0) break;
        for (int k = 0; k < count; k++) {
            int old_index = indices[k];
            const Wall* w = &e->level.walls[old_index];
            int new_index = level_add_wall_to_shape(&e->clipboard, copy,
                                                    w->a, w->b);
            if (new_index < 0) continue;
            e->clipboard.walls[new_index].detail = w->detail;
            e->clipboard.walls[new_index].locked = false;
            wall_map[old_index] = new_index;
        }
        if (shape->closed) level_close_shape(&e->clipboard, copy);
    }

    /* A selected door whose wall is not in the clipboard still needs a host.
       Add that one wall as an open shape, matching duplicate_selection. */
    for (int d = 0; d < e->level.door_count; d++) {
        if (!sel->doors[d]) continue;
        int old_wall = level_find_wall_index(&e->level, e->level.doors[d].wall);
        if (old_wall < 0 || wall_map[old_wall] >= 0) continue;
        const Wall* src = &e->level.walls[old_wall];
        ShapeId copy = level_add_shape(&e->clipboard);
        if (copy == 0) break;
        int new_wall = level_add_wall_to_shape(&e->clipboard, copy, src->a,
                                               src->b);
        if (new_wall < 0) {
            level_delete_shape(&e->clipboard, copy);
            continue;
        }
        e->clipboard.walls[new_wall].detail = src->detail;
        e->clipboard.walls[new_wall].locked = false;
        wall_map[old_wall] = new_wall;
    }

    /* Every door hosted by a copied wall comes along, selected or not. */
    for (int d = 0; d < e->level.door_count; d++) {
        const Door* src = &e->level.doors[d];
        int old_wall = level_find_wall_index(&e->level, src->wall);
        if (old_wall < 0 || wall_map[old_wall] < 0) continue;
        WallId wall = e->clipboard.walls[wall_map[old_wall]].id;
        int idx = level_add_door(&e->clipboard, wall, src->t, src->width);
        if (idx < 0) break;
        e->clipboard.doors[idx].hidden = src->hidden;
        e->clipboard.doors[idx].locked = false;
    }

    for (int i = 0; i < e->level.label_count; i++) {
        if (!sel->labels[i]) continue;
        const Label* src = &e->level.labels[i];
        int idx = level_add_label(&e->clipboard, src->pos, src->text,
                                  src->size);
        if (idx < 0) break;
        e->clipboard.labels[idx] = *src;
        e->clipboard.labels[idx].locked = false;
    }

    for (int i = 0; i < e->level.stairs_count; i++) {
        if (!sel->stairs[i]) continue;
        const Stairs* src = &e->level.stairs[i];
        int idx = level_add_stairs(&e->clipboard, level_stairs_rect(src),
                                   src->dir, src->steps);
        if (idx < 0) break;
        e->clipboard.stairs[idx] = *src;
        e->clipboard.stairs[idx].locked = false;
    }

    int copied = e->clipboard.shape_count + e->clipboard.door_count +
                 e->clipboard.label_count + e->clipboard.stairs_count;
    if (copied == 0) {
        set_status(e, true, "Nothing selected to copy");
        return;
    }
    e->clipboard_has_content = true;
    e->clipboard_floor = e->floor_index;
    if (copied == 1) set_status(e, false, "Copied 1 object");
    else set_status(e, false, "Copied %d objects", copied);
}

/* Ctrl+V pastes the clipboard into the active floor. A same-floor paste
   offsets one grid cell down-right like Ctrl+D; a cross-floor paste keeps the
   world coordinates, since every floor shares one world space. */
static void paste_clipboard(Editor* e) {
    if (!e->clipboard_has_content) {
        set_status(e, true, "Clipboard is empty");
        return;
    }
    if (e->level.wall_count + e->clipboard.wall_count > LEVEL_MAX_WALLS ||
        e->level.shape_count + e->clipboard.shape_count > LEVEL_MAX_SHAPES ||
        e->level.door_count + e->clipboard.door_count > LEVEL_MAX_DOORS ||
        e->level.label_count + e->clipboard.label_count > LEVEL_MAX_LABELS ||
        e->level.stairs_count + e->clipboard.stairs_count > LEVEL_MAX_STAIRS) {
        set_status(e, true, "Not enough room to paste");
        return;
    }
    Vec2 off = e->clipboard_floor == e->floor_index
                   ? v2(e->grid_size, e->grid_size)
                   : v2(0.0f, 0.0f);
    sel_clear(e);

    int wall_map[LEVEL_MAX_WALLS];
    for (int i = 0; i < LEVEL_MAX_WALLS; i++) wall_map[i] = -1;
    int pasted = 0;

    for (int i = 0; i < e->clipboard.shape_count; i++) {
        const Shape* shape = &e->clipboard.shapes[i];
        ShapeId copy = level_add_shape(&e->level);
        if (copy == 0) break;
        int indices[LEVEL_MAX_WALLS];
        int count = level_shape_wall_indices(&e->clipboard, shape->id,
                                             indices, LEVEL_MAX_WALLS);
        for (int k = 0; k < count; k++) {
            int old_index = indices[k];
            const Wall* w = &e->clipboard.walls[old_index];
            int new_index = level_add_wall_to_shape(
                &e->level, copy, v2_add(w->a, off), v2_add(w->b, off));
            if (new_index < 0) continue;
            e->level.walls[new_index].detail = w->detail;
            e->level.walls[new_index].locked = false;
            wall_map[old_index] = new_index;
        }
        if (shape->closed) level_close_shape(&e->level, copy);
        int copy_idx[LEVEL_MAX_WALLS];
        int copy_count = level_shape_wall_indices(&e->level, copy, copy_idx,
                                                  LEVEL_MAX_WALLS);
        for (int k = 0; k < copy_count; k++) sel_add(e, SEL_WALL, copy_idx[k]);
        pasted++;
    }

    for (int d = 0; d < e->clipboard.door_count; d++) {
        const Door* src = &e->clipboard.doors[d];
        int old_wall = level_find_wall_index(&e->clipboard, src->wall);
        if (old_wall < 0 || wall_map[old_wall] < 0) continue;
        int idx = level_add_door(&e->level,
                                 e->level.walls[wall_map[old_wall]].id, src->t,
                                 src->width);
        if (idx < 0) break;
        e->level.doors[idx].hidden = src->hidden;
        e->level.doors[idx].locked = false;
        sel_add(e, SEL_DOOR, idx);
        pasted++;
    }

    for (int i = 0; i < e->clipboard.label_count; i++) {
        const Label* src = &e->clipboard.labels[i];
        int idx = level_add_label(&e->level, v2_add(src->pos, off), src->text,
                                  src->size);
        if (idx < 0) break;
        e->level.labels[idx] = *src;
        e->level.labels[idx].pos = v2_add(src->pos, off);
        e->level.labels[idx].locked = false;
        sel_add(e, SEL_LABEL, idx);
        pasted++;
    }

    for (int i = 0; i < e->clipboard.stairs_count; i++) {
        const Stairs* src = &e->clipboard.stairs[i];
        Rect r = level_stairs_rect(src);
        Rect copy = { v2_add(r.min, off), v2_add(r.max, off) };
        int idx = level_add_stairs(&e->level, copy, src->dir, src->steps);
        if (idx < 0) break;
        e->level.stairs[idx] = *src;
        e->level.stairs[idx].pos = v2_add(src->pos, off);
        e->level.stairs[idx].locked = false;
        sel_add(e, SEL_STAIRS, idx);
        pasted++;
    }

    if (pasted == 0) {
        set_status(e, true, "Nothing to paste");
        return;
    }
    if (pasted == 1) commit(e, "Pasted 1 object");
    else {
        char msg[64];
        snprintf(msg, sizeof msg, "Pasted %d objects", pasted);
        commit(e, msg);
    }
}

static void handle_shortcuts(Editor* e) {
    ImGuiIO* io = igGetIO();
    if (e->modal != MODAL_NONE) return;
    if (io->WantTextInput) return;

    if (igIsKeyPressedEx(ImGuiKey_P, false)) {
        set_play_mode(e, !e->play_mode);
        return;
    }
    if (!io->KeyCtrl && !io->KeyAlt &&
        igIsKeyPressedEx(ImGuiKey_V, false)) {
        set_view_3d(e, !e->view_3d);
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
            if (e->view_3d) recenter_camera_3d(e);
            else recenter_player_camera(e);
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
            if (e->view_3d) fit_camera_3d(e);
            else e->fit_pending = true;
        } else if (e->view_3d && igIsKeyPressedEx(ImGuiKey_R, false)) {
            view3d_reset_angles(&e->cam3d);
            set_status(e, false, "3D camera angle reset");
        } else if (e->view_3d &&
                   igIsKeyPressedEx(ImGuiKey_LeftBracket, false)) {
            e->cam3d.floor_spacing =
                clampf(e->cam3d.floor_spacing - 8.0f, VIEW3D_SPACING_MIN,
                       VIEW3D_SPACING_MAX);
        } else if (e->view_3d &&
                   igIsKeyPressedEx(ImGuiKey_RightBracket, false)) {
            e->cam3d.floor_spacing =
                clampf(e->cam3d.floor_spacing + 8.0f, VIEW3D_SPACING_MIN,
                       VIEW3D_SPACING_MAX);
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
            if (e->view_3d) {
                e->cam3d.target.z = (float)e->floor_index;
                e->cam3d.initialized = true;
            }
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_DownArrow, false)) {
            enter_floor(e, (e->floor_index + e->floor_count - 1) %
                               e->floor_count);
            if (e->view_3d) {
                e->cam3d.target.z = (float)e->floor_index;
                e->cam3d.initialized = true;
            }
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
        if (e->view_3d) recenter_camera_3d(e);
        else recenter_player_camera(e);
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
        if (igIsKeyPressedEx(ImGuiKey_D, false)) {
            duplicate_selection(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_C, false)) {
            copy_selection(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_V, false)) {
            paste_clipboard(e);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_O, false)) {
            open_path_modal(e, MODAL_OPEN);
            return;
        }
        if (igIsKeyPressedEx(ImGuiKey_A, false)) {
            if (!gesture_is_drag(e)) select_all(e);
            return;
        }
    }

    for (int i = 0; i < TOOL_COUNT; i++) {
        if (igIsKeyPressedEx(ImGuiKey_1 + i, false)) {
            if (e->view_3d) {
                set_status(e, false, "Switch to 2D view (V) to edit");
                return;
            }
            switch_tool(e, (Tool)i);
            return;
        }
    }
    if (e->view_3d && igIsKeyPressedEx(ImGuiKey_R, false)) {
        view3d_reset_angles(&e->cam3d);
        set_status(e, false, "3D camera angle reset");
        return;
    }
    if (e->view_3d && igIsKeyPressedEx(ImGuiKey_LeftBracket, false)) {
        e->cam3d.floor_spacing =
            clampf(e->cam3d.floor_spacing - 8.0f, VIEW3D_SPACING_MIN,
                   VIEW3D_SPACING_MAX);
        return;
    }
    if (e->view_3d && igIsKeyPressedEx(ImGuiKey_RightBracket, false)) {
        e->cam3d.floor_spacing =
            clampf(e->cam3d.floor_spacing + 8.0f, VIEW3D_SPACING_MIN,
                   VIEW3D_SPACING_MAX);
        return;
    }
    if (igIsKeyPressedEx(ImGuiKey_F, false)) {
        if (e->view_3d) {
            fit_camera_3d(e);
        } else {
            e->fit_pending = true;
            set_status(e, false, "Fit level");
        }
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
    if (igIsKeyPressedEx(ImGuiKey_L, false)) toggle_selection_lock(e);
    if (igIsKeyPressedEx(ImGuiKey_M, false) && e->tool == TOOL_SELECT) {
        e->marquee_armed = !e->marquee_armed;
        set_status(e, false, e->marquee_armed ? "Marquee armed: drag to select"
                                              : "Marquee cancelled");
    }
    if (igIsKeyPressedEx(ImGuiKey_H, false)) open_path_modal(e, MODAL_HELP);
    if (igIsKeyPressedEx(ImGuiKey_Delete, false)) {
        if (gesture_is_drag(e)) return;
        delete_selection(e);
    }
    if (igIsKeyPressedEx(ImGuiKey_Backspace, false)) {
        if (e->gesture.kind == GESTURE_CHAIN) {
            Gesture* g = &e->gesture;
            int indices[LEVEL_MAX_WALLS];
            int n = g->wall_count > 0
                        ? level_shape_wall_indices(&e->level, g->shape, indices,
                                                   LEVEL_MAX_WALLS)
                        : 0;
            if (n > 0 && level_delete_wall(&e->level, indices[n - 1])) {
                g->wall_count--;
                if (g->point_count > 1) g->point_count--;
                commit(e, "Last chain wall removed");
            }
            if (g->wall_count == 0) {
                discard_empty_chain_shape(e);
                cancel_gesture(e);
                set_status(e, false, "Chain cleared");
            }
        }
    }
    if (igIsKeyPressedEx(ImGuiKey_Backspace, false) &&
        e->tool == TOOL_STAIRS && e->stair_draft.active) {
        if (e->stair_draft.count > 1) {
            e->stair_draft.count--;
            set_status(e, false, "Last flight removed (%d left)",
                       e->stair_draft.count);
        } else {
            cancel_stair_draft(e);
            set_status(e, false, "Stairwell draft cancelled");
        }
        return;
    }
    if (igIsKeyPressedEx(ImGuiKey_Q, false)) q_lock_toggle(e);
    if (igIsKeyPressedEx(ImGuiKey_Enter, false)) {
        if (e->gesture.kind == GESTURE_CHAIN) close_wall_chain(e, true);
        else if (e->stair_draft.active) finish_stair_draft(e);
    }
    if (igIsKeyPressedEx(ImGuiKey_Escape, false)) {
        if (e->stair_draft.active) {
            cancel_stair_draft(e);
            set_status(e, false, "Stairwell draft cancelled");
            return;
        }
        if (e->span_count > 0) {
            span_clear(e);
            set_status(e, false, "Sections cleared");
            return;
        }
        if (e->tool == TOOL_LINE && !gesture_is_drag(e)) {
            cancel_transient(e);
            if (q_lock_held(e)) {
                set_status(e, false, "Line tool locked");
                return;
            }
            e->tool = TOOL_SELECT;
            set_status(e, false, "Select tool");
            return;
        }
        if (gesture_is_drag(e)) {
            cancel_transient(e);
        } else if (sel_count(&e->selection) > 0) {
            sel_clear(e);
            set_status(e, false, "Selection cleared");
        } else if (gesture_active(e)) {
            cancel_transient(e);
        }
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
    e->clipboard_has_content = false;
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
    view3d_init(&e->cam3d);
    e->view_3d = false;
    e->view3d_floor_alpha = 0.85f;
    e->wall_height_frac = 0.78f;
    for (int i = 0; i < FLOOR_MAX; i++) e->view3d_floor_hidden[i] = false;
    const char* start_3d = getenv("INK_START_3D");
    if (start_3d && start_3d[0] && start_3d[0] != '0') e->view_3d = true;
    e->tool = TOOL_SELECT;
    e->selection.primary.kind = SEL_NONE;
    e->selection.primary.index = -1;
    e->grid_size = 8.0f;
    e->grid_alpha = 46.0f / 255.0f;
    e->grid_color[0] = (float)((0x333b45 >> 16) & 0xff) / 255.0f;
    e->grid_color[1] = (float)((0x333b45 >> 8) & 0xff) / 255.0f;
    e->grid_color[2] = (float)(0x333b45 & 0xff) / 255.0f;
    e->snap = true;
    e->snap_objects = true;
    e->show_grid = true;
    e->marquee_armed = false;
    e->marquee_mode = MARQUEE_FULL;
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
                       strcmp(path, "levels/re2-library.lvl") == 0;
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
        e->floor_index = FLOOR_DEFAULT;
        e->level = e->floor_levels[FLOOR_DEFAULT];
        snprintf(e->current_path, sizeof e->current_path, "%s",
                 e->floor_paths[FLOOR_DEFAULT]);
        snprintf(e->path_buf, sizeof e->path_buf, "%s", e->current_path);
        loaded = e->floor_loaded[FLOOR_DEFAULT];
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


void editor_render_3d(Editor* e) {
    if (!e) return;
    Rect canvas = e->canvas;
    if (canvas.max.x - canvas.min.x < 4.0f ||
        canvas.max.y - canvas.min.y < 4.0f) {
        return;
    }
    float spacing = e->cam3d.floor_spacing > 1.0f ? e->cam3d.floor_spacing
                                                  : VIEW3D_SPACING_DEFAULT;
    Mat4 mvp;
    if (e->view_3d) {
        view3d_perspective_mvp(&e->cam3d, canvas, VIEW3D_NEAR_Z, 4000.0f, &mvp);
    } else {
        float z_max = (float)(e->floor_count > 0 ? e->floor_count - 1 : 0) *
                          spacing +
                      spacing * 1.2f;
        view3d_ortho_2d_mvp(e->camera.center, e->camera.zoom, canvas, -4.0f,
                            z_max, &mvp);
    }
    render3d_begin(&mvp, canvas, sapp_dpi_scale());

    bool floors_rendered[FLOOR_MAX] = { false, false, false };
    float view_z = current_view_z(e);
    if (e->view_3d) {
        unsigned hidden_mask = 0;
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            if (floor_hidden_3d(e, f)) {
                hidden_mask |= 1u << f;
                continue;
            }
            const Level* lv = level_for_floor_const(e, f);
            if (!lv) continue;
            bool active = e->play_mode ? fabsf(view_z - (float)f) < 0.6f
                                       : f == e->floor_index;
            render3d_add_floor(lv, cached_floor_nav(e, f), f, spacing,
                               e->wall_height_frac, e->view3d_floor_alpha,
                               active, e->door_open[f]);
            floors_rendered[f] = true;
        }
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            const Level* lv = level_for_floor_const(e, f);
            if (lv) {
                render3d_add_stairwells(lv, spacing, 1.0f, -1, -1,
                                        hidden_mask);
            }
        }
    } else if (e->play_mode && e->player_floor >= 0) {
        float lo_a = 1.0f;
        float hi_a = 0.0f;
        crossfade_alphas(e, &lo_a, &hi_a);
        int f_lo = (int)floorf(view_z);
        if (f_lo < 0) f_lo = 0;
        if (f_lo > e->floor_count - 1) f_lo = e->floor_count - 1;
        int f_hi = f_lo + 1;
        if (f_hi > e->floor_count - 1) f_hi = e->floor_count - 1;
        if (f_lo == f_hi) {
            lo_a = 1.0f;
            hi_a = 0.0f;
        }
        const Level* lv_lo = level_for_floor_const(e, f_lo);
        if (lv_lo) {
            render3d_add_floor(lv_lo, cached_floor_nav(e, f_lo), f_lo, spacing,
                               e->wall_height_frac, lo_a, true,
                               e->door_open[f_lo]);
            floors_rendered[f_lo] = true;
        }
        if (f_hi != f_lo) {
            const Level* lv_hi = level_for_floor_const(e, f_hi);
            if (lv_hi) {
                render3d_add_floor(lv_hi, cached_floor_nav(e, f_hi), f_hi,
                                   spacing, e->wall_height_frac, hi_a, true,
                                   e->door_open[f_hi]);
                floors_rendered[f_hi] = true;
            }
        }
        float stair_a = fmaxf(lo_a, hi_a);
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            const Level* lv = level_for_floor_const(e, f);
            if (lv) {
                render3d_add_stairwells(lv, spacing, stair_a, f_lo, f_hi, 0);
            }
        }
    } else {
        const Level* lv = level_for_floor_const(e, e->floor_index);
        if (lv) {
            render3d_add_floor(lv, cached_floor_nav(e, e->floor_index),
                               e->floor_index, spacing, e->wall_height_frac,
                               1.0f, true, e->door_open[e->floor_index]);
            floors_rendered[e->floor_index] = true;
        }
        if (e->onion_floor >= 0 && e->onion_floor < e->floor_count &&
            e->onion_floor != e->floor_index) {
            const Level* onion = level_for_floor_const(e, e->onion_floor);
            if (onion) {
                render3d_add_floor(onion, cached_floor_nav(e, e->onion_floor),
                                   e->onion_floor, spacing,
                                   e->wall_height_frac, e->onion_alpha, false,
                                   e->door_open[e->onion_floor]);
                floors_rendered[e->onion_floor] = true;
            }
        }
        for (int f = 0; f < e->floor_count && f < FLOOR_MAX; f++) {
            const Level* lv = level_for_floor_const(e, f);
            if (lv) {
                render3d_add_stairwells(lv, spacing, 1.0f, e->floor_index, -1,
                                        0);
            }
        }
    }

    if (e->play_mode && e->view_3d) {
        static Route3D route;
        collect_route_3d(e, &route);
        for (int i = 0; i + 1 < route.count; i++) {
            render3d_add_route(&route.pts[i], 2, spacing, route.rgb[i]);
        }
    }

    if (e->player_floor >= 0) {
        const Level* owner = level_for_floor_const(e, e->player_floor);
        bool visible = false;
        if (e->view_3d) {
            visible = !floor_hidden_3d(e, e->player_floor);
        } else if (e->play_mode) {
            visible = floors_rendered[e->player_floor] ||
                      fabsf(e->player_z - view_z) < 1.01f;
        } else {
            visible = fabsf(e->player_z - (float)e->floor_index) < 0.99f;
        }

        if (owner && owner->player_present && visible) {
            float h = clampf(0.36f * spacing, 14.0f, 19.2f);
            render3d_add_player(owner->player_pos, owner->player_heading,
                                e->player_z, spacing, h);
        }
    }
    render3d_end();
}

void editor_draw_3d(Editor* e) {
    (void)e;
    render3d_draw();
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
    render3d_shutdown();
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

    if (e->view_3d && !e->cam3d.initialized) {
        if (e->fit_pending) {
            e->fit_pending = false;
            fit_camera_3d(e);
        } else {
            init_view3d_camera(e);
        }
    }
    cross_repro_frame(e);
    if (!e->paused) {
        update_player(e, io->DeltaTime);
        update_camera(e, io->DeltaTime);
        update_camera_3d(e, io->DeltaTime);
    }
    update_player_preview(e);
    update_doors(e, io->DeltaTime);
    draw_left_panel(e);
    draw_inspector(e);
    draw_canvas(e, io->MousePos, mouse_available(io->MousePos));
    handle_shortcuts(e);
    draw_modals(e);
}
