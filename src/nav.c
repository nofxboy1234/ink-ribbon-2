#include "nav.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NAV_SQRT2 1.41421356f

/* Conservative early-out: when the wall span's bounding box is further than
   pad from the edge's bounding box, no crossing or clearance test can fail. */
static bool segment_bbox_near(Vec2 a, Vec2 b, Vec2 c, Vec2 d, float pad) {
    float ex0 = fminf(a.x, b.x) - pad;
    float ex1 = fmaxf(a.x, b.x) + pad;
    float ey0 = fminf(a.y, b.y) - pad;
    float ey1 = fmaxf(a.y, b.y) + pad;
    float wx0 = fminf(c.x, d.x);
    float wx1 = fmaxf(c.x, d.x);
    float wy0 = fminf(c.y, d.y);
    float wy1 = fmaxf(c.y, d.y);
    return wx1 >= ex0 && wx0 <= ex1 && wy1 >= ey0 && wy0 <= ey1;
}

static bool segment_crosses(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    Vec2 r = v2_sub(b, a);
    Vec2 s = v2_sub(d, c);
    float denom = r.x * s.y - r.y * s.x;
    if (fabsf(denom) < 1e-6f) return false;
    Vec2 q = v2_sub(c, a);
    float t = (q.x * s.y - q.y * s.x) / denom;
    float u = (q.x * r.y - q.y * r.x) / denom;
    return t > 0.0001f && t < 0.9999f && u > 0.0001f && u < 0.9999f;
}

/* Exact minimum distance between two non-intersecting segments is the
   smallest endpoint-to-opposite-segment distance. */
static float segment_distance(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    float best = point_segment_dist(a, c, d);
    float v = point_segment_dist(b, c, d);
    if (v < best) best = v;
    v = point_segment_dist(c, a, b);
    if (v < best) best = v;
    v = point_segment_dist(d, a, b);
    if (v < best) best = v;
    return best;
}

/* Solid spans of one wall, with the already-resolved nav door list. A door
   opens every collinear wall record it sits on; the vertical flag plus a
   centre-on-the-wall test reproduces the old level lookups in O(doors). */
static int wall_solid_spans_doors(const NavDoor* doors, int door_count,
                                  const Wall* wall, float radius, float* t0,
                                  float* t1, int max) {
    float len = wall_length(wall);
    if (len <= 0.0001f) return 0;
    float pad = radius / len;
    float holes[LEVEL_MAX_DOORS * 2];
    int hole_count = 0;
    bool vertical = wall_is_vertical(wall);
    for (int i = 0; i < door_count; i++) {
        const NavDoor* d = &doors[i];
        if (d->vertical != vertical) continue;
        float t = point_segment_t(d->center, wall->a, wall->b);
        Vec2 on = segment_point(wall->a, wall->b, t);
        if (v2_dist(d->center, on) > 0.5f) continue;
        float half = d->half / len;
        float a = clampf(t - half - pad, 0.0f, 1.0f);
        float b = clampf(t + half + pad, 0.0f, 1.0f);
        if (b <= a) continue;
        holes[hole_count * 2] = a;
        holes[hole_count * 2 + 1] = b;
        hole_count++;
    }
    for (int i = 1; i < hole_count; i++) {
        float a = holes[i * 2];
        float b = holes[i * 2 + 1];
        int j = i - 1;
        while (j >= 0 && holes[j * 2] > a) {
            holes[(j + 1) * 2] = holes[j * 2];
            holes[(j + 1) * 2 + 1] = holes[j * 2 + 1];
            j--;
        }
        holes[(j + 1) * 2] = a;
        holes[(j + 1) * 2 + 1] = b;
    }
    int count = 0;
    float start = 0.0f;
    for (int i = 0; i < hole_count && count < max; i++) {
        float a = holes[i * 2];
        float b = holes[i * 2 + 1];
        if (a > start + 0.0001f) {
            t0[count] = start;
            t1[count] = a;
            count++;
        }
        if (b > start) start = b;
    }
    if (start < 1.0f - 0.0001f && count < max) {
        t0[count] = start;
        t1[count] = 1.0f;
        count++;
    }
    return count;
}

/* Two side rails per legacy stair run, plus the two side rails of each 3D
   stairwell's entry flight. The open low and high ends stay walkable. */
#define NAV_MAX_RAILS \
    ((LEVEL_MAX_STAIRS + LEVEL_MAX_STAIRWELLS) * 2 + NAV_MAX_EXTRA_RAILS)

static int stair_rails(const Level* level, Vec2 seg[][2], int max) {
    int n = 0;
    for (int i = 0; i < level->stairwell_count && n + 2 <= max; i++) {
        if (level->stairwells[i].flight_count <= 0) continue;
        Rect r = level->stairwells[i].flights[0].rect;
        bool horizontal = stairwell_flight_is_horizontal(
            level->stairwells[i].flights[0].dir);
        if (horizontal) {
            seg[n][0] = v2(r.min.x, r.min.y);
            seg[n][1] = v2(r.max.x, r.min.y);
            n++;
            seg[n][0] = v2(r.min.x, r.max.y);
            seg[n][1] = v2(r.max.x, r.max.y);
            n++;
        } else {
            seg[n][0] = v2(r.min.x, r.min.y);
            seg[n][1] = v2(r.min.x, r.max.y);
            n++;
            seg[n][0] = v2(r.max.x, r.min.y);
            seg[n][1] = v2(r.max.x, r.max.y);
            n++;
        }
    }
    for (int i = 0; i < level->stairs_count && n + 2 <= max; i++) {
        const Stairs* st = &level->stairs[i];
        Rect r = level_stairs_rect(st);
        if (st->dir == STAIRS_V) {
            seg[n][0] = v2(r.min.x, r.min.y);
            seg[n][1] = v2(r.min.x, r.max.y);
            n++;
            seg[n][0] = v2(r.max.x, r.min.y);
            seg[n][1] = v2(r.max.x, r.max.y);
            n++;
        } else {
            seg[n][0] = v2(r.min.x, r.min.y);
            seg[n][1] = v2(r.max.x, r.min.y);
            n++;
            seg[n][0] = v2(r.min.x, r.max.y);
            seg[n][1] = v2(r.max.x, r.max.y);
            n++;
        }
    }
    return n;
}

/* Level rails plus the editor-supplied upper-floor rails. */
static int all_stair_rails(const NavGrid* nav, Vec2 seg[][2], int max) {
    int n = stair_rails(nav->level, seg, max);
    for (int i = 0; i < nav->extra_rail_count && n < max; i++) {
        seg[n][0] = nav->extra_rails[i][0];
        seg[n][1] = nav->extra_rails[i][1];
        n++;
    }
    return n;
}

#define NAV_SPANS_PER_WALL 16
typedef struct {
    int count;
    float t0[NAV_SPANS_PER_WALL];
    float t1[NAV_SPANS_PER_WALL];
} NavWallSpans;

/* Bound for the bucket index below. Each solid and radius-padded wall span
   enters every nav bucket its box touches, plus two rails per stair run. */
#define NAV_NEAR_MAX (NAV_MAX_CELLS * 4)

typedef struct {
    int next;
    int wall; /* -1 for a stair rail */
    int span;
    bool padded;
} NavNear;

/* Wall spans sorted into nav buckets, so an edge only tests the spans within
   the player radius of it. Without it every edge scanned every wall. */
typedef struct {
    int head[NAV_MAX_CELLS];
    NavNear entries[NAV_NEAR_MAX];
    int count;
    bool full;
} NavNearIndex;

static int nav_bucket_x(const NavGrid* nav, float x) {
    int bx = (int)floorf((x - nav->origin.x) / nav->cell);
    if (bx < 0) bx = 0;
    if (bx >= nav->cols) bx = nav->cols - 1;
    return bx;
}

static int nav_bucket_y(const NavGrid* nav, float y) {
    int by = (int)floorf((y - nav->origin.y) / nav->cell);
    if (by < 0) by = 0;
    if (by >= nav->rows) by = nav->rows - 1;
    return by;
}

static void nav_near_add(NavNearIndex* idx, const NavGrid* nav, Vec2 a, Vec2 b,
                         float pad, int wall, int span, bool padded) {
    int x0 = nav_bucket_x(nav, fminf(a.x, b.x) - pad);
    int x1 = nav_bucket_x(nav, fmaxf(a.x, b.x) + pad);
    int y0 = nav_bucket_y(nav, fminf(a.y, b.y) - pad);
    int y1 = nav_bucket_y(nav, fmaxf(a.y, b.y) + pad);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            if (idx->count >= NAV_NEAR_MAX) {
                idx->full = true;
                return;
            }
            int slot = y * nav->cols + x;
            idx->entries[idx->count] = (NavNear){ idx->head[slot], wall, span,
                                                  padded };
            idx->head[slot] = idx->count++;
        }
    }
}

