#ifndef GEOM_H
#define GEOM_H

#include <stdbool.h>

typedef struct {
    float x, y;
} Vec2;

/* A 2D map point plus a continuous floor elevation. Floors sit at whole
   numbers (1F = 0, 2F = 1) and mid-landings at the halves between them. */
typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    Vec2 min, max;
} Rect;

Vec2 v2(float x, float y);
Vec3 v3(float x, float y, float z);
Vec2 v3_xy(Vec3 p);
Vec3 v3_lerp(Vec3 a, Vec3 b, float t);
float v3_dist_2d(Vec3 a, Vec3 b);
/* Distance with the vertical axis scaled into world units. */
float v3_dist_scaled(Vec3 a, Vec3 b, float z_scale);

Vec2 v2_add(Vec2 a, Vec2 b);
Vec2 v2_sub(Vec2 a, Vec2 b);
Vec2 v2_scale(Vec2 a, float s);
float v2_dot(Vec2 a, Vec2 b);
float v2_len(Vec2 a);
float v2_dist(Vec2 a, Vec2 b);
Vec2 v2_lerp(Vec2 a, Vec2 b, float t);
bool v2_equal(Vec2 a, Vec2 b, float eps);

float clampf(float v, float lo, float hi);
float lerpf(float a, float b, float t);

/* Orthogonal cursor constraint. Chooses horizontal when |dx| > |dy|,
   otherwise vertical, then snaps the free coordinate to grid. */
Vec2 snap_ortho(Vec2 anchor, Vec2 cursor, float grid);
Vec2 snap_grid(Vec2 p, float grid);

bool rect_contains(Rect r, Vec2 p);
bool rect_overlaps(Rect a, Rect b);
/* Strict overlap: a shared edge or corner is not an overlap. */
bool rect_overlaps_area(Rect a, Rect b);
bool segment_intersects_rect(Vec2 a, Vec2 b, Rect r);
Rect rect_from_points(Vec2 a, Vec2 b);

float point_segment_dist(Vec2 p, Vec2 a, Vec2 b);
float point_segment_t(Vec2 p, Vec2 a, Vec2 b);
Vec2 segment_point(Vec2 a, Vec2 b, float t);

bool point_in_polygon(const Vec2* pts, int count, Vec2 p);
bool polygon_intersects_rect(const Vec2* pts, int count, Rect r);
float polygon_area(const Vec2* pts, int count);
/* Removes duplicate and collinear vertices in place, returns new count. */
int polygon_simplify(Vec2* pts, int count);
Rect polygon_bounds(const Vec2* pts, int count);
#endif
