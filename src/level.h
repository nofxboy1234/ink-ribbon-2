#ifndef LEVEL_H
#define LEVEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "geom.h"

#define LEVEL_MAX_WALLS 1024
#define LEVEL_MAX_SHAPES 512
#define LEVEL_MAX_DOORS 256
#define LEVEL_MAX_LABELS 128
#define LEVEL_MAX_STAIRS 64
#define LEVEL_MAX_TELEPORTS 64
#define LEVEL_MAX_STAIR_FLIGHTS 64
#define LEVEL_MAX_STAIRWELLS 32
#define LEVEL_MAX_ROOMS 64
#define ROOM_MAX_RECTS 16
#define LEVEL_MAX_LADDERS 16
#define VIS_CELL_SIZE 8.0f
#define VIS_MAX_CELLS 20000
#define LEVEL_MAX_FLOORS 3
#define LEVEL_LABEL_LEN 64
#define LEVEL_ONION_PATH_LEN 512

#define DOOR_THICKNESS 3.0f
#define DOOR_MIN_WIDTH 8.0f
#define STAIR_STEP_DEPTH 10.0f
#define STAIR_WIDTH 44.0f
#define STAIR_MIN_SIZE 8.0f
#define STAIR_MIN_STEPS 2
#define STAIR_MAX_STEPS 48
#define STAIR_ALPHA_MIN 0.18f
#define STAIR_ALPHA_MAX 0.68f
#define TELEPORT_MIN_SIZE 8.0f

typedef uint32_t WallId;
typedef uint32_t ShapeId;

/* A shape is one drawn wall outline: a chain of orthogonal walls that share
   endpoints. A rectangle is a shape of four walls. The outline is the only
   geometry the level stores, so a rectangle union, a reshape, and a save/load
   round trip all land on the same four walls. */
typedef struct {
    ShapeId id;
    bool closed;
} Shape;

typedef struct {
    WallId id;
    ShapeId shape;
    Vec2 a, b;
    bool locked;
    /* A drawn reference line that is not a collision wall: balcony rails,
       counters, shelving outlines. It renders like a wall but nav ignores it. */
    bool detail;
} Wall;

typedef enum {
    DOOR_COLOR_WHITE = 0,
    DOOR_COLOR_BLUE = 1,
    DOOR_COLOR_RED = 2,
    DOOR_COLOR_COUNT
} DoorColor;

/* Doors are white and live on a wall: t is the centre parameter along the
   host and width is the world length of the bar. */
typedef struct {
    WallId wall;
    float t;
    float width;
    DoorColor color;
    bool locked;
    /* Navigation-only opening. The reference has archways and open passages
       that are not white door bars; the editor still needs a gap in the wall
       for the nav grid, so those openings are stored but not drawn. */
    bool hidden;
} Door;

typedef struct {
    Vec2 pos;
    float size;
    char text[LEVEL_LABEL_LEN];
    bool locked;
} Label;

typedef enum {
    STAIRS_H = 0,
    STAIRS_V = 1,
} StairsDir;

/* How the tread opacity travels from the faint end to the bright end. */
typedef enum {
    STAIR_FADE_LINEAR = 0,
    STAIR_FADE_EASE_IN = 1,
    STAIR_FADE_EASE_OUT = 2,
    STAIR_FADE_SMOOTH = 3,
    STAIR_FADE_COUNT
} StairFade;

/* A stair footprint is an explicit box, so its edges can sit on the grid and
   be dragged. pos is the min corner. width and length are the world extents.
   dir picks which axis carries the treads; steps divides that run. bottom says
   the bottom of the run sits at the min end of that axis; the treads fade out
   toward it, and the panel's Flip setting toggles that end. */
typedef struct {
    Vec2 pos;
    float width;
    float length;
    int steps;
    StairsDir dir;
    bool bottom;
    StairFade fade;
    /* Opacity at the faint end and at the bright end, in 0..1. Flip chooses
       which end of the run each one lands on. */
    float min_alpha;
    float max_alpha;
    bool locked;
} Stairs;

/* A teleport is one half of a linked pair. Both halves share link; one is
   green and the other purple. Touching either half in play mode moves the
   player to the centre of the other, including across floors. The rectangles
   are editor-only: they are never drawn in play mode. */