static void nav_near_build(NavNearIndex* idx, const NavGrid* nav,
                           const Level* level, const NavWallSpans* spans,
                           const NavWallSpans* solid_spans,
                           const Vec2 rails[][2], int rail_count) {
    int total = nav->cols * nav->rows;
    for (int i = 0; i < total; i++) idx->head[i] = -1;
    idx->count = 0;
    idx->full = false;
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        for (int k = 0; k < solid_spans[i].count; k++) {
            Vec2 a = segment_point(w->a, w->b, solid_spans[i].t0[k]);
            Vec2 b = segment_point(w->a, w->b, solid_spans[i].t1[k]);
            nav_near_add(idx, nav, a, b, 0.0f, i, k, false);
        }
        for (int k = 0; k < spans[i].count; k++) {
            Vec2 a = segment_point(w->a, w->b, spans[i].t0[k]);
            Vec2 b = segment_point(w->a, w->b, spans[i].t1[k]);
            nav_near_add(idx, nav, a, b, nav->radius, i, k, true);
        }
    }
    for (int r = 0; r < rail_count; r++) {
        nav_near_add(idx, nav, rails[r][0], rails[r][1], nav->radius, -1, r,
                     false);
    }
}

static bool nav_edge_clear_near(const Level* level, const NavWallSpans* spans,
                                const NavWallSpans* solid_spans,
                                const Vec2 rails[][2], const NavNearIndex* idx,
                                const NavGrid* nav, Vec2 a, Vec2 b,
                                float radius) {
    int x0 = nav_bucket_x(nav, fminf(a.x, b.x) - radius) - 1;
    int x1 = nav_bucket_x(nav, fmaxf(a.x, b.x) + radius) + 1;
    int y0 = nav_bucket_y(nav, fminf(a.y, b.y) - radius) - 1;
    int y1 = nav_bucket_y(nav, fmaxf(a.y, b.y) + radius) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= nav->cols) x1 = nav->cols - 1;
    if (y1 >= nav->rows) y1 = nav->rows - 1;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            int slot = y * nav->cols + x;
            for (int e = idx->head[slot]; e >= 0; e = idx->entries[e].next) {
                const NavNear* near = &idx->entries[e];
                if (near->wall < 0) {
                    Vec2 c = rails[near->span][0];
                    Vec2 d = rails[near->span][1];
                    if (!segment_bbox_near(a, b, c, d, radius)) continue;
                    if (segment_crosses(a, b, c, d)) return false;
                    if (segment_distance(a, b, c, d) < radius - 0.001f) {
                        return false;
                    }
                    continue;
                }
                const Wall* w = &level->walls[near->wall];
                if (!near->padded) {
                    Vec2 c = segment_point(
                        w->a, w->b, solid_spans[near->wall].t0[near->span]);
                    Vec2 d = segment_point(
                        w->a, w->b, solid_spans[near->wall].t1[near->span]);
                    if (!segment_bbox_near(a, b, c, d, 0.0f)) continue;
                    if (segment_crosses(a, b, c, d)) return false;
                } else {
                    Vec2 c = segment_point(w->a, w->b,
                                           spans[near->wall].t0[near->span]);
                    Vec2 d = segment_point(w->a, w->b,
                                           spans[near->wall].t1[near->span]);
                    if (!segment_bbox_near(a, b, c, d, radius)) continue;
                    if (segment_distance(a, b, c, d) < radius - 0.001f) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

static bool nav_edge_clear_full(const Level* level,
                                const NavWallSpans* spans,
                                const NavWallSpans* solid_spans,
                                const Vec2 rails[][2], int rail_count, Vec2 a,
                                Vec2 b, float radius) {
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        /* Crossing uses the real door opening: the raw link may not slip
           through the solid wall just above or below a doorway. Distance uses
           the radius-padded spans, so a doorway link is not rejected merely
           for being close to a jamb; the final smoothed route is centred. */
        for (int k = 0; k < solid_spans[i].count; k++) {
            Vec2 c = segment_point(w->a, w->b, solid_spans[i].t0[k]);
            Vec2 d = segment_point(w->a, w->b, solid_spans[i].t1[k]);
            if (!segment_bbox_near(a, b, c, d, 0.0f)) continue;
            if (segment_crosses(a, b, c, d)) return false;
        }
        for (int k = 0; k < spans[i].count; k++) {
            Vec2 c = segment_point(w->a, w->b, spans[i].t0[k]);
            Vec2 d = segment_point(w->a, w->b, spans[i].t1[k]);
            if (!segment_bbox_near(a, b, c, d, radius)) continue;
            if (segment_distance(a, b, c, d) < radius - 0.001f) return false;
        }
    }
    for (int i = 0; i < rail_count; i++) {
        if (!segment_bbox_near(a, b, rails[i][0], rails[i][1], radius)) {
            continue;
        }
        if (segment_crosses(a, b, rails[i][0], rails[i][1])) return false;
        if (segment_distance(a, b, rails[i][0], rails[i][1]) <
            radius - 0.001f) {
            return false;
        }
    }
    return true;
}

/* Set for the duration of one nav_build call. The bucket index keeps an edge
   test to the spans within the player radius of it; the full scan is only the
   fallback when the bucket array filled up. */
static const Vec2 (*nav_rail_segments)[2];
static int nav_rail_segment_count;
static const NavNearIndex* nav_near_index;
static const NavGrid* nav_near_grid;

static bool edge_clear_of_cached(const Level* level,
                                 const NavWallSpans* spans,
                                 const NavWallSpans* solid_spans, Vec2 a,
                                 Vec2 b, float radius) {
    if (!nav_near_index || nav_near_index->full) {
        return nav_edge_clear_full(level, spans, solid_spans,
                                   nav_rail_segments, nav_rail_segment_count, a,
                                   b, radius);
    }
    return nav_edge_clear_near(level, spans, solid_spans, nav_rail_segments,
                               nav_near_index, nav_near_grid, a, b, radius);
}

/* A room counts when its wall chain forms one loop, even if the editor kept
   the shape's closed flag off because the Line tool never saw an explicit
   close. Rectangles and closed chains share the same path. The loops and
   their boxes are precomputed once per build; testing every shape's polygon
   per cell was a large share of the build cost. */
static Vec2 nav_shape_verts[LEVEL_MAX_WALLS * 2];
static int nav_shape_off[LEVEL_MAX_SHAPES];
static int nav_shape_len[LEVEL_MAX_SHAPES];
static Rect nav_shape_box[LEVEL_MAX_SHAPES];
static int nav_shape_poly_count;

static void nav_collect_shape_loops(const Level* level) {
    int used = 0;
    nav_shape_poly_count = 0;
    for (int i = 0; i < level->shape_count; i++) {
        if (nav_shape_poly_count >= LEVEL_MAX_SHAPES) break;
        int cap = LEVEL_MAX_WALLS * 2 - used;
        if (cap < 3) break;
        if (cap > LEVEL_MAX_WALLS) cap = LEVEL_MAX_WALLS;
        Vec2* out = nav_shape_verts + used;
        int count = level_shape_loop_polygon(level, level->shapes[i].id, out,
                                             cap);
        if (count < 3) continue;
        Rect box = { out[0], out[0] };
        for (int k = 1; k < count; k++) {
            if (out[k].x < box.min.x) box.min.x = out[k].x;
            if (out[k].y < box.min.y) box.min.y = out[k].y;
            if (out[k].x > box.max.x) box.max.x = out[k].x;
            if (out[k].y > box.max.y) box.max.y = out[k].y;
        }
        nav_shape_off[nav_shape_poly_count] = used;
        nav_shape_len[nav_shape_poly_count] = count;
        nav_shape_box[nav_shape_poly_count] = box;
        nav_shape_poly_count++;
        used += count;
    }
}

static bool nav_inside_shape_loop(Vec2 p) {
    for (int i = 0; i < nav_shape_poly_count; i++) {
        if (!rect_contains(nav_shape_box[i], p)) continue;
        if (point_in_polygon(nav_shape_verts + nav_shape_off[i],
                             nav_shape_len[i], p)) {
            return true;
        }
    }
    return false;
}

static bool point_clear_full_scan(const Level* level, const NavWallSpans* spans,
                                  const Vec2 rails[][2], int rail_count, Vec2 p,
                                  float radius) {
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        for (int k = 0; k < spans[i].count; k++) {
            Vec2 a = segment_point(w->a, w->b, spans[i].t0[k]);
            Vec2 b = segment_point(w->a, w->b, spans[i].t1[k]);
            if (!segment_bbox_near(p, p, a, b, radius)) continue;
            if (point_segment_dist(p, a, b) < radius) return false;
        }
    }
    for (int i = 0; i < rail_count; i++) {
        if (!segment_bbox_near(p, p, rails[i][0], rails[i][1], radius)) {
            continue;
        }
        if (point_segment_dist(p, rails[i][0], rails[i][1]) < radius) {
            return false;
        }
    }
    return true;
}

/* Same check, but only the single bucket the point falls in. nav_near_add
   already padded every span and rail by the player radius, so that bucket
   holds every obstacle that can matter. */
