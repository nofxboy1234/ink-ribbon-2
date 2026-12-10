#ifndef NAV_H
#define NAV_H

#include "level.h"

/* 8 units per cell fits the 10-unit doors and keeps the whole map under the
   fixed cell budget. */
#define NAV_CELL_SIZE 8.0f
#define NAV_MAX_CELLS 20000
#define NAV_MAX_PATH 4096
#define NAV_MAX_SOLID_SEGS 2048
/* Upper-floor rails supplied by the editor for stairwells stored on another
   floor. Each stairwell can contribute two rails for every flight. */
#define NAV_MAX_EXTRA_RAILS (LEVEL_MAX_STAIRWELLS * STAIRWELL_MAX_FLIGHTS * 2)

typedef struct {
    Vec2 center;
    bool vertical;
    float half;
} NavDoor;

/* One precomputed solid obstacle segment: a wall span between its door
   openings, or a stair rail. The nav grid stores these once per build so a
   clearance test no longer rebuilds every wall's spans. */
typedef struct {
    Vec2 a;
    Vec2 b;
} NavSolidSeg;

typedef struct {
    float cell;
    float radius;
    Vec2 origin;
    int cols;
    int rows;
    bool built;
    const Level* level;
    NavDoor doors[LEVEL_MAX_DOORS];
    int door_count;
    NavSolidSeg solid_segs[NAV_MAX_SOLID_SEGS];
    int solid_seg_count;
    bool solid_segs_complete;
    /* Rails for flights of stairwells owned by another floor's Level. */
    Vec2 extra_rails[NAV_MAX_EXTRA_RAILS][2];
    int extra_rail_count;
    bool open[NAV_MAX_CELLS];
    /* 0 = closed/unassigned; >= 1 identifies the connected walkable region. */
    uint16_t component[NAV_MAX_CELLS];
    /* Bit per direction: E, W, S, N, NE, NW, SE, SW. */
    unsigned char links[NAV_MAX_CELLS];
} NavGrid;

/* Builds walkable cells and edges. Doors are treated as openings; walls are
   solid everywhere else. radius is the player's collision radius. */
bool nav_build(NavGrid* nav, const Level* level, float cell, float radius);
/* Same build with an explicit world-grid origin. Per-floor builds snap every
   origin to a cell multiple, so the cell centres line up across floors. */
bool nav_build_at(NavGrid* nav, const Level* level, float cell, float radius,
                  Vec2 origin);
/* Same build with caller-supplied stairwell rails for flights that belong to
   a stairwell stored on another floor. */
bool nav_build_with_rails(NavGrid* nav, const Level* level, float cell,
                          float radius, const Vec2 extra_rails[][2],
                          int extra_rail_count);
bool nav_build_with_rails_ex(NavGrid* nav, const Level* level, float cell,
                             float radius,
                             const Vec2 extra_rails[][2],
                             int extra_rail_count, bool block_hidden);

int nav_cell_at(const NavGrid* nav, Vec2 p);
Vec2 nav_cell_center(const NavGrid* nav, int index);
bool nav_cell_valid(const NavGrid* nav, int index);
bool nav_cell_is_open(const NavGrid* nav, int index);

/* Connected component ID (> 0) of an open cell, or 0 when closed/invalid. */
uint16_t nav_cell_component(const NavGrid* nav, int index);
bool nav_cells_connected(const NavGrid* nav, int a, int b);

/* A* over the 8-neighbour grid. Writes cell indices from start to goal and
   returns the count, or 0 when there is no path. */
int nav_find_path(const NavGrid* nav, int start, int goal, int* out, int max);

/* True when every sampled point on the segment is on an open nav cell. */
bool nav_line_clear(const NavGrid* nav, Vec2 a, Vec2 b);

/* True when the segment (a, b) does not cross any solid wall span or stair
   rail (exact 0-clearance crossing check, used for same-side snapping). */
bool nav_segment_uncrossed(const NavGrid* nav, Vec2 a, Vec2 b);

/* Wall- and component-aware nearest open cell search around world point p.
   Prefers an open cell on the same side of walls (no crossing) and in
   prefer_component (when > 0). Returns -1 if none within max_rings. */
int nav_nearest_open_cell_clear(const NavGrid* nav, Vec2 p, int max_rings,
                                uint16_t prefer_component);

/* Stage 1: Convert raw A* cell indices into a line-of-sight simplified
   polyline (respecting stair-tread alignment). Returns point count. */
int nav_filter_path(const NavGrid* nav, const int* cells, int count,
                    Vec2* out, int max);

/* Stage 2: Warp nearby vertices (with clearance validation) and route
   smoothly through doorway centres. Sets out_pinned[i] = true on points
   that must not be re-rounded (door centres and cubic curve samples).
   out_pinned may be NULL. Returns point count. */
int nav_center_doors(const NavGrid* nav, const Vec2* pts, int count,
                     Vec2* out, bool* out_pinned, int max);

/* Stage 3: Adaptive quadratic Bezier corner rounding. Vertices with
   pinned[i] == true are kept verbatim. Vertices with tight_flags[i] == true
   use tight_radius_cap / tight_max_dev (for queued waypoints); other corners
   use radius_cap / 0.0f. Either flag array may be NULL. */
int nav_round_polyline_ex(const NavGrid* nav, const Vec2* pts, int count,
                          float radius_cap, float tight_radius_cap,
                          float tight_max_dev, const bool* pinned,
                          const bool* tight_flags, Vec2* out, int max);

/* Rounds the corners of an arbitrary open-cell polyline. The first and last
   points are kept. Used to smooth a multi-floor route after its pieces are
   built. */
int nav_smooth_polyline(const NavGrid* nav, const Vec2* pts, int count,
                        Vec2* out, int max);

/* Turns raw A* cells into centred, line-of-sight-filtered and door-centred
   waypoints, then rounds the corners. Returns the waypoint count. */
int nav_smooth_path(const NavGrid* nav, const int* cells, int count, Vec2* out,
                    int max);

/* Rounds the joints of an already-built waypoint polyline with a small arc,
   keeping each arc within about two units of its waypoint. Used to soften
   multi-waypoint corners without cutting through walls. */
int nav_round_waypoints(const NavGrid* nav, const Vec2* pts, int count,
                        Vec2* out, int max);

/* Cell under a world point, or -1 when outside the grid. */
int nav_cell_at_world(const NavGrid* nav, Vec2 p);

#endif