typedef struct {
    Rect rect;
    int link;
    bool green;
    bool locked;
} Teleport;

/* A stair flight is one directed segment of a switchback stairwell. The two
   flights of a dog-leg share a mid-level landing, so a flight may start or end
   on the half landing between a floor and the one above it. `from_floor` and
   `to_floor` are absolute floor indices; `from_mid` and `to_mid` say that the
   endpoint is that half landing instead of the floor itself. The entry box is
   the handoff gate at the landing end of the run: reaching it while moving in
   `dir` hands the player to the new floor state at their current position, so
   the whole flight can be walked and the player is never pushed across it.
   `exit` marks the landing reference and the orange guide cross. */
typedef enum {
    STAIR_FLIGHT_NORTH = 0,
    STAIR_FLIGHT_EAST = 1,
    STAIR_FLIGHT_SOUTH = 2,
    STAIR_FLIGHT_WEST = 3,
} StairFlightDir;

#define STAIR_FLIGHT_MIN_SIZE 2.0f

typedef struct {
    int from_floor;
    int to_floor;
    bool from_mid;
    bool to_mid;
    StairFlightDir dir;
    Rect entry;
    Vec2 exit;
} StairFlight;

/* A procedural 3D stairwell: one or more sloped flights joined by flat
   intermediate landings, stored once on `low_floor`'s Level. A flight climbs
   along `dir` from a low edge at z_low to a high edge at z_high; a landing sits
   at the elevation between two flights. Floors are whole numbers, so a
   two-flight dog-leg has its landing at the .5 between the floors. */
#define STAIRWELL_MAX_FLIGHTS 4
#define STAIRWELL_MAX_LANDINGS (STAIRWELL_MAX_FLIGHTS - 1)
#define STAIRWELL_MIN_RUN 8.0f
#define STAIRWELL_MIN_WIDTH 6.0f
/* World height of one floor, used to weight the sloped run when the player
   walks a flight in top-down projection. */
#define STAIRWELL_STORY_HEIGHT 24.0f
/* Corner arcs stay this far inside a landing rect. */
#define STAIRWELL_PLAYER_RADIUS 3.2f
#define STAIRWELL_CENTERLINE_MAX 128

typedef enum {
    STAIR_CLIMB_NORTH = 0, /* low at rect.max.y -> high at rect.min.y */
    STAIR_CLIMB_EAST = 1,  /* low at rect.min.x -> high at rect.max.x */
    STAIR_CLIMB_SOUTH = 2, /* low at rect.min.y -> high at rect.max.y */
    STAIR_CLIMB_WEST = 3,  /* low at rect.max.x -> high at rect.min.x */
} StairClimbDir;

typedef enum {
    STAIRWELL_STRAIGHT = 0,
    STAIRWELL_L_TURN = 1,
    STAIRWELL_U_TURN = 2,
    STAIRWELL_CUSTOM = 3,
} StairwellPreset;

typedef struct {
    Rect rect;
    StairClimbDir dir;
    int steps;
    float z_low;
    float z_high;
} StairwellFlight;

typedef struct {
    Rect rect;
    float z;
} StairwellLanding;

typedef struct {
    int low_floor;
    int high_floor;
    StairwellPreset preset;
    StairwellFlight flights[STAIRWELL_MAX_FLIGHTS];
    int flight_count;
    StairwellLanding landings[STAIRWELL_MAX_LANDINGS];
    int landing_count; /* invariant: landing_count == flight_count - 1 */
    StairFade fade;
    float min_alpha;
    float max_alpha;
    bool locked;
} Stairwell;

/* Reference overlays belong to the floor document so saving and reopening a
   level restores the same skins. The image fit and transform are stored in
   world units; the path is the last field so it may contain spaces. */
typedef struct {
    bool image_present;
    char image_path[LEVEL_ONION_PATH_LEN];
    bool image_show;
    float image_alpha;
    Vec2 image_offset;
    float image_scale;
    Rect image_fit;
    Vec2 image_pivot;
    bool image_pivot_set;
    int floor_index;
    float floor_alpha;
} OnionSkin;

typedef enum {
    ROOM_COLOR_NONE = 0, /* Black / uncolored default */
    ROOM_COLOR_RED = 1,  /* Currently Searching */
    ROOM_COLOR_BLUE = 2, /* Search Completed */
    ROOM_COLOR_COUNT
} RoomColor;