static bool point_clear_near(const Level* level, const NavWallSpans* spans,
                             const Vec2 rails[][2], const NavNearIndex* idx,
                             const NavGrid* nav, Vec2 p, float radius) {
    if (!idx || idx->full) {
        return point_clear_full_scan(level, spans, rails,
                                     nav_rail_segment_count, p, radius);
    }
    int slot = nav_bucket_y(nav, p.y) * nav->cols + nav_bucket_x(nav, p.x);
    for (int e = idx->head[slot]; e >= 0; e = idx->entries[e].next) {
        const NavNear* near = &idx->entries[e];
        Vec2 a;
        Vec2 b;
        if (near->wall < 0) {
            a = rails[near->span][0];
            b = rails[near->span][1];
        } else {
            if (!near->padded) continue;
            const Wall* w = &level->walls[near->wall];
            a = segment_point(w->a, w->b, spans[near->wall].t0[near->span]);
            b = segment_point(w->a, w->b, spans[near->wall].t1[near->span]);
        }
        if (!segment_bbox_near(p, p, a, b, radius)) continue;
        if (point_segment_dist(p, a, b) < radius) return false;
    }
    return true;
}

static inline Vec2 cell_center_xy(const NavGrid* nav, int x, int y) {
    return v2(nav->origin.x + (x + 0.5f) * nav->cell,
              nav->origin.y + (y + 0.5f) * nav->cell);
}

static bool nav_build_internal(NavGrid* nav, const Level* level, float cell,
                               float radius, Vec2 origin,
                               const Vec2 extra_rails[][2],
                               int extra_rail_count) {
    if (!nav || !level || cell < 1.0f) return false;
    memset(nav, 0, sizeof *nav);
    nav->cell = cell;
    nav->radius = radius;
    nav->level = level;
    for (int i = 0; i < extra_rail_count && i < NAV_MAX_EXTRA_RAILS; i++) {
        nav->extra_rails[i][0] = extra_rails[i][0];
        nav->extra_rails[i][1] = extra_rails[i][1];
        nav->extra_rail_count++;
    }
    if (level->wall_count == 0 && level->stairs_count == 0 &&
        level->stairwell_count == 0) {
        return false;
    }
    Rect bounds = level_bounds(level);
    float pad = cell * 2.0f;
    nav->origin = origin;
    float maxx = ceilf((bounds.max.x + pad) / cell) * cell;
    float maxy = ceilf((bounds.max.y + pad) / cell) * cell;
    nav->cols = (int)((maxx - nav->origin.x) / cell);
    nav->rows = (int)((maxy - nav->origin.y) / cell);
    if (nav->cols <= 0 || nav->rows <= 0) return false;
    if (nav->cols > NAV_MAX_CELLS / nav->rows) return false;
    int total = nav->cols * nav->rows;
    if (total > NAV_MAX_CELLS) return false;

    for (int i = 0; i < level->door_count; i++) {
        const Door* door = &level->doors[i];
        const Wall* host = level_wall_by_id_const(level, door->wall);
        if (!host) continue;
        NavDoor nd;
        nd.center = level_door_center(level, door);
        nd.vertical = wall_is_vertical(host);
        nd.half = door->width * 0.5f;
        bool duplicate = false;
        for (int k = 0; k < nav->door_count; k++) {
            if (nav->doors[k].vertical == nd.vertical &&
                v2_dist(nav->doors[k].center, nd.center) < 0.05f) {
                if (nd.half > nav->doors[k].half) nav->doors[k].half = nd.half;
                duplicate = true;
                break;
            }
        }
        if (!duplicate && nav->door_count < LEVEL_MAX_DOORS) {
            nav->doors[nav->door_count++] = nd;
        }
    }

    /* Precompute each wall's solid spans once.  Recomputing them per cell
       made a dense multi-floor plan with dozens of doors take seconds. */
    static NavWallSpans spans[LEVEL_MAX_WALLS];
    static NavWallSpans solid_spans[LEVEL_MAX_WALLS];
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].detail) {
            spans[i].count = 0;
            solid_spans[i].count = 0;
            continue;
        }
        spans[i].count = wall_solid_spans_doors(
            nav->doors, nav->door_count, &level->walls[i], radius, spans[i].t0,
            spans[i].t1, NAV_SPANS_PER_WALL);
        solid_spans[i].count = wall_solid_spans_doors(
            nav->doors, nav->door_count, &level->walls[i], 0.0f,
            solid_spans[i].t0, solid_spans[i].t1, NAV_SPANS_PER_WALL);
    }

    Vec2 rails[NAV_MAX_RAILS][2];
    int rail_count = all_stair_rails(nav, rails, NAV_MAX_RAILS);

    /* Copy the finished solid spans onto the grid once, so every later
       clearance test avoids rebuilding them. */
    nav->solid_seg_count = 0;
    nav->solid_segs_complete = true;
    for (int i = 0; i < level->wall_count && nav->solid_segs_complete; i++) {
        const Wall* w = &level->walls[i];
        for (int k = 0; k < solid_spans[i].count; k++) {
            if (nav->solid_seg_count >= NAV_MAX_SOLID_SEGS) {
                nav->solid_segs_complete = false;
                break;
            }
            nav->solid_segs[nav->solid_seg_count++] = (NavSolidSeg){
                segment_point(w->a, w->b, solid_spans[i].t0[k]),
                segment_point(w->a, w->b, solid_spans[i].t1[k]),
            };
        }
    }
    for (int r = 0; r < rail_count; r++) {
        if (nav->solid_seg_count >= NAV_MAX_SOLID_SEGS) {
            nav->solid_segs_complete = false;
            break;
        }
        nav->solid_segs[nav->solid_seg_count++] =
            (NavSolidSeg){ rails[r][0], rails[r][1] };
    }

    static NavNearIndex near_index;
    nav_near_build(&near_index, nav, level, spans, solid_spans, rails,
                   rail_count);
    nav_rail_segments = rails;
    nav_rail_segment_count = rail_count;
    nav_near_index = &near_index;
    nav_near_grid = nav;

    static bool clear_cell[NAV_MAX_CELLS];
    static bool outside[NAV_MAX_CELLS];
    static int queue[NAV_MAX_CELLS];
    for (int y = 0; y < nav->rows; y++) {
        for (int x = 0; x < nav->cols; x++) {
            int i = y * nav->cols + x;
            Vec2 c = cell_center_xy(nav, x, y);
            clear_cell[i] =
                point_clear_near(level, spans, rails, &near_index, nav, c,
                                 radius);
            nav->open[i] = false;
        }
    }

    /* A placed player is the strongest statement about where walking is
       possible. Flood the clear cells connected to it, so a room assembled
       from several open line and rectangle shapes is navigable even though
       no single shape is a closed loop. Without a player, keep the closed or
       geometric-loop room test used when choosing a placement. */
    int player_cell = -1;
    if (level->player_present) {
        int px = (int)floorf((level->player_pos.x - nav->origin.x) / cell);
        int py = (int)floorf((level->player_pos.y - nav->origin.y) / cell);
        if (px >= 0 && py >= 0 && px < nav->cols && py < nav->rows) {
            player_cell = py * nav->cols + px;
        }
    }
    if (player_cell >= 0 && clear_cell[player_cell]) {
        int head = 0;
        int tail = 0;
        nav->open[player_cell] = true;
        queue[tail++] = player_cell;
        static const int dx4[4] = { 1, -1, 0, 0 };
        static const int dy4[4] = { 0, 0, 1, -1 };
        while (head < tail) {
            int i = queue[head++];
            int x = i % nav->cols;
            int y = i / nav->cols;
            Vec2 ci = cell_center_xy(nav, x, y);
            for (int d = 0; d < 4; d++) {
                int nx = x + dx4[d];
                int ny = y + dy4[d];
                if (nx < 0 || ny < 0 || nx >= nav->cols ||
                    ny >= nav->rows) {
                    continue;
                }
                int j = ny * nav->cols + nx;
                if (nav->open[j] || !clear_cell[j]) continue;
                if (!edge_clear_of_cached(level, spans, solid_spans, ci,
                                          cell_center_xy(nav, nx, ny),
                                          radius)) {
                    continue;
                }
                nav->open[j] = true;
                queue[tail++] = j;
            }
        }
    } else {
        /* With no player to seed from, open the closed/geometric-loop rooms
           plus anything the exterior cannot reach. That second part lets a
           visually closed hybrid room built from several open line and
           rectangle shapes accept the first player placement. */
        nav_collect_shape_loops(level);
        for (int i = 0; i < total; i++) {
            outside[i] = false;
            int x = i % nav->cols;
            int y = i / nav->cols;
            Vec2 c = cell_center_xy(nav, x, y);
            nav->open[i] = clear_cell[i] && nav_inside_shape_loop(c);
        }
        int head = 0;
        int tail = 0;
        for (int y = 0; y < nav->rows; y++) {
            for (int x = 0; x < nav->cols; x++) {
                if (x != 0 && y != 0 && x != nav->cols - 1 &&
                    y != nav->rows - 1) {
                    continue;
                }
                int i = y * nav->cols + x;
                if (clear_cell[i] && !outside[i]) {
                    outside[i] = true;
                    queue[tail++] = i;
                }
            }
        }
        static const int dx4[4] = { 1, -1, 0, 0 };
        static const int dy4[4] = { 0, 0, 1, -1 };
        while (head < tail) {
            int i = queue[head++];
            int x = i % nav->cols;
            int y = i / nav->cols;
            Vec2 ci = cell_center_xy(nav, x, y);
            for (int d = 0; d < 4; d++) {
                int nx = x + dx4[d];
                int ny = y + dy4[d];
                if (nx < 0 || ny < 0 || nx >= nav->cols ||
                    ny >= nav->rows) {
                    continue;
                }
                int j = ny * nav->cols + nx;
                if (outside[j] || !clear_cell[j]) continue;
                if (!edge_clear_of_cached(level, spans, solid_spans, ci,
                                          cell_center_xy(nav, nx, ny),
                                          radius)) {
                    continue;
                }
                outside[j] = true;
                queue[tail++] = j;
            }
        }
        for (int i = 0; i < total; i++) {
            if (clear_cell[i] && !outside[i]) nav->open[i] = true;
        }
    }

    /* Symmetric edge building: exercise each cardinal edge once and set the
       bit on both cells. Diagonals then require both cardinal halves open. */
    memset(nav->links, 0, (size_t)total);
    for (int y = 0; y < nav->rows; y++) {
        for (int x = 0; x < nav->cols; x++) {
            int i = y * nav->cols + x;
            if (!nav->open[i]) continue;
            Vec2 ci = cell_center_xy(nav, x, y);
            if (x + 1 < nav->cols && nav->open[i + 1] &&
                edge_clear_of_cached(level, spans, solid_spans, ci,
                                     cell_center_xy(nav, x + 1, y), radius)) {
                nav->links[i] |= 1u << 0;
                nav->links[i + 1] |= 1u << 1;
            }
            if (y + 1 < nav->rows && nav->open[i + nav->cols] &&
                edge_clear_of_cached(level, spans, solid_spans, ci,
                                     cell_center_xy(nav, x, y + 1), radius)) {
                nav->links[i] |= 1u << 2;
                nav->links[i + nav->cols] |= 1u << 3;
            }
        }
    }
    for (int y = 0; y < nav->rows; y++) {
        for (int x = 0; x < nav->cols; x++) {
            int i = y * nav->cols + x;
            if (!nav->open[i]) continue;
            Vec2 ci = cell_center_xy(nav, x, y);
            unsigned char links = nav->links[i];
            bool east = (links & (1u << 0)) != 0;
            bool west = (links & (1u << 1)) != 0;
            bool south = (links & (1u << 2)) != 0;
            if (x + 1 < nav->cols && y + 1 < nav->rows && east && south) {
                int j = i + nav->cols + 1;
                if (nav->open[j] &&
                    (nav->links[j] & (1u << 1)) &&
                    (nav->links[j] & (1u << 3)) &&
                    edge_clear_of_cached(level, spans, solid_spans, ci,
                                         cell_center_xy(nav, x + 1, y + 1),
                                         radius)) {
                    nav->links[i] |= 1u << 6;
                    nav->links[j] |= 1u << 5;
                }
            }
            if (x > 0 && y + 1 < nav->rows && west && south) {
                int j = i + nav->cols - 1;
                if (nav->open[j] &&
                    (nav->links[j] & (1u << 0)) &&
                    (nav->links[j] & (1u << 3)) &&
                    edge_clear_of_cached(level, spans, solid_spans, ci,
                                         cell_center_xy(nav, x - 1, y + 1),
                                         radius)) {
                    nav->links[i] |= 1u << 7;
                    nav->links[j] |= 1u << 4;
                }
            }
        }
    }

    /* Connected components: one BFS over the finished link graph gives an
       O(1) reachability answer for snapping and A*. */
    memset(nav->component, 0, (size_t)total * sizeof(nav->component[0]));
    uint16_t comp = 0;
    static const int dx8[8] = { 1, -1, 0, 0, 1, -1, 1, -1 };
    static const int dy8[8] = { 0, 0, 1, -1, -1, -1, 1, 1 };
    for (int seed = 0; seed < total; seed++) {
        if (!nav->open[seed] || nav->component[seed] != 0) continue;
        if (comp < UINT16_MAX) comp++;
        int head = 0;
        int tail = 0;
        nav->component[seed] = comp;
        queue[tail++] = seed;
        while (head < tail) {
            int cur = queue[head++];
            int cx = cur % nav->cols;
            int cy = cur / nav->cols;
            unsigned char mask = nav->links[cur];
            for (int d = 0; d < 8; d++) {
                if (!(mask & (1u << d))) continue;
                int nx = cx + dx8[d];
                int ny = cy + dy8[d];
                int nxt = ny * nav->cols + nx;
                if (nav->open[nxt] && nav->component[nxt] == 0) {
                    nav->component[nxt] = comp;
                    queue[tail++] = nxt;
                }
            }
        }
    }

    nav_near_index = NULL;
    nav_near_grid = NULL;
    nav_rail_segments = NULL;
    nav_rail_segment_count = 0;
    nav->built = true;
    return true;
}

bool nav_build_at(NavGrid* nav, const Level* level, float cell, float radius,
                  Vec2 origin) {
    return nav_build_internal(nav, level, cell, radius, origin, NULL, 0);
}

bool nav_build(NavGrid* nav, const Level* level, float cell, float radius) {
    if (!nav || !level || cell < 1.0f) return false;
    Rect bounds = level_bounds(level);
    float pad = cell * 2.0f;
    Vec2 origin = v2(floorf((bounds.min.x - pad) / cell) * cell,
                     floorf((bounds.min.y - pad) / cell) * cell);
    return nav_build_at(nav, level, cell, radius, origin);
}

bool nav_build_with_rails(NavGrid* nav, const Level* level, float cell,
                          float radius, const Vec2 extra_rails[][2],
                          int extra_rail_count) {
    if (!nav || !level || cell < 1.0f) return false;
    Rect bounds = level_bounds(level);
    float pad = cell * 2.0f;
    Vec2 origin = v2(floorf((bounds.min.x - pad) / cell) * cell,
                     floorf((bounds.min.y - pad) / cell) * cell);
    return nav_build_internal(nav, level, cell, radius, origin, extra_rails,
                              extra_rail_count);
}

int nav_cell_at(const NavGrid* nav, Vec2 p) {
    if (!nav || !nav->built) return -1;
    int x = (int)floorf((p.x - nav->origin.x) / nav->cell);
    int y = (int)floorf((p.y - nav->origin.y) / nav->cell);
    if (x < 0 || y < 0 || x >= nav->cols || y >= nav->rows) return -1;
    return y * nav->cols + x;
}

int nav_cell_at_world(const NavGrid* nav, Vec2 p) { return nav_cell_at(nav, p); }

Vec2 nav_cell_center(const NavGrid* nav, int index) {
    if (!nav || index < 0 || index >= nav->cols * nav->rows) {
        return v2(0.0f, 0.0f);
    }
    int x = index % nav->cols;
    int y = index / nav->cols;
    return v2(nav->origin.x + (x + 0.5f) * nav->cell,
              nav->origin.y + (y + 0.5f) * nav->cell);
}

bool nav_cell_valid(const NavGrid* nav, int index) {
    return nav && nav->built && index >= 0 && index < nav->cols * nav->rows;
}

bool nav_cell_is_open(const NavGrid* nav, int index) {
    return nav_cell_valid(nav, index) && nav->open[index];
}

uint16_t nav_cell_component(const NavGrid* nav, int index) {
    if (!nav_cell_is_open(nav, index)) return 0;
    return nav->component[index];
}

bool nav_cells_connected(const NavGrid* nav, int a, int b) {
    if (!nav_cell_is_open(nav, a) || !nav_cell_is_open(nav, b)) return false;
    if (a == b) return true;
    return nav->component[a] != 0 && nav->component[a] == nav->component[b];
}

static float heuristic(const NavGrid* nav, int a, int b) {
    int ax = a % nav->cols, ay = a / nav->cols;
    int bx = b % nav->cols, by = b / nav->cols;
    int dx = abs(ax - bx);
    int dy = abs(ay - by);
    int lo = dx < dy ? dx : dy;
    int hi = dx < dy ? dy : dx;
    return NAV_SQRT2 * (float)lo + (float)(hi - lo);
}

static void heap_swap(int* heap, float* heap_cost, int* heap_pos, int a,
                      int b) {
    int ca = heap[a];
    int cb = heap[b];
    float fa = heap_cost[a];
    heap[a] = cb;
    heap_cost[a] = heap_cost[b];
    heap_pos[cb] = a;
    heap[b] = ca;
    heap_cost[b] = fa;
    heap_pos[ca] = b;
}

static void heap_sift_up(int* heap, float* heap_cost, int* heap_pos, int i) {
    while (i > 0) {
        int p = (i - 1) / 2;
        if (heap_cost[p] <= heap_cost[i]) break;
        heap_swap(heap, heap_cost, heap_pos, p, i);
        i = p;
    }
}

static void heap_sift_down(int* heap, float* heap_cost, int* heap_pos,
                           int count, int i) {
    for (;;) {
        int l = i * 2 + 1;
        int r = l + 1;
        int m = i;
        if (l < count && heap_cost[l] < heap_cost[m]) m = l;
        if (r < count && heap_cost[r] < heap_cost[m]) m = r;
        if (m == i) break;
        heap_swap(heap, heap_cost, heap_pos, m, i);
        i = m;
    }
}