typedef struct {
    char name[LEVEL_LABEL_LEN];
    RoomColor color;
    Rect rects[ROOM_MAX_RECTS];
    int rect_count;
} RoomRegion;

typedef struct {
    int low_floor;
    int high_floor;
    Vec2 pos;
    Vec2 entry_low;
    Vec2 entry_high;
    bool horizontal;
} Ladder;

typedef struct {
    bool initialized;
    Vec2 origin;
    int cols;
    int rows;
    float cell;
    uint8_t visible[VIS_MAX_CELLS];
} VisGrid;

typedef struct {
    Wall walls[LEVEL_MAX_WALLS];
    int wall_count;
    WallId next_wall_id;

    Shape shapes[LEVEL_MAX_SHAPES];
    int shape_count;
    ShapeId next_shape_id;

    Door doors[LEVEL_MAX_DOORS];
    int door_count;

    RoomRegion rooms[LEVEL_MAX_ROOMS];
    int room_count;

    Ladder ladders[LEVEL_MAX_LADDERS];
    int ladder_count;

    VisGrid vis;

    Label labels[LEVEL_MAX_LABELS];
    int label_count;

    Stairs stairs[LEVEL_MAX_STAIRS];
    int stairs_count;

    Teleport teleports[LEVEL_MAX_TELEPORTS];
    int teleport_count;

    StairFlight stair_flights[LEVEL_MAX_STAIR_FLIGHTS];
    int stair_flight_count;

    Stairwell stairwells[LEVEL_MAX_STAIRWELLS];
    int stairwell_count;

    /* At most one player marker. heading is radians, 0 = up (-y). player_z is
       the continuous elevation; player_z_set is false for a legacy three-field
       record, so the editor derives z from the floor that owns the marker. */
    bool player_present;
    bool nav_seed_present;
    Vec2 nav_seed;
    Vec2 player_pos;
    float player_heading;
    float player_z;
    bool player_z_set;
    OnionSkin onion;
} Level;

typedef struct {
    char message[256];
} LevelError;

void level_init(Level* level);
bool level_is_empty(const Level* level);
Rect level_bounds(const Level* level);

/* Walls are orthogonal by construction. level_add_wall rejects non-orthogonal
   or zero-length segments and returns the new index, or -1. It creates a new
   open shape that holds just this wall. */
int level_add_wall(Level* level, Vec2 a, Vec2 b);

ShapeId level_add_shape(Level* level);
Shape* level_shape_by_id(Level* level, ShapeId id);
const Shape* level_shape_by_id_const(const Level* level, ShapeId id);
/* Adds a wall to an existing shape. The wall must be orthogonal and non-zero.
   Returns the wall index, or -1. */
int level_add_wall_to_shape(Level* level, ShapeId shape, Vec2 a, Vec2 b);
/* Marks the shape closed when it has at least three walls whose endpoints
   form one connected loop. */
bool level_close_shape(Level* level, ShapeId id);
/* Deletes the shape, its walls, and every door hosted by those walls. */
bool level_delete_shape(Level* level, ShapeId id);
/* Wall indices of a shape, ordered by the order they were added. Returns the
   count, or -1. */
int level_shape_wall_indices(const Level* level, ShapeId id, int* out, int cap);
/* Polygon of a closed shape's vertices in wall order. Returns the point count,
   or -1 when the shape is missing, open, or its walls do not connect. */
int level_shape_polygon(const Level* level, ShapeId id, Vec2* out, int cap);
/* Polygon of a shape's wall loop whether or not its closed flag is set.
   Returns -1 when the walls do not form one connected loop. */
int level_shape_loop_polygon(const Level* level, ShapeId id, Vec2* out,
                             int cap);
/* A new closed shape whose four walls are rect, in loop order. Returns 0 when
   the rectangle is degenerate or the level is full. */
ShapeId level_add_rect_shape(Level* level, Rect rect);
/* The result of adding a rectangle to a shape. A disjoint rectangle is the
   normal way to start a second shape, so it is not an error. */
typedef enum {
    LEVEL_UNION_OK = 0,
    LEVEL_UNION_DISJOINT,
    LEVEL_UNION_INVALID,
} LevelUnion;