static void heap_push_or_set(int* heap, float* heap_cost, int* heap_pos,
                             int* count, int cell, float f) {
    int pos = heap_pos[cell];
    if (pos >= 0) {
        heap_cost[pos] = f;
        heap_sift_up(heap, heap_cost, heap_pos, pos);
        return;
    }
    int i = (*count)++;
    heap[i] = cell;
    heap_cost[i] = f;
    heap_pos[cell] = i;
    heap_sift_up(heap, heap_cost, heap_pos, i);
}

static int heap_pop(int* heap, float* heap_cost, int* heap_pos, int* count) {
    int top = heap[0];
    heap_pos[top] = -1;
    (*count)--;
    if (*count > 0) {
        heap[0] = heap[*count];
        heap_cost[0] = heap_cost[*count];
        heap_pos[heap[0]] = 0;
        heap_sift_down(heap, heap_cost, heap_pos, *count, 0);
    }
    return top;
}

/* Keep a path segment the full player radius away from every solid wall and
   stair rail. Door openings use their real width (no radius padding), so a
   path can still pass through a doorway, but it may not graze a jamb or a
   wall endpoint. */
static bool line_clear_full(const NavGrid* nav, Vec2 a, Vec2 b,
                            float radius) {
    const Level* level = nav->level;
    const NavDoor* doors = nav->doors;
    int door_count = nav->door_count;
    float minx = fminf(a.x, b.x) - radius;
    float maxx = fmaxf(a.x, b.x) + radius;
    float miny = fminf(a.y, b.y) - radius;
    float maxy = fmaxf(a.y, b.y) + radius;
    float t0[LEVEL_MAX_DOORS];
    float t1[LEVEL_MAX_DOORS];
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        if (w->detail) continue;
        float wx0 = fminf(w->a.x, w->b.x);
        float wx1 = fmaxf(w->a.x, w->b.x);
        float wy0 = fminf(w->a.y, w->b.y);
        float wy1 = fmaxf(w->a.y, w->b.y);
        if (wx1 < minx || wx0 > maxx || wy1 < miny || wy0 > maxy) continue;
        int n = wall_solid_spans_doors(doors, door_count, w, 0.0f, t0, t1,
                                       LEVEL_MAX_DOORS);
        for (int k = 0; k < n; k++) {
            Vec2 c = segment_point(w->a, w->b, t0[k]);
            Vec2 d = segment_point(w->a, w->b, t1[k]);
            if (segment_crosses(a, b, c, d)) return false;
            if (segment_distance(a, b, c, d) < radius - 0.001f) return false;
        }
    }
    Vec2 rails[NAV_MAX_RAILS][2];
    int rail_count = all_stair_rails(nav, rails, NAV_MAX_RAILS);
    for (int i = 0; i < rail_count; i++) {
        if (segment_crosses(a, b, rails[i][0], rails[i][1])) return false;
        if (segment_distance(a, b, rails[i][0], rails[i][1]) <
            radius - 0.001f) {
            return false;
        }
    }
    return true;
}

static bool nav_line_clear_of_walls(const NavGrid* nav, Vec2 a, Vec2 b,
                                    float radius) {
    if (nav->solid_segs_complete) {
        float minx = fminf(a.x, b.x) - radius;
        float maxx = fmaxf(a.x, b.x) + radius;
        float miny = fminf(a.y, b.y) - radius;
        float maxy = fmaxf(a.y, b.y) + radius;
        float thresh = radius - 0.001f;
        for (int i = 0; i < nav->solid_seg_count; i++) {
            Vec2 c = nav->solid_segs[i].a;
            Vec2 d = nav->solid_segs[i].b;
            if (fmaxf(c.x, d.x) < minx || fminf(c.x, d.x) > maxx ||
                fmaxf(c.y, d.y) < miny || fminf(c.y, d.y) > maxy) {
                continue;
            }
            if (segment_crosses(a, b, c, d)) return false;
            if (segment_distance(a, b, c, d) < thresh) return false;
        }
        return true;
    }
    if (!nav->level) return false;
    return line_clear_full(nav, a, b, radius);
}

bool nav_segment_uncrossed(const NavGrid* nav, Vec2 a, Vec2 b) {
    if (!nav || !nav->level) return false;
    if (nav->solid_segs_complete) {
        float minx = fminf(a.x, b.x) - 0.001f;
        float maxx = fmaxf(a.x, b.x) + 0.001f;
        float miny = fminf(a.y, b.y) - 0.001f;
        float maxy = fmaxf(a.y, b.y) + 0.001f;
        for (int i = 0; i < nav->solid_seg_count; i++) {
            Vec2 c = nav->solid_segs[i].a;
            Vec2 d = nav->solid_segs[i].b;
            if (fmaxf(c.x, d.x) < minx || fminf(c.x, d.x) > maxx ||
                fmaxf(c.y, d.y) < miny || fminf(c.y, d.y) > maxy) {
                continue;
            }
            if (segment_crosses(a, b, c, d)) return false;
        }
        return true;
    }
    const Level* level = nav->level;
    float t0[LEVEL_MAX_DOORS];
    float t1[LEVEL_MAX_DOORS];
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        if (w->detail) continue;
        int n = wall_solid_spans_doors(nav->doors, nav->door_count, w, 0.0f,
                                       t0, t1, LEVEL_MAX_DOORS);
        for (int k = 0; k < n; k++) {
            Vec2 c = segment_point(w->a, w->b, t0[k]);
            Vec2 d = segment_point(w->a, w->b, t1[k]);
            if (segment_crosses(a, b, c, d)) return false;
        }
    }
    Vec2 rails[NAV_MAX_RAILS][2];
    int rail_count = all_stair_rails(nav, rails, NAV_MAX_RAILS);
    for (int i = 0; i < rail_count; i++) {
        if (segment_crosses(a, b, rails[i][0], rails[i][1])) return false;
    }
    return true;
}

int nav_nearest_open_cell_clear(const NavGrid* nav, Vec2 p, int max_rings,
                                uint16_t prefer_component) {
    if (!nav || !nav->built) return -1;
    int cx = (int)floorf((p.x - nav->origin.x) / nav->cell);
    int cy = (int)floorf((p.y - nav->origin.y) / nav->cell);
    if (cx >= 0 && cy >= 0 && cx < nav->cols && cy < nav->rows) {
        int cell = cy * nav->cols + cx;
        if (nav_cell_is_open(nav, cell) &&
            (prefer_component == 0 ||
             nav_cell_component(nav, cell) == prefer_component)) {
            return cell;
        }
    }
    if (max_rings < 1) max_rings = 1;
    int x0 = cx - max_rings;
    int x1 = cx + max_rings;
    int y0 = cy - max_rings;
    int y1 = cy + max_rings;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= nav->cols) x1 = nav->cols - 1;
    if (y1 >= nav->rows) y1 = nav->rows - 1;
    int best_cell = -1;
    float best_dist = INFINITY;
    /* Rank candidates by confidence: same side of walls and same component
       first, then same side, then component only, then any open cell. */
    for (int tier = 0; tier < 4; tier++) {
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                int cell = y * nav->cols + x;
                if (!nav->open[cell]) continue;
                bool comp_ok = prefer_component == 0 ||
                               nav_cell_component(nav, cell) ==
                                   prefer_component;
                Vec2 c = cell_center_xy(nav, x, y);
                bool same_side = true;
                if (tier == 0) {
                    if (!comp_ok) continue;
                    same_side = nav_segment_uncrossed(nav, p, c);
                    if (!same_side) continue;
                } else if (tier == 1) {
                    same_side = nav_segment_uncrossed(nav, p, c);
                    if (!same_side) continue;
                } else if (tier == 2) {
                    if (!comp_ok) continue;
                }
                float d = v2_dist(p, c);
                if (d < best_dist) {
                    best_dist = d;
                    best_cell = cell;
                }
            }
        }
        if (best_cell >= 0) return best_cell;
    }
    return -1;
}

bool nav_line_clear(const NavGrid* nav, Vec2 a, Vec2 b) {
    if (!nav || !nav->level) return false;
    if (!nav_line_clear_of_walls(nav, a, b, nav->radius)) return false;
    int x = (int)floorf((a.x - nav->origin.x) / nav->cell);
    int y = (int)floorf((a.y - nav->origin.y) / nav->cell);
    int ex = (int)floorf((b.x - nav->origin.x) / nav->cell);
    int ey = (int)floorf((b.y - nav->origin.y) / nav->cell);
    if (x < 0 || y < 0 || x >= nav->cols || y >= nav->rows) return false;
    if (ex < 0 || ey < 0 || ex >= nav->cols || ey >= nav->rows) return false;
    if (!nav->open[y * nav->cols + x] || !nav->open[ey * nav->cols + ex]) {
        return false;
    }
    if (x == ex && y == ey) return true;

    float dx = b.x - a.x;
    float dy = b.y - a.y;
    int sx = dx > 0.0f ? 1 : (dx < 0.0f ? -1 : 0);
    int sy = dy > 0.0f ? 1 : (dy < 0.0f ? -1 : 0);
    float t_dx = sx != 0 ? fabsf(nav->cell / dx) : FLT_MAX;
    float t_dy = sy != 0 ? fabsf(nav->cell / dy) : FLT_MAX;
    float t_max_x = FLT_MAX;
    if (sx > 0) t_max_x = (nav->origin.x + (float)(x + 1) * nav->cell - a.x) / dx;
    else if (sx < 0) t_max_x = (nav->origin.x + (float)x * nav->cell - a.x) / dx;
    float t_max_y = FLT_MAX;
    if (sy > 0) t_max_y = (nav->origin.y + (float)(y + 1) * nav->cell - a.y) / dy;
    else if (sy < 0) t_max_y = (nav->origin.y + (float)y * nav->cell - a.y) / dy;

    int budget = abs(ex - x) + abs(ey - y) + 2;
    while ((x != ex || y != ey) && budget-- > 0) {
        if (x == ex) t_max_x = FLT_MAX;
        if (y == ey) t_max_y = FLT_MAX;
        /* A ray through an exact cell corner only touches the two side cells
           at a single point. Step both axes together so the corner cell is
           not mistaken for a blocked interior the way a one-axis tie would. */
        if (fabsf(t_max_x - t_max_y) <= 1e-6f) {
            x += sx;
            y += sy;
            t_max_x += t_dx;
            t_max_y += t_dy;
        } else if (t_max_x < t_max_y) {
            x += sx;
            t_max_x += t_dx;
        } else {
            y += sy;
            t_max_y += t_dy;
        }
        if (x < 0 || y < 0 || x >= nav->cols || y >= nav->rows) return false;
        if (!nav->open[y * nav->cols + x]) return false;
    }
    return x == ex && y == ey;
}

/* Exact Liang-Barsky clip of a segment against a rect. */
static bool segment_clip_rect(Vec2 a, Vec2 b, Rect r, float* out_t0,
                              float* out_t1) {
    float t0 = 0.0f, t1 = 1.0f;
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    const float p[4] = { -dx, dx, -dy, dy };
    const float q[4] = { a.x - r.min.x, r.max.x - a.x,
                         a.y - r.min.y, r.max.y - a.y };
    for (int i = 0; i < 4; i++) {
        if (fabsf(p[i]) <= 1e-6f) {
            if (q[i] < 0.0f) return false;
            continue;
        }
        float t = q[i] / p[i];
        if (p[i] < 0.0f) {
            if (t > t1) return false;
            if (t > t0) t0 = t;
        } else {
            if (t < t0) return false;
            if (t < t1) t1 = t;
        }
    }
    if (t0 > t1) return false;
    *out_t0 = t0;
    *out_t1 = t1;
    return true;
}

/* A stair run is open floor to the nav grid, so a line-of-sight shortcut can
   cut diagonally across its treads and read as a spike. Keep shortcuts that
   pass through a stair run's interior axis-aligned; the raw A* route already
   follows the run. */
static bool stair_shortcut_ok(const NavGrid* nav, Vec2 a, Vec2 b) {
    if (!nav->level) return true;
    for (int i = 0; i < nav->level->stairs_count; i++) {
        const Stairs* st = &nav->level->stairs[i];
        if (st->dir == STAIRS_V && fabsf(a.x - b.x) < 0.01f) continue;
        if (st->dir == STAIRS_H && fabsf(a.y - b.y) < 0.01f) continue;
        Rect r = level_stairs_rect(st);
        float t0 = 0.0f, t1 = 0.0f;
        if (!segment_clip_rect(a, b, r, &t0, &t1)) continue;
        Vec2 p0 = v2_lerp(a, b, t0);
        Vec2 p1 = v2_lerp(a, b, t1);
        /* Reject non-axis-aligned shortcuts that cut across a stair run. */
        if (v2_dist(p0, p1) > 2.0f) return false;
    }
    return true;
}

int nav_filter_path(const NavGrid* nav, const int* cells, int count, Vec2* out,
                    int max) {
    if (!nav || !cells || !out || count <= 0 || max <= 0) return 0;
    Vec2 pts[NAV_MAX_PATH];
    int n = 0;
    for (int i = 0; i < count && n < NAV_MAX_PATH; i++) {
        Vec2 p = nav_cell_center(nav, cells[i]);
        if (n == 0 || !v2_equal(p, pts[n - 1], 0.01f)) pts[n++] = p;
    }
    if (n == 0) return 0;
    if (n == 1) {
        out[0] = pts[0];
        return max > 0 ? 1 : 0;
    }
    int fn = 0;
    Vec2 filtered[NAV_MAX_PATH];
    filtered[fn++] = pts[0];
    int last = 0;
    while (last < n - 1 && fn < NAV_MAX_PATH) {
        int next = last + 1;
        for (int j = n - 1; j > last + 1; j--) {
            if (nav_line_clear(nav, pts[last], pts[j]) &&
                stair_shortcut_ok(nav, pts[last], pts[j])) {
                next = j;
                break;
            }
        }
        filtered[fn++] = pts[next];
        last = next;
    }
    int take = fn < max ? fn : max;
    for (int i = 0; i < take; i++) out[i] = filtered[i];
    return take;
}