/* Rebuilds the shape's outline as the orthogonal union of its own area and
   rect, as one closed loop with no interior walls. The union splits the
   geometry on its own x and y coordinates, so it is exact for any
   axis-aligned shape. LEVEL_UNION_DISJOINT means the rect shares no edge and
   no area with the shape. Doors on walls the union keeps are re-hosted at the
   same world centre; doors on walls that become interior are dropped and
   counted in doors_dropped. */
LevelUnion level_union_rect(Level* level, ShapeId shape, Rect rect,
                            int* doors_dropped);
/* Reshape: slide one wall along its normal by delta, carrying the endpoints of
   every wall that shares them. Clamps delta so no neighbor would collapse or
   flip. Returns true and writes the applied delta when it moved. */
bool level_slide_wall_edge(Level* level, int wall_index, float delta,
                           float min_len);
/* Reshape several edges at once. selected[i] marks walls[i]. The pointer delta
   is projected onto each selected wall's normal, so a horizontal edge takes
   only dy and a vertical edge only dx. A corner shared by two selected edges
   takes both axes, and a neighbour that is not selected is dragged along.
   Returns true when any wall moved. */
bool level_slide_edges(Level* level, const bool* selected, int count, Vec2 delta,
                       float min_len);
/* Rigid translate: moves every selected wall by delta, so their doors follow by
   wall id. Returns true when any wall moved. */
bool level_move_walls(Level* level, const bool* selected, int count, Vec2 delta);
/* Moves one corner. Every wall whose endpoint is `from` keeps that endpoint,
   and each vertex that must follow moves with it so every wall stays
   orthogonal and the outline stays connected. Rejects a move that would
   collapse a wall or leave one diagonal, and changes nothing on rejection. */
bool level_move_vertex(Level* level, Vec2 from, Vec2 to);
/* Index of the closed shape whose outline contains p, or -1. */
int level_shape_at(const Level* level, Vec2 p);
bool level_delete_wall(Level* level, int wall_index);
/* Cuts the section between t0 and t1 out of one wall. The parameters are
   ordered and clamped first. When the span starts after 0 the wall keeps its
   id and shape and ends at the span start; when it ends before 1 a new wall
   joins the same shape for the remainder, with a fresh WallId. Doors whose
   centre lies inside the span are dropped and counted in dropped_doors. A door
   before the span keeps its wall, and a door after it moves to the new wall,
   both with t rescaled so the world centre holds. A shape loses its record
   when the cut removes its last wall. Rejects a span shorter than 1e-3, a wall
   index out of range, or a cut that would leave a wall too short to exist, and
   changes nothing on rejection. */
bool level_cut_wall_span(Level* level, int wall_index, float t0, float t1,
                         int* dropped_doors);
Wall* level_wall_by_id(Level* level, WallId id);
const Wall* level_wall_by_id_const(const Level* level, WallId id);
int level_find_wall_index(const Level* level, WallId id);
bool wall_is_vertical(const Wall* wall);

/* Returns the wall index nearest to p within max_dist, writing the projected
   parameter to out_t. -1 when nothing is close enough. */
int level_nearest_wall(const Level* level, Vec2 p, float max_dist, float* out_t);

int level_add_door(Level* level, WallId wall, float t, float width);
bool level_delete_door(Level* level, int door_index);
bool level_set_door_span(Level* level, int door_index, float t, float width);
Vec2 level_door_center(const Level* level, const Door* door);
void level_door_span(const Level* level, const Door* door, Vec2* out_a, Vec2* out_b);

int level_add_label(Level* level, Vec2 pos, const char* text, float size);
bool level_delete_label(Level* level, int label_index);
bool level_set_label_text(Level* level, int label_index, const char* text);
bool level_set_label_size(Level* level, int label_index, float size);
bool level_move_label(Level* level, int label_index, Vec2 pos);

int level_add_stairs(Level* level, Rect rect, StairsDir dir, int steps);
bool level_delete_stairs(Level* level, int stairs_index);
/* Adds one half of a teleport pair. link must be positive and shared by the
   pair; rect must be at least TELEPORT_MIN_SIZE on both axes. */
int level_add_teleport(Level* level, Rect rect, int link, bool green);
bool level_delete_teleport(Level* level, int teleport_index);
bool level_set_teleport_rect(Level* level, int teleport_index, Rect rect);