int nav_center_doors(const NavGrid* nav, const Vec2* pts, int count, Vec2* out,
                     bool* out_pinned, int max) {
    if (!nav || !pts || !out || count <= 0 || max <= 0) return 0;
    Vec2 warped[NAV_MAX_PATH];
    int fn = count < NAV_MAX_PATH ? count : NAV_MAX_PATH;
    for (int i = 0; i < fn; i++) warped[i] = pts[i];
    if (out_pinned) {
        for (int i = 0; i < fn; i++) out_pinned[i] = false;
    }
    if (fn == 1) {
        out[0] = warped[0];
        return 1;
    }
    /* A door centre is usually a few grid units off the natural crossing.
       Shifting only the crossing point makes a small S-bend. Warp a window of
       filtered points toward the door axis first, so the lane change is
       spread over many segments and the crossing itself stays centred. Each
       warp is validated, so a shift cannot push a vertex into a wall. */
    for (int d = 0; d < nav->door_count; d++) {
        const NavDoor* nd = &nav->doors[d];
        for (int i = 0; i < fn - 1; i++) {
            Vec2 a = warped[i];
            Vec2 b = warped[i + 1];
            float t;
            float across;
            if (nd->vertical) {
                if (fabsf(b.x - a.x) < 0.0001f) continue;
                t = (nd->center.x - a.x) / (b.x - a.x);
                across = a.y + (b.y - a.y) * t;
            } else {
                if (fabsf(b.y - a.y) < 0.0001f) continue;
                t = (nd->center.y - a.y) / (b.y - a.y);
                across = a.x + (b.x - a.x) * t;
            }
            /* A filtered polyline can put a vertex exactly on the door
               plane. Treat the endpoint as a crossing too, or that route is
               never centred and keeps the off-centre lane. */
            if (t < -0.001f || t > 1.001f) continue;
            if (fabsf(across - (nd->vertical ? nd->center.y : nd->center.x)) >
                nd->half) {
                continue;
            }
            float delta = (nd->vertical ? nd->center.y : nd->center.x) - across;
            if (fabsf(delta) < 0.01f) break;
            const float radius = 40.0f;
            for (int j = 1; j < fn - 1; j++) {
                float dist = v2_dist(warped[j], nd->center);
                if (dist >= radius) continue;
                float w = 1.0f - dist / radius;
                w = w * w * (3.0f - 2.0f * w);
                Vec2 candidate = warped[j];
                if (nd->vertical) candidate.y += delta * w;
                else candidate.x += delta * w;
                bool ok = nav_line_clear(nav, warped[j - 1], candidate) &&
                          nav_line_clear(nav, candidate, warped[j + 1]);
                if (!ok) {
                    candidate = warped[j];
                    if (nd->vertical) candidate.y += delta * w * 0.5f;
                    else candidate.x += delta * w * 0.5f;
                    ok = nav_line_clear(nav, warped[j - 1], candidate) &&
                         nav_line_clear(nav, candidate, warped[j + 1]);
                }
                if (ok) warped[j] = candidate;
            }
            break;
        }
    }

    /* Route through the centre of each doorway the warped polyline crosses.
       Add a short approach and exit point on the door normal so the path
       crosses the opening straight and the curve can stay smooth there. */
    Vec2 routed[NAV_MAX_PATH];
    bool routed_pinned[NAV_MAX_PATH];
    for (int i = 0; i < NAV_MAX_PATH; i++) routed_pinned[i] = false;
    bool door_done[LEVEL_MAX_DOORS] = { false };
    int rn = 0;
    routed[rn++] = warped[0];
    for (int i = 0; i < fn - 1; i++) {
        Vec2 a = warped[i];
        Vec2 b = warped[i + 1];
        float hits[LEVEL_MAX_DOORS];
        int hit_doors[LEVEL_MAX_DOORS];
        int hit_count = 0;
        for (int d = 0; d < nav->door_count; d++) {
            const NavDoor* nd = &nav->doors[d];
            float t;
            float across;
            if (nd->vertical) {
                if (fabsf(b.x - a.x) < 0.0001f) continue;
                t = (nd->center.x - a.x) / (b.x - a.x);
                across = a.y + (b.y - a.y) * t;
            } else {
                if (fabsf(b.y - a.y) < 0.0001f) continue;
                t = (nd->center.y - a.y) / (b.y - a.y);
                across = a.x + (b.x - a.x) * t;
            }
            if (t < -0.001f || t > 1.001f) continue;
            if (fabsf(across - (nd->vertical ? nd->center.y : nd->center.x)) >
                nd->half + 4.0f) {
                continue;
            }
            int at = hit_count;
            while (at > 0 && hits[at - 1] > t) {
                hits[at] = hits[at - 1];
                hit_doors[at] = hit_doors[at - 1];
                at--;
            }
            hits[at] = t;
            hit_doors[at] = d;
            hit_count++;
        }
        for (int h = 0; h < hit_count && rn + 3 < NAV_MAX_PATH; h++) {
            int door_id = hit_doors[h];
            if (door_done[door_id]) continue;
            door_done[door_id] = true;
            const NavDoor* nd = &nav->doors[door_id];
            Vec2 normal = nd->vertical ? v2(1.0f, 0.0f) : v2(0.0f, 1.0f);
            if (v2_dot(v2_sub(b, a), normal) < 0.0f) {
                normal = v2_scale(normal, -1.0f);
            }
            float t_hit = hits[h];
            float across = nd->vertical
                               ? a.y + (b.y - a.y) * t_hit
                               : a.x + (b.x - a.x) * t_hit;
            float residual = fabsf(across - (nd->vertical ? nd->center.y
                                                          : nd->center.x));
            /* The warp already brought the natural crossing close to the
               centre. Insert only the centre point there; adding the full
               approach/exit plateau would create the little S-bend. */
            if (residual < 1.0f) {
                if (v2_dist(nd->center, routed[rn - 1]) > 0.02f) {
                    routed_pinned[rn] = true;
                    routed[rn++] = nd->center;
                }
                continue;
            }
            Vec2 p0 = h == 0
                          ? a
                          : v2_lerp(a, b, (hits[h - 1] + hits[h]) * 0.5f);
            Vec2 p3 = h == hit_count - 1
                          ? b
                          : v2_lerp(a, b, (hits[h] + hits[h + 1]) * 0.5f);
            float span = v2_dist(p0, p3);
            float tangent = fmaxf(2.0f, span * 0.5f);
            Vec2 sum = v2_scale(
                v2_sub(v2_scale(nd->center, 8.0f), v2_add(p0, p3)),
                1.0f / 3.0f);
            Vec2 diff = v2_add(v2_scale(normal, (4.0f / 3.0f) * tangent),
                               v2_sub(p0, p3));
            Vec2 p1 = v2_scale(v2_sub(sum, diff), 0.5f);
            Vec2 p2 = v2_scale(v2_add(sum, diff), 0.5f);
            int steps = (int)ceilf(span / 0.5f);
            if (steps < 8) steps = 8;
            if (steps > 64) steps = 64;
            /* An even sample count lands on t = 0.5, the door centre. */
            if (steps & 1) steps++;

            /* The cubic passes through the door centre with a tangent along
               the door normal. Use it when every piece clears walls and open
               cells; that removes the S-bend a straight insertion leaves. */
            Vec2 curve[96];
            int cn = 0;
            curve[cn++] = p0;
            for (int k = 1; k <= steps; k++) {
                float t = (float)k / (float)steps;
                float u = 1.0f - t;
                Vec2 q = v2_add(
                    v2_add(v2_scale(p0, u * u * u),
                           v2_scale(p1, 3.0f * u * u * t)),
                    v2_add(v2_scale(p2, 3.0f * u * t * t),
                           v2_scale(p3, t * t * t)));
                if (v2_dist(q, curve[cn - 1]) > 0.02f) curve[cn++] = q;
            }
            bool curve_clear = cn >= 2;
            for (int k = 1; curve_clear && k < cn; k++) {
                if (!nav_line_clear(nav, curve[k - 1], curve[k])) {
                    curve_clear = false;
                }
            }
            if (curve_clear) {
                for (int k = 1; k < cn && rn < NAV_MAX_PATH; k++) {
                    bool last_point = h == hit_count - 1 && k == cn - 1;
                    routed_pinned[rn] = !last_point;
                    routed[rn++] = curve[k];
                }
            } else {
                float approach = fmaxf(10.0f, nav->radius + 4.0f);
                float d_before =
                    fminf(approach, fmaxf(1.0f, v2_dist(p0, nd->center) * 0.45f));
                float d_after =
                    fminf(approach, fmaxf(1.0f, v2_dist(nd->center, p3) * 0.45f));
                const float scales[2] = { 1.0f, 0.5f };
                Vec2 insert[3];
                bool pin_insert[3] = { false, false, false };
                int ins_n = 0;
                for (int s = 0; s < 2; s++) {
                    Vec2 cand = v2_sub(nd->center,
                                       v2_scale(normal, d_before * scales[s]));
                    if (v2_dist(cand, routed[rn - 1]) <= 0.02f) break;
                    if (nav_line_clear(nav, routed[rn - 1], cand) &&
                        nav_line_clear(nav, cand, nd->center)) {
                        insert[ins_n] = cand;
                        ins_n++;
                        break;
                    }
                }
                if (ins_n > 0 ||
                    nav_line_clear(nav, routed[rn - 1], nd->center)) {
                    insert[ins_n] = nd->center;
                    pin_insert[ins_n] = true;
                    ins_n++;
                }
                Vec2 tail = ins_n > 0 ? insert[ins_n - 1] : routed[rn - 1];
                for (int s = 0; s < 2; s++) {
                    Vec2 cand = v2_add(nd->center,
                                       v2_scale(normal, d_after * scales[s]));
                    if (v2_dist(cand, tail) <= 0.02f) break;
                    if (nav_line_clear(nav, tail, cand) &&
                        nav_line_clear(nav, cand, p3)) {
                        if (ins_n < 3) {
                            insert[ins_n] = cand;
                            pin_insert[ins_n] = false;
                            ins_n++;
                        }
                        break;
                    }
                }
                for (int k = 0; k < ins_n && rn < NAV_MAX_PATH; k++) {
                    if (v2_dist(insert[k], routed[rn - 1]) > 0.02f) {
                        routed_pinned[rn] = pin_insert[k];
                        routed[rn++] = insert[k];
                    }
                }
            }
        }
        if (v2_dist(b, routed[rn - 1]) > 0.02f && rn < NAV_MAX_PATH) {
            routed[rn++] = b;
        }
    }
    int take = rn < max ? rn : max;
    for (int i = 0; i < take; i++) out[i] = routed[i];
    if (out_pinned) {
        for (int i = 0; i < take; i++) out_pinned[i] = routed_pinned[i];
    }
    return take;
}

/* Round the corners of a filtered open-cell polyline. A quadratic arc never
   leaves the corner's own triangle, so it cannot loop or overshoot like a
   spline. Start with the widest pleasant radius and shrink just that corner
   until its arc stays clear of walls and open cells. pinned marks points that
   must not move; tight_flags chooses the tighter waypoint arc. */
int nav_round_polyline_ex(const NavGrid* nav, const Vec2* filtered, int fn,
                          float radius_cap, float tight_radius_cap,
                          float tight_max_dev, const bool* pinned,
                          const bool* tight_flags, Vec2* out, int max) {
    if (!nav || !filtered || !out || fn <= 0 || max <= 0) return 0;
    Vec2 smooth[NAV_MAX_PATH];
    int sn = 0;
    smooth[sn++] = filtered[0];
    for (int i = 1; i < fn - 1 && sn < NAV_MAX_PATH; i++) {
        Vec2 prev = filtered[i - 1];
        Vec2 cur = filtered[i];
        Vec2 next = filtered[i + 1];
        if (pinned && pinned[i]) {
            if (v2_dist(cur, smooth[sn - 1]) > 0.02f) smooth[sn++] = cur;
            continue;
        }
        float l0 = v2_dist(prev, cur);
        float l1 = v2_dist(cur, next);
        if (l0 < 0.001f || l1 < 0.001f) continue;
        Vec2 d0 = v2_scale(v2_sub(cur, prev), 1.0f / l0);
        Vec2 d1 = v2_scale(v2_sub(next, cur), 1.0f / l1);
        float dot = v2_dot(d0, d1);
        if (dot < -1.0f) dot = -1.0f;
        if (dot > 1.0f) dot = 1.0f;
        if (dot > 0.996f) {
            if (v2_dist(cur, smooth[sn - 1]) > 0.02f) smooth[sn++] = cur;
            continue;
        }
        float angle = acosf(dot);
        float cap = radius_cap;
        float max_deviation = 0.0f;
        if (tight_flags && tight_flags[i]) {
            cap = tight_radius_cap;
            max_deviation = tight_max_dev;
        }
        float wanted = 10.0f * (0.25f + 0.75f * (1.0f - angle / 3.14159265f));
        if (cap > 0.0f && wanted > cap) wanted = cap;
        if (max_deviation > 0.0f) {
            /* Keep the arc within max_deviation of the vertex so a rounded
               waypoint joint still passes through the waypoint's pop radius. */
            float half = (3.14159265f - angle) * 0.5f;
            float sin_half = sinf(half);
            if (sin_half > 0.0001f) {
                float dev = 1.0f / sin_half - 1.0f;
                if (dev > 0.0001f) {
                    float dev_cap = max_deviation / dev;
                    if (wanted > dev_cap) wanted = dev_cap;
                }
            }
        }
        float limit = fminf(l0, l1) * 0.45f;
        if (wanted > limit) wanted = limit;
        if (wanted < 0.2f) {
            if (v2_dist(cur, smooth[sn - 1]) > 0.02f) smooth[sn++] = cur;
            continue;
        }
        const float scale_down[5] = { 1.0f, 0.6f, 0.35f, 0.2f, 0.08f };
        bool placed = false;
        for (int si = 0; si < 5 && !placed; si++) {
            float radius = wanted * scale_down[si];
            if (radius < 0.2f) continue;
            Vec2 a = v2_sub(cur, v2_scale(d0, radius));
            Vec2 b = v2_add(cur, v2_scale(d1, radius));
            Vec2 arc[52];
            int an = 0;
            arc[an++] = a;
            int steps = (int)ceilf(radius / 0.5f);
            if (steps < 8) steps = 8;
            if (steps > 48) steps = 48;
            for (int k = 1; k <= steps && an < 51; k++) {
                float t = (float)k / (float)steps;
                float u = 1.0f - t;
                Vec2 q = v2_add(
                    v2_add(v2_scale(a, u * u), v2_scale(cur, 2.0f * u * t)),
                    v2_scale(b, t * t));
                if (v2_dist(q, arc[an - 1]) > 0.02f) arc[an++] = q;
            }
            bool clear = an >= 2;
            for (int k = 1; clear && k < an; k++) {
                if (!nav_line_clear(nav, arc[k - 1], arc[k])) clear = false;
            }
            if (!clear) continue;
            for (int k = 0; k < an; k++) {
                if (v2_dist(arc[k], smooth[sn - 1]) > 0.02f) {
                    smooth[sn++] = arc[k];
                    if (sn >= NAV_MAX_PATH) break;
                }
            }
            placed = true;
        }
        if (!placed && sn < NAV_MAX_PATH &&
            v2_dist(cur, smooth[sn - 1]) > 0.02f) {
            smooth[sn++] = cur;
        }
    }
    if (sn < NAV_MAX_PATH &&
        v2_dist(filtered[fn - 1], smooth[sn - 1]) > 0.02f) {
        smooth[sn++] = filtered[fn - 1];
    }
    if (sn < 2) {
        int take = fn < max ? fn : max;
        for (int i = 0; i < take; i++) out[i] = filtered[i];
        return take;
    }
    int take = sn < max ? sn : max;
    for (int i = 0; i < take; i++) out[i] = smooth[i];
    return take;
}

int nav_smooth_path(const NavGrid* nav, const int* cells, int count, Vec2* out,
                    int max) {
    if (!nav || !cells || !out || count <= 0 || max <= 0) return 0;
    Vec2 filtered[NAV_MAX_PATH];
    int fn = nav_filter_path(nav, cells, count, filtered, NAV_MAX_PATH);
    if (fn <= 0) return 0;
    Vec2 routed[NAV_MAX_PATH];
    bool pinned[NAV_MAX_PATH];
    int rn = nav_center_doors(nav, filtered, fn, routed, pinned,
                              NAV_MAX_PATH);
    if (rn <= 0) return 0;
    return nav_round_polyline_ex(nav, routed, rn, 10.0f, 0.0f, 0.0f, pinned,
                                 NULL, out, max);
}

int nav_smooth_polyline(const NavGrid* nav, const Vec2* pts, int count,
                        Vec2* out, int max) {
    if (!nav || !pts || !out || count <= 0 || max <= 0) return 0;
    Vec2 filtered[NAV_MAX_PATH];
    int fn = 0;
    for (int i = 0; i < count && fn < NAV_MAX_PATH; i++) {
        if (fn == 0 || !v2_equal(pts[i], filtered[fn - 1], 0.01f)) {
            filtered[fn++] = pts[i];
        }
    }
    if (fn == 0) return 0;
    if (fn == 1) {
        out[0] = filtered[0];
        return 1;
    }
    return nav_round_polyline_ex(nav, filtered, fn, 10.0f, 0.0f, 0.0f, NULL,
                                 NULL, out, max);
}

int nav_round_waypoints(const NavGrid* nav, const Vec2* pts, int count,
                        Vec2* out, int max) {
    if (!nav || !pts || !out || count <= 0 || max <= 0) return 0;
    Vec2 filtered[NAV_MAX_PATH];
    int fn = 0;
    for (int i = 0; i < count && fn < NAV_MAX_PATH; i++) {
        if (fn == 0 || !v2_equal(pts[i], filtered[fn - 1], 0.01f)) {
            filtered[fn++] = pts[i];
        }
    }
    if (fn == 0) return 0;
    if (fn == 1) {
        out[0] = filtered[0];
        return 1;
    }
    return nav_round_polyline_ex(nav, filtered, fn, 5.0f, 5.0f, 1.8f, NULL,
                                 NULL, out, max);
}

int nav_find_path(const NavGrid* nav, int start, int goal, int* out, int max) {
    if (!nav_cell_is_open(nav, start) || !nav_cell_is_open(nav, goal)) return 0;
    if (start == goal) {
        if (max > 0) out[0] = start;
        return max > 0 ? 1 : 0;
    }
    if (nav->component[start] != 0 &&
        nav->component[start] != nav->component[goal]) {
        return 0;
    }
    static uint32_t search_gen = 0;
    static uint32_t cell_gen[NAV_MAX_CELLS];
    static int came_from[NAV_MAX_CELLS];
    static float g_score[NAV_MAX_CELLS];
    static bool closed[NAV_MAX_CELLS];
    static int heap[NAV_MAX_CELLS];
    static float heap_cost[NAV_MAX_CELLS];
    static int heap_pos[NAV_MAX_CELLS];

    search_gen++;
    if (search_gen == 0) {
        memset(cell_gen, 0, sizeof cell_gen);
        search_gen = 1;
    }
#define NAV_TOUCH(cell)                                                        \
    do {                                                                       \
        int _c = (cell);                                                       \
        if (cell_gen[_c] != search_gen) {                                      \
            cell_gen[_c] = search_gen;                                         \
            came_from[_c] = -1;                                                \
            g_score[_c] = INFINITY;                                            \
            closed[_c] = false;                                                \
            heap_pos[_c] = -1;                                                 \
        }                                                                      \
    } while (0)

    NAV_TOUCH(start);
    NAV_TOUCH(goal);
    g_score[start] = 0.0f;
    int heap_count = 0;
    heap_push_or_set(heap, heap_cost, heap_pos, &heap_count, start,
                     heuristic(nav, start, goal));
    bool found = false;
    while (heap_count > 0) {
        int current = heap_pop(heap, heap_cost, heap_pos, &heap_count);
        if (closed[current]) continue;
        if (current == goal) {
            found = true;
            break;
        }
        closed[current] = true;
        int cx = current % nav->cols;
        int cy = current / nav->cols;
        for (int dir = 0; dir < 8; dir++) {
            /* 0=E, 1=W, 2=S, 3=N, 4=NE, 5=NW, 6=SE, 7=SW. This must match
               the bit assignment used by the link builder exactly. */
            int nx = cx + ((dir == 0 || dir == 4 || dir == 6) ? 1
                           : (dir == 1 || dir == 5 || dir == 7) ? -1
                                                               : 0);
            int ny = cy + ((dir == 2 || dir == 6 || dir == 7) ? 1
                           : (dir == 3 || dir == 4 || dir == 5) ? -1
                                                               : 0);
            if (nx < 0 || ny < 0 || nx >= nav->cols || ny >= nav->rows) {
                continue;
            }
            int next = ny * nav->cols + nx;
            if (!(nav->links[current] & (1u << dir))) continue;
            NAV_TOUCH(next);
            if (closed[next]) continue;
            float step = dir < 4 ? 1.0f : NAV_SQRT2;
            float tentative = g_score[current] + step;
            if (tentative >= g_score[next]) continue;
            g_score[next] = tentative;
            came_from[next] = current;
            float f = tentative + heuristic(nav, next, goal) * 1.0005f;
            heap_push_or_set(heap, heap_cost, heap_pos, &heap_count, next, f);
        }
    }
#undef NAV_TOUCH
    if (!found) return 0;
    int reversed[NAV_MAX_PATH];
    int count = 0;
    int cell = goal;
    while (cell >= 0 && count < NAV_MAX_PATH) {
        reversed[count++] = cell;
        if (cell == start) break;
        cell = came_from[cell];
    }
    if (count == 0 || reversed[count - 1] != start) return 0;
    int n = count < max ? count : max;
    for (int i = 0; i < n; i++) out[i] = reversed[count - 1 - i];
    return n;
}