/* Adds one directed flight of a switchback stairwell. Floor indices must be in
   range and the from/to state must change; an endpoint marked mid is the half
   landing between its floor and the next one up. The handoff entry box must be
   at least STAIR_FLIGHT_MIN_SIZE on both axes and exit must be finite. */
int level_add_stair_flight(Level* level, int from_floor, bool from_mid,
                           int to_floor, bool to_mid, StairFlightDir dir,
                           Rect entry, Vec2 exit);
/* Replaces a record in place after validating the whole record with the same
   rule as the add. The index and record are checked before anything is
   written, so a rejected set leaves the level byte-identical. */
bool level_set_stair_flight(Level* level, int index, int from_floor,
                            bool from_mid, int to_floor, bool to_mid,
                            StairFlightDir dir, Rect entry, Vec2 exit);
/* Shifts entry and exit by delta and leaves the entry size unchanged. Rejects
   a bad index, a non-finite delta, and a result the record rule would not
   accept. */
bool level_move_stair_flight(Level* level, int index, Vec2 delta);
bool level_delete_stair_flight(Level* level, int stair_flight_index);
/* True when a record with these fields would be accepted. The editor uses it
   to offer only the transitions the active floor allows. */
bool level_stair_flight_valid(int from_floor, bool from_mid, int to_floor,
                              bool to_mid, StairFlightDir dir, Rect entry,
                              Vec2 exit);
/* Unit vector for a flight direction, in world axes (+y is south). */
Vec2 level_stair_flight_dir_vec(StairFlightDir dir);
/* Index of the flight a walk from `from` to `to` completes while the player is
   on `floor`, or -1. A flight matches when its from-state equals the player's
   floor and mid flag, `to` lies in its landing-end entry box, and the step
   moves along its required direction. Iterates newest first. The caller keeps
   the player's position; only the floor state changes. */
int level_stair_flight_hit(const Level* level, int floor, bool mid, Vec2 from,
                           Vec2 to);
/* True when p lies in any flight entry zone. Play mode uses this to clear the
   arrival lock once the player has stepped clear of every trigger. */
bool level_stair_flight_entry_at(const Level* level, Vec2 p);
bool level_stair_flight_crossed(const StairFlight* flight, Vec2 from, Vec2 to);

/* Procedural 3D stairwell validation, CRUD, builders, and sampling. */
bool level_stairwell_valid(const Stairwell* sw);
int level_add_stairwell(Level* level, const Stairwell* sw);
bool level_set_stairwell(Level* level, int index, const Stairwell* sw);
bool level_move_stairwell(Level* level, int index, Vec2 delta);
bool level_delete_stairwell(Level* level, int index);

/* Builds a straight, L-turn, or U-switchback stairwell that fills `bounds`.
   The L and U builders place the corner landing at the high end of `dir` and
   use `turn_right` to choose the clockwise or counterclockwise side. */
bool stairwell_build_preset(StairwellPreset preset, Rect bounds,
                            StairClimbDir dir, bool turn_right,
                            int low_floor, int high_floor,
                            int steps_per_flight, float landing_depth,
                            StairFade fade, float min_alpha, float max_alpha,
                            Stairwell* out);
/* Builds a stairwell from independent flight boxes and auto-generates a
   connecting landing between each consecutive pair. Elevation splits evenly
   across flights: z_k = low + (high - low) * k / flight_count. */
bool stairwell_build_chain(const Rect* flight_rects,
                           const StairClimbDir* flight_dirs,
                           const int* flight_steps, int flight_count,
                           int low_floor, int high_floor, StairFade fade,
                           float min_alpha, float max_alpha, Stairwell* out);
/* Reverses the climb: the same volume now ascends from the opposite end. */
void stairwell_flip_direction(Stairwell* sw);
/* Mirrors every rect across the stairwell's cross-axis centerline, turning a
   clockwise switchback into a counterclockwise one. */
void stairwell_mirror_turn(Stairwell* sw);

Vec2 stairwell_flight_dir_vec(StairClimbDir dir);
bool stairwell_flight_is_horizontal(StairClimbDir dir);
Vec3 stairwell_flight_low_center(const StairwellFlight* fl);
Vec3 stairwell_flight_high_center(const StairwellFlight* fl);
/* Entry or exit mouth point, `outset` world units outside the stairwell. */
Vec3 stairwell_mouth_point(const Stairwell* sw, bool high_end, float outset);
float stairwell_flight_elevation(const StairwellFlight* fl, Vec2 p,
                                 float* out_u);
/* Finds the point of `sw` under p whose elevation is within z_tol of ref_z.
   Writes the exact 3D position, the normalized arc-length parameter, and the
   element kind (0 = flight, 1 = landing) and index. */
bool stairwell_query_point(const Stairwell* sw, Vec2 p, float ref_z,
                           float z_tol, Vec3* out_pos, float* out_s,
                           int* out_elem_kind, int* out_elem_idx);
/* Ordered 3D centerline from the low flight center to the high flight center,
   with rounded corners on the intermediate landings. Returns the point count. */
int stairwell_centerline_3d(const Stairwell* sw, Vec3* out_pts, int max);
/* Emits 3D points along the centerline between normalized 2D arc-length
   parameters s0 and s1 (either direction). */
int stairwell_sample_range_3d(const Stairwell* sw, float s0, float s1,
                              Vec3* out_pts, int max);

/* Splits a wall around hosted doors, writing solid [t0, t1] spans in wall
   parameters. The plain helper ignores hidden nav-only openings; the _ex form
   also takes a radius pad and can include hidden openings for nav. */
int level_wall_solid_spans(const Level* level, WallId wall_id, float* t0,
                           float* t1, int max);
int level_wall_solid_spans_ex(const Level* level, WallId wall_id, float radius,
                              bool include_hidden, float* t0, float* t1,
                              int max);

bool level_set_stairs(Level* level, int stairs_index, StairsDir dir, int steps);
bool level_set_stairs_fade(Level* level, int stairs_index, StairFade fade,
                           float min_alpha, float max_alpha);
/* Replaces the footprint. Rejects a non-finite or smaller-than-STAIR_MIN_SIZE
   box and leaves the stair unchanged. */
bool level_set_stairs_rect(Level* level, int stairs_index, Rect rect);
bool level_move_stairs(Level* level, int stairs_index, Vec2 pos);
bool level_place_player(Level* level, Vec2 pos, float heading);
bool level_remove_player(Level* level);
Rect level_stairs_rect(const Stairs* stairs);
float wall_length(const Wall* wall);

/* ink-level 5 room, door-color, ladder, and visibility editing. */
int level_add_room(Level* level, const char* name, RoomColor color,
                   const Rect* rects, int rect_count);
int level_room_at(const Level* level, Vec2 p);
bool level_set_room_color(Level* level, int room_index, RoomColor color);
bool level_set_door_color(Level* level, int door_index, DoorColor color);
int level_add_ladder(Level* level, int low_floor, int high_floor, Vec2 pos,
                     Vec2 entry_low, Vec2 entry_high, bool horizontal);
bool ladder_visible_on(const Ladder* ladder, int floor);
bool level_vis_init_bounds(Level* level, Rect bounds, float cell);
bool level_vis_is_visible(const Level* level, Vec2 world);
bool level_vis_set_cell(Level* level, int col, int row, bool visible);
int level_vis_set_rect(Level* level, Rect world_rect, bool visible);
int level_vis_set_room(Level* level, int room_index, bool visible);
int level_vis_set_all(Level* level, bool visible);
void level_vis_counts(const Level* level, int* out_visible, int* out_total);

bool level_save(const Level* level, const char* path, LevelError* err);
bool level_load(Level* level, const char* path, LevelError* err);

#define HISTORY_MAX 64

typedef struct {
    Level* snapshots;
    int count;
    int cursor;
    int capacity;
} History;

bool history_init(History* history);
void history_shutdown(History* history);
void history_reset(History* history, const Level* level);
void history_commit(History* history, const Level* level);
/* Copies the committed snapshot at the history cursor into out. A drag reads
   this before it commits, so it can tell a newly created overlap from one that
   was already there when the gesture began. */
bool history_current_copy(const History* history, Level* out);
bool history_undo(History* history, Level* level);
bool history_redo(History* history, Level* level);
bool history_restore_current(History* history, Level* level);
bool history_can_undo(const History* history);
bool history_can_redo(const History* history);

#endif
