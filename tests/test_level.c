#include "geom.h"
#include "level.h"
#include "nav.h"
#include "view3d.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

static int failures;

static bool load_floor(const char* path, Level* level);

static void check(bool cond, const char* name) {
    if (cond) {
        printf("PASS %s\n", name);
    } else {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static bool nearf(float a, float b) {
    return fabsf(a - b) <= 1e-4f;
}

static bool nearv(Vec2 a, Vec2 b) {
    return nearf(a.x, b.x) && nearf(a.y, b.y);
}

static bool write_text_file(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fputs(text, f) >= 0;
    if (fclose(f) != 0) ok = false;
    return ok;
}

static ShapeId add_rectangle(Level* level, Vec2 origin, float w, float h,
                             int walls[4]) {
    ShapeId id = level_add_shape(level);
    walls[0] = level_add_wall_to_shape(level, id, origin,
                                       v2(origin.x + w, origin.y));
    walls[1] = level_add_wall_to_shape(level, id, v2(origin.x + w, origin.y),
                                       v2(origin.x + w, origin.y + h));
    walls[2] = level_add_wall_to_shape(level, id, v2(origin.x + w, origin.y + h),
                                       v2(origin.x, origin.y + h));
    walls[3] = level_add_wall_to_shape(level, id, v2(origin.x, origin.y + h),
                                       origin);
    return id;
}

static void test_view3d(void) {
    Camera3D cam;
    view3d_init(&cam);
    Rect canvas = { { 0.0f, 0.0f }, { 1280.0f, 800.0f } };

    /* Orthonormal basis across orientations. */
    const float yaws[4] = { 0.0f, 0.7f, -2.1f, 3.0f };
    const float pitches[4] = { 0.12f, 0.58f, 1.1f, 1.5f };
    bool orthonormal = true;
    for (int yi = 0; yi < 4; yi++) {
        for (int pi = 0; pi < 4; pi++) {
            cam.yaw = yaws[yi];
            cam.pitch = pitches[pi];
            cam.distance = 420.0f;
            cam.target = v3(10.0f, -20.0f, 1.0f);
            View3DBasis b;
            view3d_basis(&cam, canvas, &b);
            Vec3 axes[3] = { b.right, b.up, b.forward };
            for (int k = 0; k < 3; k++) {
                float len = sqrtf(axes[k].x * axes[k].x +
                                  axes[k].y * axes[k].y +
                                  axes[k].z * axes[k].z);
                if (fabsf(len - 1.0f) > 1e-4f) orthonormal = false;
            }
            if (fabsf(b.right.x * b.up.x + b.right.y * b.up.y +
                      b.right.z * b.up.z) > 1e-4f ||
                fabsf(b.right.x * b.forward.x + b.right.y * b.forward.y +
                      b.right.z * b.forward.z) > 1e-4f ||
                fabsf(b.up.x * b.forward.x + b.up.y * b.forward.y +
                      b.up.z * b.forward.z) > 1e-4f) {
                orthonormal = false;
            }
        }
    }
    check(orthonormal, "3D camera basis is orthonormal");

    /* Near top-down, East is right and South is down. */
    cam.yaw = 0.0f;
    cam.pitch = 1.50f;
    cam.distance = 300.0f;
    cam.target = v3(0.0f, 0.0f, 0.0f);
    View3DBasis b;
    view3d_basis(&cam, canvas, &b);
    Vec2 east, south;
    check(view3d_project_point(&b, v3(20.0f, 0.0f, 0.0f), &east, NULL) &&
              view3d_project_point(&b, v3(0.0f, 20.0f, 0.0f), &south, NULL) &&
              east.x > b.cx && south.y > b.cy,
          "3D view keeps East right and South down");
    cam.pitch = 0.58f;
    view3d_basis(&cam, canvas, &b);
    Vec2 floor1, floor2;
    check(view3d_project_point(&b, v3(0.0f, 0.0f, 0.0f), &floor1, NULL) &&
              view3d_project_point(&b, v3(0.0f, 0.0f, 1.0f), &floor2, NULL) &&
              floor2.y < floor1.y,
          "higher 3D floor projects above the lower floor");

    /* Picking round-trips on every floor plane. */
    const float floor_z[4] = { 0.0f, 0.5f, 1.0f, 2.0f };
    bool planes_ok = true;
    for (int i = 0; i < 4; i++) {
        Vec3 p = v3(123.0f, -45.0f, floor_z[i]);
        Vec2 screen;
        if (!view3d_project_point(&b, p, &screen, NULL)) {
            planes_ok = false;
            continue;
        }
        Vec3 ro, rd;
        view3d_screen_ray(&b, screen, &ro, &rd);
        Vec2 hit;
        if (!view3d_ray_plane_z(ro, rd, floor_z[i] * b.floor_spacing,
                                VIEW3D_NEAR_Z, &hit, NULL) ||
            fabsf(hit.x - p.x) > 0.01f || fabsf(hit.y - p.y) > 0.01f) {
            planes_ok = false;
        }
    }
    check(planes_ok, "3D picking round-trips on flat floor planes");

    /* Sloped flight picking. */
    struct {
        Rect rect;
        Vec2 dir;
        Vec3 mid;
    } flights[4] = {
        { { { 100.0f, 100.0f }, { 120.0f, 160.0f } }, { 0.0f, -1.0f },
          { 110.0f, 130.0f, 0.5f } },
        { { { 100.0f, 100.0f }, { 120.0f, 160.0f } }, { 0.0f, 1.0f },
          { 110.0f, 130.0f, 0.5f } },
        { { { 100.0f, 100.0f }, { 160.0f, 120.0f } }, { 1.0f, 0.0f },
          { 130.0f, 110.0f, 0.5f } },
        { { { 100.0f, 100.0f }, { 160.0f, 120.0f } }, { -1.0f, 0.0f },
          { 130.0f, 110.0f, 0.5f } },
    };
    bool slopes_ok = true;
    for (int i = 0; i < 4; i++) {
        Vec2 screen;
        if (!view3d_project_point(&b, flights[i].mid, &screen, NULL)) {
            slopes_ok = false;
            continue;
        }
        Vec3 ro, rd;
        view3d_screen_ray(&b, screen, &ro, &rd);
        Vec2 hit;
        float hit_zw = 0.0f;
        if (!view3d_ray_sloped_rect(ro, rd, flights[i].rect, flights[i].dir,
                                    0.0f * b.floor_spacing,
                                    1.0f * b.floor_spacing, VIEW3D_NEAR_Z,
                                    &hit, &hit_zw, NULL) ||
            fabsf(hit.x - flights[i].mid.x) > 0.01f ||
            fabsf(hit.y - flights[i].mid.y) > 0.01f ||
            fabsf(hit_zw / b.floor_spacing - flights[i].mid.z) > 0.01f) {
            slopes_ok = false;
        }
    }
    check(slopes_ok, "3D picking round-trips on sloped stair flights");

    Vec3 outside_screen;
    (void)outside_screen;
    Vec3 out_p = v3(400.0f, 400.0f, 0.5f);
    Vec2 outside;
    if (view3d_project_point(&b, out_p, &outside, NULL)) {
        Vec3 ro, rd;
        view3d_screen_ray(&b, outside, &ro, &rd);
        Vec2 hit;
        float hit_zw = 0.0f;
        check(!view3d_ray_sloped_rect(ro, rd, flights[0].rect, flights[0].dir,
                                      0.0f, b.floor_spacing, VIEW3D_NEAR_Z,
                                      &hit, &hit_zw, NULL),
              "sloped picking rejects rays outside the flight rect");
    }

    /* Near-plane clipping. */
    Vec3 ahead = v3(b.eye.x + b.forward.x * (VIEW3D_NEAR_Z + 20.0f),
                    b.eye.y + b.forward.y * (VIEW3D_NEAR_Z + 20.0f),
                    (b.eye.z + b.forward.z * (VIEW3D_NEAR_Z + 20.0f)) /
                        b.floor_spacing);
    Vec3 behind = v3(b.eye.x + b.forward.x * 0.5f,
                     b.eye.y + b.forward.y * 0.5f,
                     (b.eye.z + b.forward.z * 0.5f) / b.floor_spacing);
    Vec2 ca, cb;
    check(view3d_clip_segment(&b, ahead, behind, &ca, &cb, NULL) &&
              isfinite(ca.x) && isfinite(ca.y) && isfinite(cb.x) &&
              isfinite(cb.y),
          "near-plane segment clipping returns finite coordinates");
    Vec2 da, db;
    check(!view3d_clip_segment(&b, behind, behind, &da, &db, NULL),
          "segment fully behind the camera is rejected");

    Vec3 quad[4] = {
        v3(-6000.0f, -6000.0f, 0.0f),
        v3(6000.0f, -6000.0f, 0.0f),
        v3(6000.0f, 6000.0f, 0.0f),
        v3(-6000.0f, 6000.0f, 0.0f),
    };
    Vec2 poly[VIEW3D_MAX_CLIP_VERTS];
    int pn = view3d_clip_poly(&b, quad, 4, poly, VIEW3D_MAX_CLIP_VERTS, NULL);
    bool poly_finite = pn >= 3 && pn <= 5;
    for (int i = 0; i < pn; i++) {
        if (!isfinite(poly[i].x) || !isfinite(poly[i].y)) poly_finite = false;
    }
    check(poly_finite, "near-plane polygon clipping keeps finite vertices");
    bool all_behind = true;
    Vec3 back_quad[4];
    for (int i = 0; i < 4; i++) {
        back_quad[i] = behind;
        all_behind = all_behind && behind.z < 0.0f;
    }
    (void)all_behind;
    check(view3d_clip_poly(&b, back_quad, 4, poly, VIEW3D_MAX_CLIP_VERTS,
                           NULL) == 0,
          "polygon fully behind the camera is rejected");

    /* GPU MVP builders agree with the CPU projection paths. */
    cam.target = v3(10.0f, -20.0f, 1.0f);
    cam.distance = 320.0f;
    cam.yaw = 0.7f;
    cam.pitch = 0.8f;
    Mat4 mvp;
    view3d_perspective_mvp(&cam, canvas, VIEW3D_NEAR_Z, 4000.0f, &mvp);
    view3d_basis(&cam, canvas, &b);
    Vec3 probes[3] = { v3(30.0f, -10.0f, 0.5f), v3(-20.0f, 15.0f, 1.5f),
                       v3(10.0f, -20.0f, 2.0f) };
    bool mvp_ok = true;
    for (int i = 0; i < 3; i++) {
        Vec2 a, c;
        Vec3 world = v3(probes[i].x, probes[i].y,
                        probes[i].z * b.floor_spacing);
        if (!view3d_project_point(&b, probes[i], &a, NULL) ||
            !view3d_mvp_project(&mvp, world, canvas, &c, NULL) ||
            v2_dist(a, c) > 0.1f) {
            mvp_ok = false;
        }
    }
    check(mvp_ok, "perspective MVP matches CPU projection");
    Vec2 cam_center = v2(100.0f, -50.0f);
    float zoom = 1.7f;
    Mat4 omvp;
    view3d_ortho_2d_mvp(cam_center, zoom, canvas, 0.0f,
                        2.0f * VIEW3D_SPACING_DEFAULT, &omvp);
    float cx = 0.5f * (canvas.min.x + canvas.max.x);
    float cy = 0.5f * (canvas.min.y + canvas.max.y);
    Vec2 os;
    float ndc_low = 0.0f;
    float ndc_high = 0.0f;
    check(view3d_mvp_project(&omvp, v3(40.0f, -70.0f, 0.0f), canvas, &os,
                             &ndc_low) &&
              fabsf(os.x - (cx + (40.0f - cam_center.x) * zoom)) < 1e-3f &&
              fabsf(os.y - (cy + (-70.0f - cam_center.y) * zoom)) < 1e-3f,
          "orthographic 2D MVP matches world_to_screen");
    check(view3d_mvp_project(&omvp, v3(40.0f, -70.0f, 2.0f *
                                                      VIEW3D_SPACING_DEFAULT),
                             canvas, &os, &ndc_high) &&
              ndc_high < ndc_low,
          "orthographic 2D MVP maps higher floors nearer");

    /* Shared wall/door span splitting. */
    Level span_level;
    level_init(&span_level);
    int wi = level_add_wall(&span_level, v2(0.0f, 0.0f), v2(100.0f, 0.0f));
    check(wi >= 0, "span test wall added");
    WallId wid = span_level.walls[wi].id;
    float st0[8];
    float st1[8];
    check(level_wall_solid_spans(&span_level, wid, st0, st1, 8) == 1 &&
              nearf(st0[0], 0.0f) && nearf(st1[0], 1.0f),
          "undivided wall has one solid span");
    check(level_add_door(&span_level, wid, 0.3f, 10.0f) >= 0 &&
              level_add_door(&span_level, wid, 0.7f, 10.0f) >= 0,
          "two doors added on the span wall");
    int sc = level_wall_solid_spans(&span_level, wid, st0, st1, 8);
    check(sc == 3 && nearf(st0[1], 0.35f) && nearf(st1[1], 0.65f),
          "two doors split the wall into three spans");
    span_level.doors[1].hidden = true;
    check(level_wall_solid_spans(&span_level, wid, st0, st1, 8) == 2,
          "hidden door is ignored by the visible wall splitter");
    check(level_wall_solid_spans_ex(&span_level, wid, 0.0f, true, st0, st1,
                                    8) == 3,
          "hidden door still opens a nav span");

    /* Camera controls clamp and fit. */
    cam.target = v3(0.0f, 0.0f, 0.0f);
    cam.distance = 400.0f;
    view3d_orbit(&cam, 5000.0f, 5000.0f);
    check(cam.yaw >= -3.1415927f && cam.yaw <= 3.1415927f &&
              cam.pitch >= VIEW3D_PITCH_MIN - 1e-5f &&
              cam.pitch <= VIEW3D_PITCH_MAX + 1e-5f,
          "3D orbit wraps yaw and clamps pitch");
    view3d_zoom(&cam, 200.0f);
    check(cam.distance <= VIEW3D_DIST_MIN + 1e-3f, "3D zoom clamps minimum");
    view3d_zoom(&cam, -200.0f);
    check(cam.distance >= VIEW3D_DIST_MAX - 1e-3f, "3D zoom clamps maximum");
    cam.yaw = 0.0f;
    cam.pitch = 0.58f;
    cam.distance = 400.0f;
    cam.target = v3(0.0f, 0.0f, 1.0f);
    view3d_basis(&cam, canvas, &b);
    Vec3 pan_before = cam.target;
    view3d_pan(&cam, &b, 60.0f, -40.0f);
    check(v2_dist(v2(pan_before.x, pan_before.y),
                  v2(cam.target.x, cam.target.y)) > 0.1f &&
              nearf(cam.target.z, pan_before.z),
          "3D pan moves the target horizontally and keeps its floor");

    Rect bounds = { { -300.0f, -200.0f }, { 500.0f, 400.0f } };
    view3d_fit_bounds(&cam, bounds, 0.0f, 2.0f, canvas.max.x, canvas.max.y);
    view3d_basis(&cam, canvas, &b);
    bool inside = true;
    for (int zi = 0; zi < 3; zi++) {
        for (int xi = 0; xi < 2; xi++) {
            for (int yi = 0; yi < 2; yi++) {
                Vec3 corner = v3(xi ? bounds.max.x : bounds.min.x,
                                 yi ? bounds.max.y : bounds.min.y,
                                 (float)zi);
                Vec2 s;
                if (!view3d_project_point(&b, corner, &s, NULL) ||
                    s.x < canvas.min.x || s.x > canvas.max.x ||
                    s.y < canvas.min.y || s.y > canvas.max.y) {
                    inside = false;
                }
            }
        }
    }
    check(inside, "3D fit keeps every bounding corner on screen");
}

static void test_geometry(void) {
    check(nearv(snap_ortho(v2(10, 10), v2(23, 14), 10), v2(20, 10)),
          "snap_ortho chooses horizontal and snaps free x");
    check(nearv(snap_ortho(v2(10, 10), v2(13, 24), 10), v2(10, 20)),
          "snap_ortho chooses vertical and snaps free y");
    check(nearv(snap_ortho(v2(10, 10), v2(20, 20), 10), v2(10, 20)),
          "snap_ortho tie chooses vertical");
    check(nearv(snap_grid(v2(-13, -16), 10), v2(-10, -20)),
          "snap_grid handles negative coordinates");
    check(nearv(snap_grid(v2(4, 6), 10), v2(0, 10)),
          "snap_grid rounds to nearest grid line");

    check(nearf(point_segment_dist(v2(5, 5), v2(0, 0), v2(10, 0)), 5),
          "point_segment_dist perpendicular");
    check(nearf(point_segment_dist(v2(15, 0), v2(0, 0), v2(10, 0)), 5),
          "point_segment_dist past endpoint");
    check(nearf(point_segment_t(v2(5, 5), v2(0, 0), v2(10, 0)), 0.5f),
          "point_segment_t projects midpoint");
    check(nearf(point_segment_t(v2(-5, 3), v2(0, 0), v2(10, 0)), 0),
          "point_segment_t clamps below zero");
    check(nearf(point_segment_t(v2(15, 3), v2(0, 0), v2(10, 0)), 1),
          "point_segment_t clamps above one");
    check(nearv(segment_point(v2(0, 0), v2(10, 0), 0.25f), v2(2.5f, 0)),
          "segment_point interpolates along the segment");

    Rect rr = rect_from_points(v2(10, 20), v2(0, 5));
    check(nearv(rr.min, v2(0, 5)) && nearv(rr.max, v2(10, 20)),
          "rect_from_points normalizes corners");
    check(rect_contains(rr, v2(5, 10)) && !rect_contains(rr, v2(11, 10)),
          "rect_contains checks the inclusive box");
    check(rect_overlaps(rr, rect_from_points(v2(9, 9), v2(11, 11))) &&
              !rect_overlaps(rr, rect_from_points(v2(20, 20), v2(30, 30))),
          "rect_overlaps detects overlap and separation");
    Rect marquee = rect_from_points(v2(2, 2), v2(8, 8));
    check(segment_intersects_rect(v2(0, 5), v2(10, 5), marquee),
          "segment_intersects_rect catches a crossing segment");
    check(!segment_intersects_rect(v2(0, 20), v2(10, 20), marquee),
          "segment_intersects_rect rejects a separate segment");
    check(segment_intersects_rect(v2(3, 3), v2(4, 4), marquee),
          "segment_intersects_rect catches a segment inside the box");

    check(nearf(clampf(150, 0, 100), 100) && nearf(lerpf(0, 10, 0.25f), 2.5f),
          "clampf and lerpf");
    check(nearv(v2_add(v2(1, 2), v2(3, 4)), v2(4, 6)) &&
              nearf(v2_dot(v2(1, 2), v2(3, 4)), 11),
          "v2_add and v2_dot");
}

static void test_polygon(void) {
    Vec2 square[4] = { { 0, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 } };
    check(point_in_polygon(square, 4, v2(5, 5)), "point_in_polygon inside");
    check(!point_in_polygon(square, 4, v2(15, 5)), "point_in_polygon outside");
    check(point_in_polygon(square, 4, v2(0, 5)), "point_in_polygon on edge");
    check(point_in_polygon(square, 4, v2(10, 10)), "point_in_polygon on corner");

    Vec2 poly[7] = {
        { 0, 0 }, { 5, 0 }, { 10, 0 }, { 10, 0 }, { 10, 10 }, { 0, 10 }, { 0, 0 },
    };
    int n = polygon_simplify(poly, 7);
    check(n == 4, "polygon_simplify removes duplicate and collinear points");
    check(nearf(polygon_area(poly, n), 100), "polygon_area of simplified square");
    Rect b = polygon_bounds(poly, n);
    check(nearv(b.min, v2(0, 0)) && nearv(b.max, v2(10, 10)),
          "polygon_bounds encloses all points");

    Vec2 reverse[4] = { { 0, 0 }, { 0, 10 }, { 10, 10 }, { 10, 0 } };
    check(nearf(polygon_area(reverse, 4), 100),
          "polygon_area is orientation independent");
    check(polygon_simplify(square, 4) == 4,
          "polygon_simplify leaves a simple polygon unchanged");

    check(polygon_intersects_rect(square, 4, rect_from_points(v2(2, 2), v2(3, 3))),
          "polygon_intersects_rect sees a box inside the polygon");
    check(polygon_intersects_rect(square, 4, rect_from_points(v2(-2, 4), v2(2, 6))),
          "polygon_intersects_rect sees a box crossing an edge");
    check(!polygon_intersects_rect(square, 4, rect_from_points(v2(20, 20), v2(30, 30))),
          "polygon_intersects_rect rejects a separate box");
    Vec2 ell[6] = { { 0, 0 }, { 10, 0 }, { 10, 4 }, { 4, 4 }, { 4, 10 }, { 0, 10 } };
    check(!polygon_intersects_rect(ell, 6, rect_from_points(v2(6, 6), v2(9, 9))),
          "polygon_intersects_rect respects a concave notch");
}

static void test_walls(void) {
    Level level;
    level_init(&level);
    check(level.next_wall_id == 1, "level_init sets next_wall_id to 1");
    check(level_is_empty(&level), "level_init produces an empty document");

    check(level_add_wall(&level, v2(0, 0), v2(100, 0)) == 0,
          "add horizontal wall");
    check(level_add_wall(&level, v2(100, 0), v2(100, 100)) == 1,
          "add vertical wall");
    check(level.walls[0].id == 1 && level.walls[1].id == 2,
          "wall ids are monotonic");
    check(level_add_wall(&level, v2(0, 0), v2(10, 10)) == -1,
          "reject non-orthogonal wall");
    check(level_add_wall(&level, v2(5, 5), v2(5, 5)) == -1,
          "reject zero-length wall");
    check(wall_is_vertical(&level.walls[1]), "wall_is_vertical identifies vertical");
    check(!wall_is_vertical(&level.walls[0]), "wall_is_vertical rejects horizontal");
    check(level_find_wall_index(&level, 0) == -1 &&
              level_wall_by_id(&level, 0) == NULL &&
              level_wall_by_id_const(&level, 99) == NULL,
          "wall lookup rejects id 0 and unknown ids");

    level_add_wall(&level, v2(0, 100), v2(200, 100));
    float t = -1;
    int idx = level_nearest_wall(&level, v2(50, 5), 10, &t);
    check(idx == 0 && nearf(t, 0.5f), "level_nearest_wall picks wall and t");
    idx = level_nearest_wall(&level, v2(-1, 0.5f), 5, &t);
    check(idx == 0 && nearf(t, 0), "level_nearest_wall clamps t at the endpoint");
    idx = level_nearest_wall(&level, v2(98, 50), 5, &t);
    check(idx == 1 && nearf(t, 0.5f), "level_nearest_wall picks the vertical wall");
    idx = level_nearest_wall(&level, v2(50, 50), 1, &t);
    check(idx == -1, "level_nearest_wall respects max_dist");

    Level empty;
    level_init(&empty);
    check(level_nearest_wall(&empty, v2(0, 0), 100, &t) == -1,
          "level_nearest_wall returns -1 on an empty level");
}

static void test_doors(void) {
    Level level;
    level_init(&level);
    level_add_wall(&level, v2(0, 0), v2(100, 0));
    WallId host = level.walls[0].id;

    check(level_add_door(&level, 999, 0.5f, 20) == -1,
          "reject door on an unknown wall");
    check(level_add_door(&level, host, 0.5f, 20) == 0,
          "add door to a wall");
    Vec2 a, b;
    level_door_span(&level, &level.doors[0], &a, &b);
    check(nearv(a, v2(40, 0)) && nearv(b, v2(60, 0)),
          "door span writes the bar endpoints");
    check(nearv(level_door_center(&level, &level.doors[0]), v2(50, 0)),
          "door center is the span midpoint");

    check(level_set_door_span(&level, 0, 0.95f, 20),
          "set_door_span accepts a valid change");
    level_door_span(&level, &level.doors[0], &a, &b);
    check(nearv(a, v2(80, 0)) && nearv(b, v2(100, 0)),
          "set_door_span slides the door and clamps t");
    check(!level_set_door_span(&level, -1, 0.5f, 20) &&
              !level_set_door_span(&level, 9, 0.5f, 20),
          "set_door_span rejects a bad index");

    level_set_door_span(&level, 0, 0.5f, 500);
    check(nearf(level.doors[0].width, 100),
          "set_door_span clamps width to wall length");
    level_set_door_span(&level, 0, 0.5f, 1);
    check(nearf(level.doors[0].width, DOOR_MIN_WIDTH),
          "set_door_span enforces minimum width");

    check(level_add_door(&level, host, 0, 20) == 1,
          "add_door clamps t at the wall start");
    level_door_span(&level, &level.doors[1], &a, &b);
    check(nearv(a, v2(0, 0)) && nearv(b, v2(20, 0)),
          "add_door keeps the whole span on the wall");

    check(level_delete_door(&level, 0) && level.door_count == 1,
          "delete door");
    check(!level_delete_door(&level, 5), "delete door rejects a bad index");

    int other = level_add_wall(&level, v2(0, 100), v2(100, 100));
    check(level_add_door(&level, level.walls[other].id, 0.5f, 20) == 1,
          "add a door hosted by another wall");
    check(level_delete_wall(&level, 0) && level.wall_count == 1 &&
              level.door_count == 1 && level.doors[0].wall == 2,
          "delete wall cascades only its hosted doors");
    check(level_delete_wall(&level, 0) && level.wall_count == 0 &&
              level.door_count == 0,
          "delete the last wall leaves no orphan doors");
}

static void test_delete_edge_reopens_shape(void) {
    Level level;
    level_init(&level);
    ShapeId shape = level_add_shape(&level);
    level_add_wall_to_shape(&level, shape, v2(0, 0), v2(100, 0));
    level_add_wall_to_shape(&level, shape, v2(100, 0), v2(100, 100));
    level_add_wall_to_shape(&level, shape, v2(100, 100), v2(0, 100));
    level_add_wall_to_shape(&level, shape, v2(0, 100), v2(0, 0));
    check(level_close_shape(&level, shape), "close a four wall shape");
    const Shape* record = level_shape_by_id_const(&level, shape);
    check(record && record->closed, "closed shape reports closed");

    check(level_delete_wall(&level, 3), "delete one edge of a closed shape");
    record = level_shape_by_id_const(&level, shape);
    check(record && !record->closed, "deleting an edge reopens the shape");
    check(level_shape_polygon(&level, shape, NULL, 0) < 0 ||
              level_shape_polygon(&level, shape, NULL, 0) == -1,
          "an open shape has no polygon");
    check(level_shape_at(&level, v2(50, 50)) < 0,
          "an open shape is not a click target");

    level_delete_wall(&level, 2);
    level_delete_wall(&level, 1);
    level_delete_wall(&level, 0);
    check(level.shape_count == 0 && level.wall_count == 0,
          "deleting every edge removes the shape");
}

static void test_labels(void) {
    Level level;
    level_init(&level);

    char long_text[100];
    memset(long_text, 'x', sizeof long_text);
    long_text[sizeof long_text - 1] = '\0';
    check(level_add_label(&level, v2(10, 20), long_text, 12) == 0,
          "add label");
    check(strlen(level.labels[0].text) == LEVEL_LABEL_LEN - 1,
          "label text truncated to LEVEL_LABEL_LEN-1");
    check(nearv(level.labels[0].pos, v2(10, 20)) && nearf(level.labels[0].size, 12),
          "label keeps position and size");

    check(level_add_label(&level, v2(0, 0), "attic stairs", 4) == 1,
          "add label with spaces in the text");
    check(nearf(level.labels[1].size, 6), "label size clamped to at least 6");
    check(strcmp(level.labels[1].text, "attic stairs") == 0,
          "label text keeps spaces");
    check(level_set_label_text(&level, 1, "new name") &&
              strcmp(level.labels[1].text, "new name") == 0,
          "set label text");
    check(level_set_label_size(&level, 1, 9) &&
              nearf(level.labels[1].size, 9),
          "set label size");
    check(level_move_label(&level, 1, v2(5, 6)) &&
              nearv(level.labels[1].pos, v2(5, 6)),
          "move label");
    check(level_delete_label(&level, 1) && level.label_count == 1,
          "delete label");
    check(!level_delete_label(&level, 4), "delete label rejects a bad index");
}

static void test_stairs(void) {
    Level level;
    level_init(&level);

    Rect box = { { 100, 100 }, { 160, 144 } };
    check(level_add_stairs(&level, box, STAIRS_H, 1) == 0 &&
              level.stairs[0].steps == STAIR_MIN_STEPS,
          "stairs step count clamped low");
    Rect h = level_stairs_rect(&level.stairs[0]);
    check(nearv(h.min, v2(100, 100)) && nearv(h.max, v2(160, 144)) &&
              nearf(level.stairs[0].width, 60) &&
              nearf(level.stairs[0].length, 44),
          "add stairs keeps the rect as the explicit footprint");

    check(level_add_stairs(&level, (Rect){ { 100, 100 }, { 144, 160 } },
                           STAIRS_V, 100) == 1 &&
              level.stairs[1].steps == STAIR_MAX_STEPS,
          "stairs step count clamped high");
    Rect v = level_stairs_rect(&level.stairs[1]);
    check(nearv(v.min, v2(100, 100)) && nearv(v.max, v2(144, 160)),
          "stairs V footprint is the stored box, not derived from steps");
    check(level.stairs[0].fade == STAIR_FADE_LINEAR &&
              nearf(level.stairs[0].min_alpha, STAIR_ALPHA_MIN) &&
              nearf(level.stairs[0].max_alpha, STAIR_ALPHA_MAX),
          "a new stair uses the linear default fade");
    check(level_set_stairs_fade(&level, 0, STAIR_FADE_SMOOTH, 0.9f, 0.1f) &&
              level.stairs[0].fade == STAIR_FADE_SMOOTH &&
              nearf(level.stairs[0].min_alpha, 0.1f) &&
              nearf(level.stairs[0].max_alpha, 0.9f),
          "set stairs fade keeps min below max");
    check(!level_set_stairs_fade(&level, 0, (StairFade)99, 0.1f, 0.9f) &&
              !level_set_stairs_fade(&level, 0, STAIR_FADE_LINEAR, NAN, 0.9f) &&
              !level_set_stairs_fade(&level, 9, STAIR_FADE_LINEAR, 0.1f, 0.9f),
          "set stairs fade rejects a bad enum, a non-finite opacity, or a bad index");

    check(level_set_stairs(&level, 0, STAIRS_V, 10), "set stairs direction");
    check(nearv(level.stairs[0].pos, v2(100, 100)) &&
              nearf(level.stairs[0].width, 60) &&
              nearf(level.stairs[0].length, 44) &&
              level.stairs[0].steps == 10,
          "set direction and steps keeps the footprint");

    check(level_set_stairs_rect(&level, 0, (Rect){ { 92, 100 }, { 160, 144 } }),
          "set stairs rect moves one edge");
    Rect dragged = level_stairs_rect(&level.stairs[0]);
    check(nearv(dragged.min, v2(92, 100)) && nearv(dragged.max, v2(160, 144)),
          "resized box keeps the other three edges");

    Level snapshot = level;
    check(level_add_stairs(&level, (Rect){ { 0, 0 }, { 7, 50 } },
                           STAIRS_H, 4) == -1,
          "reject stairs whose footprint is too small");
    check(memcmp(&level, &snapshot, sizeof level) == 0,
          "rejected add leaves the level byte-identical");
    check(level_add_stairs(&level, (Rect){ { 0, 0 }, { INFINITY, 50 } },
                           STAIRS_H, 4) == -1,
          "reject stairs with a non-finite corner");
    check(memcmp(&level, &snapshot, sizeof level) == 0,
          "rejected non-finite add leaves the level byte-identical");

    snapshot = level;
    check(!level_set_stairs_rect(&level, 0,
                                 (Rect){ { 100, 100 }, { 107, 144 } }),
          "set stairs rect rejects a too-small box");
    check(memcmp(&level, &snapshot, sizeof level) == 0,
          "rejected resize leaves the stair byte-identical");

    check(level_move_stairs(&level, 0, v2(200, 300)) &&
              nearv(level.stairs[0].pos, v2(200, 300)) &&
              nearf(level.stairs[0].width, 68) &&
              nearf(level.stairs[0].length, 44),
          "move stairs shifts the min corner and keeps the size");
    check(level_delete_stairs(&level, 0) && level.stairs_count == 1,
          "delete stairs");
    check(!level_delete_stairs(&level, 4), "delete stairs rejects a bad index");
    check(level_add_stairs(&level, (Rect){ { 0, 0 }, { 10, 10 } },
                           (StairsDir)5, 4) == -1,
          "reject stairs with unknown direction");
}

static bool wall_ok_for_test(const Wall* wall) {
    float dx = fabsf(wall->b.x - wall->a.x);
    float dy = fabsf(wall->b.y - wall->a.y);
    return (dx <= 0.001f) != (dy <= 0.001f);
}

static void test_rect_union(void) {
    Level level;
    level_init(&level);

    check(level_add_rect_shape(&level, (Rect){ { 0, 0 }, { 0, 10 } }) == 0,
          "rect shape rejects a zero-width rectangle");
    check(level_add_rect_shape(&level, (Rect){ { 0, 0 }, { INFINITY, 10 } }) == 0,
          "rect shape rejects a non-finite rectangle");

    Rect first = { { 0, 0 }, { 100, 100 } };
    ShapeId shape = level_add_rect_shape(&level, first);
    check(shape == 1 && level.wall_count == 4 && level.shape_count == 1 &&
              level.shapes[0].closed,
          "rect shape is one closed four-wall shape");
    Vec2 polygon[LEVEL_MAX_WALLS];
    check(level_shape_polygon(&level, shape, polygon, LEVEL_MAX_WALLS) == 4,
          "rect shape has a four point polygon");

    int dropped = -1;
    check(level_union_rect(&level, shape, first, &dropped) == LEVEL_UNION_OK,
          "union with its own rectangle keeps the shape");
    check(level.wall_count == 4 && dropped == 0,
          "a redundant union leaves the outline alone");

    Level disjoint_before = level;
    check(level_union_rect(&level, shape, (Rect){ { 200, 200 }, { 300, 300 } },
                           &dropped) == LEVEL_UNION_DISJOINT,
          "a separate rectangle is disjoint");
    check(memcmp(&level, &disjoint_before, sizeof level) == 0,
          "a disjoint union leaves the level byte-identical");

    check(level_union_rect(&level, shape, (Rect){ { 100, 100 }, { 200, 200 } },
                           &dropped) == LEVEL_UNION_DISJOINT,
          "a corner-touching rectangle is disjoint");

    Rect overlap = { { 60, 60 }, { 160, 160 } };
    check(level_union_rect(&level, shape, overlap, &dropped) == LEVEL_UNION_OK,
          "overlapping rectangles union");
    check(level.shape_count == 1 && level.wall_count == 8,
          "the union is one shape with a merged eight-wall outline");
    int count = level_shape_polygon(&level, shape, polygon, LEVEL_MAX_WALLS);
    check(count == 8 &&
              nearf(polygon_area(polygon, count), 100.0f * 100.0f + 100.0f * 100.0f -
                                                      40.0f * 40.0f),
          "the union outline covers both rectangles once");

    Level edge;
    level_init(&edge);
    ShapeId edge_shape = level_add_rect_shape(&edge, (Rect){ { 0, 0 }, { 100, 100 } });
    check(level_union_rect(&edge, edge_shape, (Rect){ { 100, 0 }, { 200, 50 } },
                           NULL) == LEVEL_UNION_OK,
          "a rectangle sharing an edge unions");
    check(edge.wall_count == 6 &&
              level_shape_polygon(&edge, edge_shape, polygon, LEVEL_MAX_WALLS) == 6 &&
              nearf(polygon_area(polygon, 6), 100.0f * 100.0f + 100.0f * 50.0f),
          "the shared edge disappears and the union is one six-wall outline");

    Level plus;
    level_init(&plus);
    ShapeId bar = level_add_rect_shape(&plus, (Rect){ { 40, 0 }, { 60, 100 } });
    check(level_union_rect(&plus, bar, (Rect){ { 0, 40 }, { 100, 60 } }, NULL) ==
              LEVEL_UNION_OK,
          "the vertical bar takes the horizontal bar");
    check(level_union_rect(&plus, bar, (Rect){ { 40, 40 }, { 60, 60 } }, NULL) ==
              LEVEL_UNION_OK,
          "a third overlapping rectangle joins the plus");
    check(plus.wall_count == 12 &&
              level_shape_polygon(&plus, bar, polygon, LEVEL_MAX_WALLS) == 12 &&
              nearf(polygon_area(polygon, 12), 3600.0f),
          "a plus built from three rectangles costs only its twelve-wall outline");
    bool orthogonal = true;
    for (int i = 0; i < plus.wall_count; i++) {
        if (!wall_ok_for_test(&plus.walls[i])) orthogonal = false;
    }
    check(orthogonal, "every union wall stays orthogonal");

    /* Doors keep their world centre when their wall survives, and drop when
       the wall becomes interior. */
    Level doors;
    level_init(&doors);
    ShapeId door_shape = level_add_rect_shape(&doors, (Rect){ { 0, 0 }, { 100, 100 } });
    int top = -1;
    for (int i = 0; i < doors.wall_count; i++) {
        if (fabsf(doors.walls[i].a.y) <= 0.001f &&
            fabsf(doors.walls[i].b.y) <= 0.001f) {
            top = i;
        }
    }
    check(top >= 0, "find the top wall for the door test");
    check(level_add_door(&doors, doors.walls[top].id, 0.3f, 20) == 0,
          "add a door to the top wall");
    check(level_union_rect(&doors, door_shape, (Rect){ { 0, 100 }, { 50, 200 } },
                           &dropped) == LEVEL_UNION_OK &&
              dropped == 0 && doors.door_count == 1,
          "a union that keeps the host wall keeps its door");
    check(nearv(level_door_center(&doors, &doors.doors[0]), v2(30, 0)),
          "the re-hosted door keeps its world centre");

    Level gone;
    level_init(&gone);
    ShapeId gone_shape = level_add_rect_shape(&gone, (Rect){ { 0, 0 }, { 100, 100 } });
    int right = -1;
    for (int i = 0; i < gone.wall_count; i++) {
        if (wall_is_vertical(&gone.walls[i]) &&
            fabsf(gone.walls[i].a.x - 100.0f) <= 0.001f) {
            right = i;
        }
    }
    check(right >= 0, "find the right wall for the drop test");
    check(level_add_door(&gone, gone.walls[right].id, 0.5f, 20) == 0,
          "add a door to the right wall");
    check(level_union_rect(&gone, gone_shape, (Rect){ { 100, 0 }, { 200, 100 } },
                           &dropped) == LEVEL_UNION_OK &&
              dropped == 1 && gone.door_count == 0,
          "a door whose wall becomes interior is dropped and counted");

    Level free;
    level_init(&free);
    ShapeId free_shape = level_add_shape(&free);
    level_add_wall_to_shape(&free, free_shape, v2(0, 0), v2(10, 0));
    level_add_wall_to_shape(&free, free_shape, v2(10, 0), v2(10, 10));
    level_add_wall_to_shape(&free, free_shape, v2(10, 10), v2(0, 10));
    level_add_wall_to_shape(&free, free_shape, v2(0, 10), v2(0, 0));
    check(level_close_shape(&free, free_shape), "close an off-grid shape");
    check(level_union_rect(&free, free_shape, (Rect){ { 5, 5 }, { 15, 15 } },
                           NULL) == LEVEL_UNION_OK &&
              free.wall_count == 8 &&
              level_shape_polygon(&free, free_shape, polygon, LEVEL_MAX_WALLS) == 8 &&
              nearf(polygon_area(polygon, 8), 175.0f),
          "the union works on coordinates that are not on the editor grid");
}

static void test_rect_union_save_load(void) {
    Level level;
    level_init(&level);
    ShapeId shape = level_add_rect_shape(&level, (Rect){ { 0, 0 }, { 100, 100 } });
    check(level_union_rect(&level, shape, (Rect){ { 60, 60 }, { 160, 160 } },
                           NULL) == LEVEL_UNION_OK,
          "prepare a union for the roundtrip");

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_union_%ld.lvl", (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save a unioned level");

    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err), "load a unioned level");
    check(loaded.shape_count == 1 && loaded.wall_count == 8 &&
              loaded.shapes[0].closed,
          "the union survives save and load as one closed shape");
    Vec2 polygon[LEVEL_MAX_WALLS];
    check(level_shape_polygon(&loaded, loaded.shapes[0].id, polygon,
                              LEVEL_MAX_WALLS) == 8 &&
              nearf(polygon_area(polygon, 8), 18400.0f),
          "the loaded union keeps its outline and area");
    check(level_union_rect(&loaded, loaded.shapes[0].id,
                           (Rect){ { -40, -40 }, { 20, 20 } }, NULL) ==
              LEVEL_UNION_OK &&
              loaded.wall_count == 12,
          "a loaded union accepts the next rectangle");
    remove(path);
}

static void test_teleports(void) {
    Level level;
    level_init(&level);
    check(level_is_empty(&level), "a new level is empty before a teleport");

    Rect green = { { 100, 100 }, { 132, 140 } };
    Rect purple = { { 300, 200 }, { 340, 240 } };
    check(level_add_teleport(&level, green, 7, true) == 0,
          "add a green teleport half");
    check(level_add_teleport(&level, purple, 7, false) == 1,
          "add the linked purple half");
    check(level.teleport_count == 2 && level.teleports[0].green &&
              !level.teleports[1].green &&
              level.teleports[0].link == 7 && level.teleports[1].link == 7,
          "both halves keep their role and shared link");
    check(!level_is_empty(&level), "a teleport makes the level non-empty");

    Rect bounds = level_bounds(&level);
    check(nearv(bounds.min, v2(100, 100)) &&
              nearv(bounds.max, v2(340, 240)),
          "teleport rectangles contribute to level bounds");

    Level snapshot = level;
    check(level_add_teleport(&level, green, 0, true) == -1,
          "reject a teleport with no link");
    check(level_add_teleport(&level, (Rect){ { 0, 0 }, { 7, 20 } }, 8, true) ==
              -1,
          "reject a teleport narrower than the minimum");
    check(level_add_teleport(&level, (Rect){ { 0, 0 }, { INFINITY, 20 } }, 8,
                             true) == -1,
          "reject a teleport with a non-finite corner");
    check(memcmp(&level, &snapshot, sizeof level) == 0,
          "rejected teleport adds leave the level byte-identical");

    check(level_set_teleport_rect(&level, 0, (Rect){ { 90, 90 }, { 132, 140 } }),
          "move a teleport rectangle");
    check(nearv(level.teleports[0].rect.min, v2(90, 90)) &&
              nearv(level.teleports[0].rect.max, v2(132, 140)),
          "teleport rect keeps the new corners");
    check(!level_set_teleport_rect(&level, 0,
                                   (Rect){ { 0, 0 }, { 4, 40 } }),
          "reject a too-small teleport resize");
    check(!level_set_teleport_rect(&level, 5, green),
          "reject a resize of a missing teleport");

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_teleport_%ld.lvl",
             (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save a level with teleports");
    FILE* f = fopen(path, "rb");
    char file[4096] = { 0 };
    if (f) {
        size_t got = fread(file, 1, sizeof file - 1, f);
        file[got] = '\0';
        fclose(f);
    }
    check(strstr(file, "teleport 7 1 90.000 90.000 132.000 140.000\n") != NULL,
          "save writes the green half with its link and role");
    check(strstr(file, "teleport 7 0 300.000 200.000 340.000 240.000\n") != NULL,
          "save writes the purple half with its link and role");

    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err), "load a level with teleports");
    check(loaded.teleport_count == 2 &&
              loaded.teleports[0].link == 7 && loaded.teleports[0].green &&
              !loaded.teleports[1].green &&
              nearv(loaded.teleports[0].rect.min, v2(90, 90)) &&
              nearv(loaded.teleports[1].rect.max, v2(340, 240)),
          "teleport halves round-trip through save and load");

    check(level_delete_teleport(&loaded, 0) && loaded.teleport_count == 1,
          "delete the first teleport half");
    check(level_delete_teleport(&loaded, 0) && loaded.teleport_count == 0,
          "delete the remaining teleport half");
    check(!level_delete_teleport(&loaded, 0),
          "delete teleport rejects a bad index");
    remove(path);
}

static void test_stair_flights(void) {
    Level level;
    level_init(&level);
    check(level_is_empty(&level), "a new level is empty before a stair flight");

    Rect zone = { { 100, 100 }, { 120, 108 } };
    Rect head = { { 100, 80 }, { 120, 88 } };
    check(level_add_stair_flight(&level, 0, false, 0, true,
                                 STAIR_FLIGHT_NORTH, zone, v2(110, 60)) == 0,
          "add a lower-to-mid flight");
    check(level_add_stair_flight(&level, 0, true, 1, false,
                                 STAIR_FLIGHT_SOUTH, head, v2(110, 140)) == 1,
          "add a mid-to-upper flight");
    check(level.stair_flight_count == 2 &&
              level.stair_flights[0].from_floor == 0 &&
              level.stair_flights[0].to_mid &&
              level.stair_flights[1].from_mid &&
              level.stair_flights[1].to_floor == 1,
          "flights keep their floor states and directions");
    check(!level_is_empty(&level), "a stair flight makes the level non-empty");

    Rect bounds = level_bounds(&level);
    check(nearv(bounds.min, v2(100, 60)) && nearv(bounds.max, v2(120, 140)),
          "flight entries and exits contribute to level bounds");

    Level snapshot = level;
    check(level_add_stair_flight(&level, 0, false, 0, false,
                                 STAIR_FLIGHT_NORTH, zone, v2(0, 0)) == -1,
          "reject a flight that does not change floor state");
    check(level_add_stair_flight(&level, 3, false, 2, true,
                                 STAIR_FLIGHT_NORTH, zone, v2(0, 0)) == -1,
          "reject a flight with an out-of-range floor");
    check(level_add_stair_flight(&level, 0, true, 2, false,
                                 STAIR_FLIGHT_NORTH, zone, v2(0, 0)) == -1,
          "reject a mid flight that skips a floor");
    check(level_add_stair_flight(&level, 0, false, 1, false,
                                 STAIR_FLIGHT_NORTH,
                                 (Rect){ { 0, 0 }, { 1, 30 } }, v2(0, 0)) ==
              -1,
          "reject a flight whose entry is too small");
    check(level_add_stair_flight(&level, 0, false, 1, false,
                                 (StairFlightDir)9, zone, v2(0, 0)) == -1,
          "reject a flight with an unknown direction");
    check(memcmp(&level, &snapshot, sizeof level) == 0,
          "rejected flight adds leave the level byte-identical");

    Vec2 north = level_stair_flight_dir_vec(STAIR_FLIGHT_NORTH);
    Vec2 south = level_stair_flight_dir_vec(STAIR_FLIGHT_SOUTH);
    check(nearv(north, v2(0, -1)) && nearv(south, v2(0, 1)),
          "flight directions map to world axes");

    check(level_stair_flight_hit(&level, 0, false, v2(110, 120), v2(110, 104)) ==
              0,
          "a northbound step into the handoff zone triggers the flight");
    check(level_stair_flight_hit(&level, 0, false, v2(110, 104), v2(110, 120)) ==
              -1,
          "a southbound step out of the handoff zone does not trigger");
    check(level_stair_flight_hit(&level, 0, true, v2(110, 90), v2(110, 84)) ==
              -1,
          "a step through the wrong entry box does not trigger");
    check(level_stair_flight_hit(&level, 2, false, v2(110, 120), v2(110, 104)) ==
              -1,
          "a trigger on the wrong floor does not fire");

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_stair_flight_%ld.lvl",
             (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save a level with stair flights");
    FILE* f = fopen(path, "rb");
    char file[4096] = { 0 };
    if (f) {
        size_t got = fread(file, 1, sizeof file - 1, f);
        file[got] = '\0';
        fclose(f);
    }
    check(strstr(file, "stair_flight 0 0 0 1 0 100.000 100.000 120.000 "
                       "108.000 110.000 60.000\n") != NULL,
          "save writes the flight floor state, direction, entry, and exit");

    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err), "load a level with stair flights");
    check(loaded.stair_flight_count == 2 &&
              loaded.stair_flights[0].from_floor == 0 &&
              loaded.stair_flights[0].to_mid &&
              loaded.stair_flights[1].from_mid &&
              loaded.stair_flights[1].dir == STAIR_FLIGHT_SOUTH &&
              nearv(loaded.stair_flights[1].exit, v2(110, 140)),
          "stair flights round-trip through save and load");
    check(level_delete_stair_flight(&loaded, 0) &&
              loaded.stair_flight_count == 1,
          "delete the first stair flight");
    check(!level_delete_stair_flight(&loaded, 9),
          "delete stair flight rejects a bad index");
    remove(path);

    const char* old_path = "/tmp/ink_ribbon_stair_flight_v3.lvl";
    check(write_text_file(old_path,
                          "ink-level 3\n"
                          "stair_flight 0 0 0 1 0 100.000 100.000 120.000 "
                          "108.000 110.000 60.000\n"),
          "write a version 3 fixture with a stair flight");
    Level old;
    level_init(&old);
    check(!level_load(&old, old_path, &err),
          "stair flights require the version 4 format");
    remove(old_path);
}

static void test_stair_flight_edit(void) {
    Level level;
    level_init(&level);
    Rect entry = { { 100, 100 }, { 120, 108 } };
    Vec2 exit = v2(110, 140);
    check(level_add_stair_flight(&level, 1, false, 1, true,
                                 STAIR_FLIGHT_SOUTH, entry, exit) == 0,
          "add a flight to edit in place");

    Rect next = { { 104, 104 }, { 124, 112 } };
    Vec2 next_exit = v2(114, 148);
    check(level_set_stair_flight(&level, 0, 1, true, 2, false,
                                 STAIR_FLIGHT_NORTH, next, next_exit),
          "set a flight to another valid floor state");
    check(level.stair_flights[0].from_floor == 1 &&
              level.stair_flights[0].from_mid &&
              level.stair_flights[0].to_floor == 2 &&
              !level.stair_flights[0].to_mid &&
              level.stair_flights[0].dir == STAIR_FLIGHT_NORTH &&
              nearv(level.stair_flights[0].entry.min, v2(104, 104)) &&
              nearv(level.stair_flights[0].entry.max, v2(124, 112)) &&
              nearv(level.stair_flights[0].exit, next_exit),
          "the setter assigns every field of the record");

    Level before = level;
    check(!level_set_stair_flight(&level, 9, 1, false, 1, true,
                                  STAIR_FLIGHT_SOUTH, entry, exit),
          "the setter rejects an out-of-range index");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a rejected index leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 1, false, 1, false,
                                  STAIR_FLIGHT_SOUTH, entry, exit),
          "the setter rejects a flight that does not change floor state");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a same-state rejection leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 2, true, 2, false,
                                  STAIR_FLIGHT_NORTH, entry, exit),
          "the setter rejects a half landing on the top floor");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a top-floor mid rejection leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 1, true, 0, false,
                                  STAIR_FLIGHT_NORTH, entry, exit),
          "the setter rejects a mid flight that skips a floor");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a skipped-floor rejection leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 1, false, 1, true,
                                  (StairFlightDir)9, entry, exit),
          "the setter rejects an unknown direction");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a bad-direction rejection leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 1, false, 1, true,
                                  STAIR_FLIGHT_SOUTH,
                                  (Rect){ { 0, 0 }, { 1, 30 } }, exit),
          "the setter rejects an entry box below the minimum size");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a small-entry rejection leaves the level byte-identical");
    check(!level_set_stair_flight(&level, 0, 1, false, 1, true,
                                  STAIR_FLIGHT_SOUTH, entry, v2(NAN, 0)),
          "the setter rejects a non-finite landing reference");
    check(memcmp(&level, &before, sizeof level) == 0,
          "a non-finite exit rejection leaves the level byte-identical");

    check(level_stair_flight_valid(0, false, 0, true, STAIR_FLIGHT_NORTH,
                                   entry, v2(0, 0)),
          "the exposed rule accepts a lower-to-mid flight");
    check(!level_stair_flight_valid(2, false, 2, true, STAIR_FLIGHT_NORTH,
                                    entry, v2(0, 0)),
          "the exposed rule rejects a half landing above the top floor");

    float width = level.stair_flights[0].entry.max.x -
                  level.stair_flights[0].entry.min.x;
    float height = level.stair_flights[0].entry.max.y -
                   level.stair_flights[0].entry.min.y;
    check(level_move_stair_flight(&level, 0, v2(8, -4)),
          "move an edited flight");
    check(nearv(level.stair_flights[0].entry.min, v2(112, 100)) &&
              nearv(level.stair_flights[0].entry.max, v2(132, 108)) &&
              nearv(level.stair_flights[0].exit, v2(122, 144)),
          "the move shifts the entry box and the landing reference");
    check(nearf(level.stair_flights[0].entry.max.x -
                    level.stair_flights[0].entry.min.x, width) &&
              nearf(level.stair_flights[0].entry.max.y -
                        level.stair_flights[0].entry.min.y, height),
          "the move leaves the entry size unchanged");

    Level moved = level;
    check(!level_move_stair_flight(&level, 0, v2(INFINITY, 0)),
          "the move rejects a non-finite delta");
    check(memcmp(&level, &moved, sizeof level) == 0,
          "a non-finite move leaves the level byte-identical");
    check(!level_move_stair_flight(&level, 9, v2(8, 8)),
          "the move rejects an out-of-range index");
    check(memcmp(&level, &moved, sizeof level) == 0,
          "a bad-index move leaves the level byte-identical");

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_stair_flight_edit_%ld.lvl",
             (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save an edited stair flight");
    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err), "load an edited stair flight");
    check(loaded.stair_flight_count == 1 &&
              loaded.stair_flights[0].from_floor == 1 &&
              loaded.stair_flights[0].from_mid &&
              loaded.stair_flights[0].to_floor == 2 &&
              !loaded.stair_flights[0].to_mid &&
              loaded.stair_flights[0].dir == STAIR_FLIGHT_NORTH &&
              nearv(loaded.stair_flights[0].entry.min, v2(112, 100)) &&
              nearv(loaded.stair_flights[0].exit, v2(122, 144)),
          "the edited flight round-trips through save and load");
    remove(path);
}

static void test_stairs_flip(void) {
    Level level;
    level_init(&level);
    check(level_add_stairs(&level, (Rect){ { 0, 0 }, { 100, 50 } }, STAIRS_H, 6) ==
              0,
          "add a stair for the flip roundtrip");
    check(!level.stairs[0].bottom, "a new stair starts with the fade at the min end");
    level.stairs[0].bottom = true;
    check(level_set_stairs_fade(&level, 0, STAIR_FADE_EASE_OUT, 0.25f, 0.9f),
          "set a custom stair fade before saving");

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_flip_%ld.lvl", (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save a flipped stair");

    char file[2048] = { 0 };
    FILE* f = fopen(path, "rb");
    if (f) {
        size_t got = fread(file, 1, sizeof file - 1, f);
        file[got] = '\0';
        fclose(f);
    }
    check(strstr(file, "stairs 0.000 0.000 0 6 100.000 50.000 1 2 0.250 0.900\n") != NULL,
          "the saved stair carries the flip flag, falloff, and opacities");

    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err) && loaded.stairs_count == 1,
          "load the flipped stair");
    check(loaded.stairs[0].bottom && loaded.stairs[0].steps == 6 &&
              nearf(loaded.stairs[0].width, 100) &&
              nearf(loaded.stairs[0].length, 50) &&
              loaded.stairs[0].fade == STAIR_FADE_EASE_OUT &&
              nearf(loaded.stairs[0].min_alpha, 0.25f) &&
              nearf(loaded.stairs[0].max_alpha, 0.9f),
          "the flip flag, footprint, falloff, and opacities survive save and load");
    level.stairs[0].bottom = false;
    check(level_save(&level, path, &err), "save an unflipped stair");
    level_init(&loaded);
    check(level_load(&loaded, path, &err) && !loaded.stairs[0].bottom &&
              loaded.stairs[0].fade == STAIR_FADE_EASE_OUT,
          "the unflipped flag and falloff survive save and load");
    remove(path);
}

static void test_save_load(void) {
    Level src;
    level_init(&src);
    level_add_wall(&src, v2(0, 0), v2(100, 0));
    level_add_wall(&src, v2(100, 0), v2(100, 100));
    level_add_wall(&src, v2(100, 100), v2(0, 100));
    level_delete_wall(&src, 0);

    level_add_door(&src, src.walls[0].id, 0.5f, 20);
    level_add_label(&src, v2(10, 20), "attic stairs", 12);
    level_add_stairs(&src, (Rect){ { 50, 50 }, { 110, 94 } }, STAIRS_H, 6);
    check(level_set_stairs_rect(&src, 0, (Rect){ { 42, 50 }, { 114, 94 } }),
          "prepare a resized stair for the roundtrip");

    check(level_add_label(&src, v2(0, 0), "bad\nname", 8) == 1,
          "add label with a control character");
    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_core_%ld.lvl", (long)getpid());

    LevelError err;
    check(level_save(&src, path, &err), "level_save writes the document");
    check(err.message[0] == '\0', "level_save clears the error on success");

    FILE* f = fopen(path, "rb");
    check(f != NULL, "saved level file is readable");
    char first[64] = { 0 };
    char file[8192] = { 0 };
    if (f) {
        if (fgets(first, sizeof first, f)) {
            check(strcmp(first, "ink-level 4\n") == 0,
                  "saved file starts with ink-level 4");
        } else {
            check(false, "saved file starts with ink-level 4");
        }
        rewind(f);
        size_t got = fread(file, 1, sizeof file - 1, f);
        file[got] = '\0';
        fclose(f);
    }
    check(strstr(file, "shape 2 0 0\n") != NULL &&
              strstr(file, "shape 3 0 0\n") != NULL,
          "save writes one open shape per wall");
    check(strstr(file, "wall 2 2 100.000 0.000 100.000 100.000\n") != NULL,
          "save writes wall records with the shape id and preserved ids");
    check(strstr(file, "door 0 2 0.500 20.000 0\n") != NULL,
          "save writes the white door host and span");
    check(strstr(file, "label 10.000 20.000 12.000 attic stairs\n") != NULL,
          "save writes label text as the rest of the line");
    check(strstr(file, "label 0.000 0.000 8.000 bad name\n") != NULL,
          "save replaces control characters in label text with spaces");
    check(strstr(file, "stairs 42.000 50.000 0 6 72.000 44.000 0 0 0.180 0.680\n") != NULL,
          "save writes the explicit resized stair footprint");

    Level dst;
    level_init(&dst);
    check(level_load(&dst, path, &err), "level_load reads the saved level");
    check(err.message[0] == '\0', "level_load clears the error on success");
    check(dst.wall_count == 2 && dst.walls[0].id == 2 && dst.walls[1].id == 3,
          "roundtrip preserves wall ids");
    check(dst.stairs_count == 1 && dst.stairs[0].bottom == 0,
          "roundtrip preserves the stair fade end");
    check(dst.next_wall_id == 4, "load sets next_wall_id to max wall id + 1");
    check(dst.shape_count == 2 && dst.shapes[0].id == 2 && dst.shapes[1].id == 3 &&
              !dst.shapes[0].closed && !dst.shapes[1].closed,
          "roundtrip preserves open shapes");
    check(dst.walls[0].shape == 2 && dst.walls[1].shape == 3,
          "roundtrip preserves each wall's shape id");
    check(dst.next_shape_id == 4,
          "load sets next_shape_id to max shape id + 1");
    check(dst.door_count == 1 && dst.doors[0].wall == 2 &&
              nearf(dst.doors[0].t, 0.5f) && nearf(dst.doors[0].width, 20),
          "roundtrip preserves the door host and span");
    check(nearv(level_door_center(&dst, &dst.doors[0]), v2(100, 50)),
          "loaded door keeps its world position");
    check(dst.label_count == 2 &&
              strcmp(dst.labels[0].text, "attic stairs") == 0 &&
              strcmp(dst.labels[1].text, "bad name") == 0,
          "roundtrip preserves label text and spacing");
    check(dst.stairs_count == 1 && dst.stairs[0].dir == STAIRS_H &&
              dst.stairs[0].steps == 6 &&
              nearv(dst.stairs[0].pos, v2(42, 50)) &&
              nearf(dst.stairs[0].width, 72) &&
              nearf(dst.stairs[0].length, 44),
          "roundtrip preserves the resized stair box and steps");
    Rect src_bounds = level_bounds(&src);
    Rect dst_bounds = level_bounds(&dst);
    check(nearv(src_bounds.min, dst_bounds.min) &&
              nearv(src_bounds.max, dst_bounds.max),
          "roundtrip preserves document bounds");

    int nw = level_add_wall(&dst, v2(0, 0), v2(0, 50));
    check(nw == 2 && dst.walls[2].id == 4,
          "loaded level continues the wall id sequence");
    check(dst.shape_count == 3 && dst.shapes[2].id == 4 &&
              dst.walls[2].shape == 4 && dst.next_shape_id == 5,
          "a wall added after load gets its own new shape");

    char comments[256];
    snprintf(comments, sizeof comments, "/tmp/ink_ribbon_comments_%ld.lvl",
             (long)getpid());
    FILE* cf = fopen(comments, "wb");
    check(cf != NULL, "write comment fixture");
    if (cf) {
        fputs("# leading comment\n\nink-level 1\n\n# wall below\n"
              "wall 7 0.000 0.000 5.000 0.000\n",
              cf);
        fclose(cf);
    }
    Level cl;
    level_init(&cl);
    check(level_load(&cl, comments, &err),
          "level_load ignores blank lines and comments");
    check(cl.wall_count == 1 && cl.walls[0].id == 7 && cl.next_wall_id == 8,
          "commented load preserves the wall id");
    check(cl.shape_count == 1 && cl.shapes[0].id == 1 && !cl.shapes[0].closed &&
              cl.walls[0].shape == 1 && cl.next_shape_id == 2,
          "version 1 load gives each wall its own open shape");

    char bad_path[256];
    snprintf(bad_path, sizeof bad_path, "/tmp/ink_ribbon_bad_%ld.lvl",
             (long)getpid());
    FILE* bf = fopen(bad_path, "wb");
    check(bf != NULL, "write malformed fixture");
    if (bf) {
        fputs("ink-level 1\nwall 1 0.000 0.000 10.000 10.000\n", bf);
        fclose(bf);
    }
    Level bad;
    level_init(&bad);
    level_add_wall(&bad, v2(0, 0), v2(5, 0));
    bool bad_ok = level_load(&bad, bad_path, &err);
    check(!bad_ok, "level_load rejects a non-orthogonal wall");
    check(strncmp(err.message, "line 2:", 7) == 0,
          "load error names the failing line");
    check(bad.wall_count == 1 && bad.walls[0].id == 1,
          "failed load leaves the target level untouched");

    FILE* df = fopen(bad_path, "wb");
    if (df) {
        fputs("ink-level 1\nwall 1 0.000 0.000 10.000 0.000\n"
              "wall 1 0.000 10.000 10.000 10.000\n",
              df);
        fclose(df);
    }
    check(!level_load(&bad, bad_path, &err),
          "level_load rejects duplicate wall ids");
    check(strncmp(err.message, "line 3:", 7) == 0,
          "duplicate wall error names the second line");

    FILE* uf = fopen(bad_path, "wb");
    if (uf) {
        fputs("ink-level 1\ndoor 0 9 0.500 10.000\n", uf);
        fclose(uf);
    }
    check(!level_load(&bad, bad_path, &err),
          "level_load rejects a door on an unknown wall");

    FILE* pf = fopen(bad_path, "wb");
    if (pf) {
        fputs("ink-level 1\ndoor 2 5 0.500 10.000\n"
              "wall 5 0.000 0.000 50.000 0.000\n",
              pf);
        fclose(pf);
    }
    Level reordered;
    level_init(&reordered);
    check(level_load(&reordered, bad_path, &err),
          "level_load accepts a door before its host wall");
    check(reordered.door_count == 1 && reordered.doors[0].wall == 5 &&
              nearv(level_door_center(&reordered, &reordered.doors[0]),
                    v2(25, 0)),
          "door resolves its host after the whole file is read");

    char missing_path[256];
    snprintf(missing_path, sizeof missing_path, "/tmp/ink_ribbon_missing_%ld.lvl",
             (long)getpid());
    remove(missing_path);
    check(!level_load(&bad, missing_path, &err),
          "level_load reports a missing file");
    check(strncmp(err.message, "line 1:", 7) == 0,
          "missing-file load error carries the line prefix");

    const char* missing = "/tmp/ink-ribbon-no-such-dir/level.lvl";
    check(!level_save(&src, missing, &err), "level_save reports an I/O failure");
    check(err.message[0] != '\0', "failed save fills the error message");
    Level intact;
    level_init(&intact);
    check(level_load(&intact, path, &err) && intact.wall_count == 2,
          "failed save leaves the existing level intact");

    remove(path);
    remove(comments);
    remove(bad_path);
}

static void test_stair_migration(void) {
    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_stair_v2_%ld.lvl",
             (long)getpid());

    LevelError err;
    Level level;
    level_init(&level);
    check(write_text_file(path,
                          "ink-level 2\n"
                          "stairs 100.000 100.000 0 6\n"),
          "write a version 2 fixture with a stair");
    check(level_load(&level, path, &err),
          "a version 2 file with a stair still loads");
    check(level.stairs_count == 1 && level.stairs[0].dir == STAIRS_H &&
              level.stairs[0].steps == 6 &&
              nearf(level.stairs[0].width, 60) &&
              nearf(level.stairs[0].length, 44),
          "version 2 stair derives 44 across and steps*10 along");
    check(nearv(level.stairs[0].pos, v2(70, 78)),
          "version 2 centre converts to the min corner");

    check(write_text_file(path,
                          "ink-level 1\n"
                          "stairs 100.000 100.000 1 9\n"),
          "write a version 1 fixture with a stair");
    level_init(&level);
    check(level_load(&level, path, &err) && level.stairs_count == 1,
          "a version 1 file with a stair still loads");
    check(level.stairs[0].dir == STAIRS_V &&
              nearf(level.stairs[0].width, 44) &&
              nearf(level.stairs[0].length, 90),
          "version 1 vertical stair derives the transposed box");
    check(nearv(level.stairs[0].pos, v2(78, 55)),
          "version 1 centre converts to the min corner");

    Level intact;
    level_init(&intact);
    level_add_stairs(&intact, (Rect){ { 0, 0 }, { 20, 20 } }, STAIRS_H, 4);
    Level snapshot = intact;
    check(write_text_file(path,
                          "ink-level 3\n"
                          "stairs 0.000 0.000 0 4 4.000 20.000\n"),
          "write a version 3 stair below the minimum size");
    check(!level_load(&intact, path, &err),
          "load rejects a version 3 stair footprint that is too small");
    check(memcmp(&intact, &snapshot, sizeof intact) == 0,
          "a rejected stair load leaves the target level untouched");
    remove(path);
}

static void test_bounds(void) {
    Level level;
    level_init(&level);
    Rect empty = level_bounds(&level);
    check(nearv(empty.min, v2(0, 0)) && nearv(empty.max, v2(0, 0)),
          "level_bounds on an empty level is a zero rect");

    level_add_wall(&level, v2(10, 20), v2(10, 60));
    Rect walls = level_bounds(&level);
    check(nearv(walls.min, v2(10, 20)) && nearv(walls.max, v2(10, 60)),
          "level_bounds covers wall endpoints");

    level_add_label(&level, v2(-5, -5), "hi", 10);
    level_add_stairs(&level, (Rect){ { 290, 278 }, { 310, 322 } }, STAIRS_H, 2);
    Rect all = level_bounds(&level);
    check(nearv(all.min, v2(-5, -5)), "level_bounds includes label text box");
    check(nearf(all.max.x, 310) && nearf(all.max.y, 322),
          "level_bounds includes stair extents");
}

static void test_history(void) {
    History h;
    check(history_init(&h), "history_init allocates snapshots");

    Level level;
    level_init(&level);
    level_add_wall(&level, v2(0, 0), v2(10, 0));
    history_reset(&h, &level);
    check(h.count == 1 && h.cursor == 0, "history_reset stores the first snapshot");
    check(!history_can_undo(&h) && !history_can_redo(&h),
          "fresh history has no undo or redo");

    level_add_wall(&level, v2(0, 0), v2(0, 10));
    history_commit(&h, &level);
    level_add_wall(&level, v2(10, 0), v2(10, 10));
    history_commit(&h, &level);
    check(h.count == 3 && h.cursor == 2, "history_commit appends snapshots");
    check(history_can_undo(&h) && !history_can_redo(&h),
          "history flags after commit");

    Level cur;
    level_init(&cur);
    check(history_undo(&h, &cur) && cur.wall_count == 2,
          "history_undo restores the previous state");
    check(history_can_redo(&h), "history_can_redo after undo");
    check(history_undo(&h, &cur) && cur.wall_count == 1,
          "history_undo reaches the first snapshot");
    check(!history_undo(&h, &cur), "history_undo stops at the oldest snapshot");
    check(history_redo(&h, &cur) && cur.wall_count == 2,
          "history_redo restores the next state");

    level_add_wall(&level, v2(20, 20), v2(30, 20));
    history_commit(&h, &level);
    check(h.count == 3 && h.cursor == 2 && !history_can_redo(&h),
          "history_commit drops the redo tail");
    check(history_undo(&h, &cur) && cur.wall_count == 2,
          "undo after a branching commit skips the dropped redo state");
    history_shutdown(&h);

    History restore;
    check(history_init(&restore), "history_init for the restore test");
    Level live;
    level_init(&live);
    level_add_wall(&live, v2(0, 0), v2(4, 0));
    history_reset(&restore, &live);
    level_add_wall(&live, v2(0, 0), v2(0, 4));
    history_commit(&restore, &live);
    level_add_wall(&live, v2(8, 0), v2(8, 4));
    check(live.wall_count == 3, "uncommitted edit is live in the document");
    check(history_restore_current(&restore, &live) && live.wall_count == 2,
          "history_restore_current discards an uncommitted edit");
    check(!history_restore_current(NULL, &live),
          "history_restore_current rejects a null history");
    history_shutdown(&restore);

    History ring;
    check(history_init(&ring), "history_init for the ring test");
    Level r;
    level_init(&r);
    history_reset(&ring, &r);
    for (int i = 0; i < HISTORY_MAX; i++) {
        level_add_wall(&r, v2((float)i, 0), v2((float)i + 1, 0));
        history_commit(&ring, &r);
    }
    check(ring.count == HISTORY_MAX, "history ring stays at HISTORY_MAX");
    Level out;
    level_init(&out);
    int undos = 0;
    while (history_undo(&ring, &out)) undos++;
    check(undos == HISTORY_MAX - 1, "history ring drops the oldest snapshot");
    check(out.wall_count == 1, "oldest surviving snapshot is one commit old");
    history_shutdown(&ring);
}

static void test_shape_lifecycle(void) {
    Level level;
    level_init(&level);
    check(level.next_shape_id == 1 && level.shape_count == 0,
          "level_init starts shape ids at 1");

    ShapeId shape = level_add_shape(&level);
    check(shape == 1 && level.shape_count == 1,
          "level_add_shape returns a new id");
    check(level.shapes[0].id == 1 && !level.shapes[0].closed,
          "a new shape is open");
    check(level_shape_by_id(&level, shape) == &level.shapes[0] &&
              level_shape_by_id_const(&level, shape) == &level.shapes[0],
          "shape lookup finds the shape");
    check(level_shape_by_id(&level, 99) == NULL &&
              level_shape_by_id_const(&level, 0) == NULL,
          "shape lookup rejects unknown ids");

    check(level_add_wall_to_shape(&level, 99, v2(0, 0), v2(10, 0)) == -1,
          "add wall rejects an unknown shape");
    check(level_add_wall_to_shape(&level, shape, v2(0, 0), v2(10, 10)) == -1,
          "add wall rejects a non-orthogonal segment");
    check(level_add_wall_to_shape(&level, shape, v2(5, 5), v2(5, 5)) == -1,
          "add wall rejects a zero-length segment");

    int w0 = level_add_wall_to_shape(&level, shape, v2(0, 0), v2(100, 0));
    int w1 = level_add_wall_to_shape(&level, shape, v2(100, 0), v2(100, 100));
    int w2 = level_add_wall_to_shape(&level, shape, v2(100, 100), v2(0, 100));
    int w3 = level_add_wall_to_shape(&level, shape, v2(0, 100), v2(0, 0));
    check(w0 == 0 && w1 == 1 && w2 == 2 && w3 == 3,
          "shape walls are appended in wall order");
    check(level.walls[0].shape == shape && level.walls[1].shape == shape &&
              level.walls[2].shape == shape && level.walls[3].shape == shape,
          "each added wall records its shape id");

    int indices[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    check(level_shape_wall_indices(&level, shape, indices, 8) == 4 &&
              indices[0] == 0 && indices[1] == 1 &&
              indices[2] == 2 && indices[3] == 3,
          "shape wall indices follow insertion order");
    check(level_shape_wall_indices(&level, shape, indices, 2) == 2 &&
              indices[0] == 0 && indices[1] == 1,
          "shape wall indices are capped by the output count");
    check(level_shape_wall_indices(&level, 99, indices, 8) == -1,
          "shape wall indices rejects an unknown shape");

    Vec2 polygon[8];
    check(level_shape_polygon(&level, shape, polygon, 8) == -1,
          "an open shape has no polygon");
    check(level_close_shape(&level, shape), "close a four-wall loop");
    check(level.shapes[0].closed, "closing keeps the shape closed");
    int count = level_shape_polygon(&level, shape, polygon, 8);
    check(count == 4 &&
              nearv(polygon[0], v2(0, 0)) &&
              nearv(polygon[1], v2(100, 0)) &&
              nearv(polygon[2], v2(100, 100)) &&
              nearv(polygon[3], v2(0, 100)),
          "polygon returns the vertices in wall order without a closing point");
    check(level_shape_polygon(&level, shape, polygon, 3) == -1,
          "polygon rejects a too-small output buffer");
    check(!level_close_shape(&level, 99), "close rejects an unknown shape");

    Level chain;
    level_init(&chain);
    ShapeId open = level_add_shape(&chain);
    level_add_wall_to_shape(&chain, open, v2(0, 0), v2(10, 0));
    level_add_wall_to_shape(&chain, open, v2(10, 0), v2(10, 10));
    level_add_wall_to_shape(&chain, open, v2(10, 10), v2(0, 10));
    check(!level_close_shape(&chain, open),
          "three walls that do not reconnect cannot close");

    Level mixed;
    level_init(&mixed);
    ShapeId mixed_shape = level_add_shape(&mixed);
    level_add_wall_to_shape(&mixed, mixed_shape, v2(0, 0), v2(100, 0));
    level_add_wall_to_shape(&mixed, mixed_shape, v2(100, 100), v2(100, 0));
    level_add_wall_to_shape(&mixed, mixed_shape, v2(100, 100), v2(0, 100));
    level_add_wall_to_shape(&mixed, mixed_shape, v2(0, 0), v2(0, 100));
    check(level_close_shape(&mixed, mixed_shape),
          "close handles walls whose stored direction alternates");
    check(level_shape_polygon(&mixed, mixed_shape, polygon, 8) == 4 &&
              nearv(polygon[0], v2(0, 0)) &&
              nearv(polygon[1], v2(100, 0)) &&
              nearv(polygon[2], v2(100, 100)) &&
              nearv(polygon[3], v2(0, 100)),
          "polygon follows the connected traversal order");
}

static void test_delete_shape(void) {
    Level level;
    level_init(&level);
    int keep_wall = level_add_wall(&level, v2(0, 0), v2(10, 0));
    ShapeId keep_shape = level.walls[keep_wall].shape;
    WallId keep_id = level.walls[keep_wall].id;

    int walls[4];
    ShapeId gone = add_rectangle(&level, v2(100, 0), 100, 100, walls);
    check(level_close_shape(&level, gone), "close the shape slated for deletion");
    level_add_door(&level, keep_id, 0.5f, 4);
    level_add_door(&level, level.walls[walls[0]].id, 0.5f, 20);
    level_add_door(&level, level.walls[walls[1]].id, 0.5f, 20);

    check(level_delete_shape(&level, gone),
          "delete shape removes a closed shape");
    check(level.wall_count == 1 && level.walls[0].id == keep_id &&
              level.walls[0].shape == keep_shape,
          "delete shape removes only that shape's walls");
    check(level.shape_count == 1 &&
              level_shape_by_id(&level, gone) == NULL &&
              level_shape_by_id(&level, keep_shape) != NULL,
          "delete shape removes the shape record");
    check(level.door_count == 1 && level.doors[0].wall == keep_id,
          "delete shape cascades doors hosted by its walls");
    check(!level_delete_shape(&level, gone),
          "delete shape rejects an id that no longer exists");

    Level chain;
    level_init(&chain);
    ShapeId id = level_add_shape(&chain);
    level_add_wall_to_shape(&chain, id, v2(0, 0), v2(10, 0));
    level_add_wall_to_shape(&chain, id, v2(10, 0), v2(20, 0));
    check(level_delete_wall(&chain, 0) && chain.wall_count == 1 &&
              chain.shape_count == 1 && chain.walls[0].shape == id,
          "deleting one wall keeps its shape while walls remain");
    check(level_delete_wall(&chain, 0) && chain.wall_count == 0 &&
              chain.shape_count == 0,
          "deleting the last wall removes its shape");
}

static void test_shape_reshape(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId shape = add_rectangle(&level, v2(0, 0), 100, 100, walls);
    check(level_close_shape(&level, shape), "close the rectangle before sliding");
    level_add_door(&level, level.walls[walls[0]].id, 0.5f, 20);
    WallId bottom_id = level.walls[walls[0]].id;

    check(level_slide_wall_edge(&level, walls[0], 40, 8),
          "slide a horizontal edge by +40");
    check(nearv(level.walls[walls[0]].a, v2(0, 40)) &&
              nearv(level.walls[walls[0]].b, v2(100, 40)),
          "the slid edge moves along its normal");
    check(nearv(level.walls[walls[1]].a, v2(100, 40)) &&
              nearv(level.walls[walls[1]].b, v2(100, 100)),
          "the right neighbor stretches from the moved endpoint");
    check(nearv(level.walls[walls[3]].a, v2(0, 100)) &&
              nearv(level.walls[walls[3]].b, v2(0, 40)),
          "the left neighbor stretches from the moved endpoint");
    check(nearv(level.walls[walls[2]].a, v2(100, 100)) &&
              nearv(level.walls[walls[2]].b, v2(0, 100)),
          "the opposite edge stays put");
    check(level.shapes[0].closed, "the shape stays closed after the slide");

    Vec2 polygon[8];
    check(level_shape_polygon(&level, shape, polygon, 8) == 4 &&
              nearv(polygon[0], v2(0, 40)) &&
              nearv(polygon[1], v2(100, 40)) &&
              nearv(polygon[2], v2(100, 100)) &&
              nearv(polygon[3], v2(0, 100)),
          "the reshaped polygon follows the moved edge");
    check(level.door_count == 1 && level.doors[0].wall == bottom_id &&
              nearf(level.doors[0].t, 0.5f) &&
              nearv(level_door_center(&level, &level.doors[0]), v2(50, 40)),
          "a door keeps its wall id and t and rides the moved edge");

    Level clamp;
    level_init(&clamp);
    int clamp_walls[4];
    ShapeId clamp_shape = add_rectangle(&clamp, v2(0, 0), 100, 100, clamp_walls);
    level_close_shape(&clamp, clamp_shape);
    check(level_slide_wall_edge(&clamp, clamp_walls[0], 140, 8),
          "a long slide clamps to the neighbor minimum length");
    check(nearv(clamp.walls[clamp_walls[0]].a, v2(0, 92)) &&
              nearv(clamp.walls[clamp_walls[0]].b, v2(100, 92)),
          "the clamped edge stops before the neighbor collapses");
    check(nearf(wall_length(&clamp.walls[clamp_walls[1]]), 8) &&
              nearf(wall_length(&clamp.walls[clamp_walls[3]]), 8),
          "the vertical neighbors keep exactly the minimum length");
    check(clamp.shapes[0].closed, "the clamped shape stays closed");

    Level before = clamp;
    check(!level_slide_wall_edge(&clamp, clamp_walls[0], 50, 8) &&
              memcmp(&clamp, &before, sizeof clamp) == 0,
          "a slide that would collapse a neighbor is rejected unchanged");
    check(!level_slide_wall_edge(&clamp, -1, 10, 8) &&
              memcmp(&clamp, &before, sizeof clamp) == 0,
          "a slide rejects a bad wall index unchanged");

    Level sideways;
    level_init(&sideways);
    int side_walls[4];
    ShapeId side_shape = add_rectangle(&sideways, v2(0, 0), 100, 100,
                                       side_walls);
    level_close_shape(&sideways, side_shape);
    check(level_slide_wall_edge(&sideways, side_walls[1], -40, 8),
          "slide a vertical edge by -40");
    check(nearv(sideways.walls[side_walls[1]].a, v2(60, 0)) &&
              nearv(sideways.walls[side_walls[1]].b, v2(60, 100)),
          "the vertical edge moves on x");
    check(nearv(sideways.walls[side_walls[0]].b, v2(60, 0)) &&
              nearv(sideways.walls[side_walls[2]].a, v2(60, 100)) &&
              nearv(sideways.walls[side_walls[3]].a, v2(0, 100)),
          "the horizontal neighbors stretch and the opposite edge stays");
    check(sideways.shapes[0].closed,
          "the vertically slid shape stays closed");
}

static void test_slide_edges_multi(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId shape = add_rectangle(&level, v2(0, 0), 100, 100, walls);
    check(level_close_shape(&level, shape),
          "close the rectangle before multi-edge sliding");

    bool bottom_only[4] = { true, false, false, false };
    check(level_slide_edges(&level, bottom_only, 4, v2(30, 40), 8),
          "slide the bottom edge and ignore the pointer x delta");
    check(nearv(level.walls[walls[0]].a, v2(0, 40)) &&
              nearv(level.walls[walls[0]].b, v2(100, 40)),
          "the selected bottom edge moves only on y");
    check(nearv(level.walls[walls[1]].a, v2(100, 40)) &&
              nearv(level.walls[walls[1]].b, v2(100, 100)) &&
              nearv(level.walls[walls[3]].a, v2(0, 100)) &&
              nearv(level.walls[walls[3]].b, v2(0, 40)),
          "the two vertical neighbours stretch to the moved edge");
    check(nearv(level.walls[walls[2]].a, v2(100, 100)) &&
              nearv(level.walls[walls[2]].b, v2(0, 100)),
          "the top edge stays where it was");
    check(level.shapes[0].closed &&
              nearv(level.walls[walls[1]].a, level.walls[walls[0]].b) &&
              nearv(level.walls[walls[3]].b, level.walls[walls[0]].a) &&
              nearv(level.walls[walls[2]].a, level.walls[walls[1]].b),
          "the rectangle stays closed after sliding one edge");

    Level both;
    level_init(&both);
    int both_walls[4];
    ShapeId both_shape = add_rectangle(&both, v2(0, 0), 100, 100, both_walls);
    level_close_shape(&both, both_shape);
    bool bottom_and_top[4] = { true, false, true, false };
    check(level_slide_edges(&both, bottom_and_top, 4, v2(0, 40), 8),
          "slide the bottom and top edges together");
    check(nearv(both.walls[both_walls[0]].a, v2(0, 40)) &&
              nearv(both.walls[both_walls[0]].b, v2(100, 40)) &&
              nearv(both.walls[both_walls[2]].a, v2(100, 140)) &&
              nearv(both.walls[both_walls[2]].b, v2(0, 140)),
          "both horizontal edges move by the full delta");
    check(nearf(wall_length(&both.walls[both_walls[1]]), 100) &&
              nearf(wall_length(&both.walls[both_walls[3]]), 100),
          "the vertical neighbours keep their length when both edges move");
    check(both.shapes[0].closed &&
              nearv(both.walls[both_walls[1]].a, both.walls[both_walls[0]].b) &&
              nearv(both.walls[both_walls[1]].b, both.walls[both_walls[2]].a) &&
              nearv(both.walls[both_walls[3]].b, both.walls[both_walls[0]].a),
          "the shape stays closed when both edges move");

    Level corner;
    level_init(&corner);
    int corner_walls[4];
    ShapeId corner_shape = add_rectangle(&corner, v2(0, 0), 100, 100,
                                         corner_walls);
    level_close_shape(&corner, corner_shape);
    bool left_and_bottom[4] = { true, false, false, true };
    check(level_slide_edges(&corner, left_and_bottom, 4, v2(40, 30), 8),
          "drag the left and bottom edges diagonally");
    check(nearv(corner.walls[corner_walls[0]].a, v2(40, 30)) &&
              nearv(corner.walls[corner_walls[0]].b, v2(100, 30)),
          "the bottom edge follows the shared corner in both axes");
    check(nearv(corner.walls[corner_walls[3]].a, v2(40, 100)) &&
              nearv(corner.walls[corner_walls[3]].b, v2(40, 30)),
          "the left edge follows the shared corner in both axes");
    check(nearv(corner.walls[corner_walls[1]].a, v2(100, 30)) &&
              nearv(corner.walls[corner_walls[1]].b, v2(100, 100)) &&
              nearv(corner.walls[corner_walls[2]].a, v2(100, 100)) &&
              nearv(corner.walls[corner_walls[2]].b, v2(40, 100)),
          "the unselected top and right edges follow their moved endpoints");
    check(corner.shapes[0].closed &&
              nearv(corner.walls[corner_walls[0]].a,
                    corner.walls[corner_walls[3]].b) &&
              nearv(corner.walls[corner_walls[1]].a,
                    corner.walls[corner_walls[0]].b) &&
              nearv(corner.walls[corner_walls[2]].a,
                    corner.walls[corner_walls[1]].b) &&
              nearv(corner.walls[corner_walls[3]].a,
                    corner.walls[corner_walls[2]].b),
          "the diagonally dragged shape stays closed");

    Level clamp;
    level_init(&clamp);
    int clamp_walls[4];
    ShapeId clamp_shape = add_rectangle(&clamp, v2(0, 0), 100, 100,
                                        clamp_walls);
    level_close_shape(&clamp, clamp_shape);
    bool clamp_edges[4] = { true, false, false, true };
    check(level_slide_edges(&clamp, clamp_edges, 4, v2(140, 140), 60),
          "an oversized diagonal drag clamps instead of collapsing walls");
    bool all_keep = true;
    float shortest = INFINITY;
    for (int i = 0; i < clamp.wall_count; i++) {
        float len = wall_length(&clamp.walls[i]);
        shortest = fminf(shortest, len);
        if (len < 60.0f - 1e-4f) all_keep = false;
    }
    check(all_keep && nearf(shortest, 60.0f),
          "the clamp keeps every wall at or above min_len");
    check(nearv(clamp.walls[clamp_walls[0]].a, v2(40, 40)) &&
              nearv(clamp.walls[clamp_walls[0]].b, v2(100, 40)) &&
              nearv(clamp.walls[clamp_walls[3]].b, v2(40, 40)),
          "the clamp stops the moving corner before either wall flips");
    check(clamp.shapes[0].closed, "the clamped shape stays closed");

    Level still = clamp;
    check(!level_slide_edges(&clamp, clamp_edges, 4, v2(0, 0), 60) &&
              memcmp(&clamp, &still, sizeof clamp) == 0,
          "a zero multi-edge delta changes nothing");
}

static void test_move_walls(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId shape = add_rectangle(&level, v2(0, 0), 100, 100, walls);
    level_close_shape(&level, shape);
    WallId ids[4];
    for (int i = 0; i < 4; i++) ids[i] = level.walls[walls[i]].id;
    level_add_door(&level, ids[0], 0.5f, 20);

    bool selected[4] = { true, true, true, true };
    Vec2 delta = v2(25, -15);
    check(level_move_walls(&level, selected, 4, delta),
          "move every wall of a shape by the drag delta");
    check(nearv(level.walls[walls[0]].a, v2(25, -15)) &&
              nearv(level.walls[walls[0]].b, v2(125, -15)) &&
              nearv(level.walls[walls[2]].a, v2(125, 85)) &&
              nearv(level.walls[walls[2]].b, v2(25, 85)),
          "each wall translates by exactly the delta");
    check(level.walls[walls[0]].id == ids[0] &&
              level.walls[walls[1]].id == ids[1] &&
              level.walls[walls[2]].id == ids[2] &&
              level.walls[walls[3]].id == ids[3] &&
              level.walls[walls[0]].shape == shape,
          "wall ids and shape membership survive the move");
    check(level.door_count == 1 && level.doors[0].wall == ids[0] &&
              nearf(level.doors[0].t, 0.5f) &&
              nearv(level_door_center(&level, &level.doors[0]), v2(75, -15)),
          "a door stays on its wall and rides the translation");

    Level before = level;
    check(!level_move_walls(&level, selected, 4, v2(0, 0)) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects a zero delta unchanged");
    check(!level_move_walls(&level, selected, 4, v2(NAN, 0)) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects a NaN delta unchanged");
    check(!level_move_walls(&level, selected, 4, v2(INFINITY, 0)) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects an infinite delta unchanged");
    check(!level_move_walls(&level, NULL, 4, delta) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects a null selection unchanged");
    check(!level_move_walls(&level, selected, -1, delta) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects a negative count unchanged");
    check(!level_move_walls(&level, selected, level.wall_count + 1, delta) &&
              memcmp(&level, &before, sizeof level) == 0,
          "move walls rejects a count past the wall array unchanged");
}

static void test_shape_at(void) {
    Level level;
    level_init(&level);
    int outer_walls[4];
    int inner_walls[4];
    ShapeId outer = add_rectangle(&level, v2(0, 0), 200, 200, outer_walls);
    check(level_close_shape(&level, outer),
          "close the outer rectangle for shape_at");
    ShapeId inner = add_rectangle(&level, v2(50, 50), 100, 100, inner_walls);
    check(level_close_shape(&level, inner),
          "close the nested rectangle for shape_at");

    check(level_shape_at(&level, v2(100, 100)) == 1,
          "shape_at returns the innermost closed shape under the point");
    check(level_shape_at(&level, v2(20, 20)) == 0,
          "shape_at returns the outer shape outside the inner one");
    check(level_shape_at(&level, v2(300, 20)) == -1,
          "shape_at misses a point outside every closed shape");

    int twin_walls[4];
    ShapeId twin = add_rectangle(&level, v2(50, 50), 100, 100, twin_walls);
    check(level_close_shape(&level, twin),
          "close a second identical outline for shape_at");
    check(level_shape_at(&level, v2(100, 100)) == 2,
          "shape_at prefers the newest of two identical outlines");

    Level open;
    level_init(&open);
    ShapeId open_shape = level_add_shape(&open);
    level_add_wall_to_shape(&open, open_shape, v2(0, 0), v2(100, 0));
    level_add_wall_to_shape(&open, open_shape, v2(100, 0), v2(100, 100));
    level_add_wall_to_shape(&open, open_shape, v2(0, 0), v2(0, 100));
    check(!open.shapes[0].closed &&
              level_shape_at(&open, v2(50, 50)) == -1,
          "shape_at ignores an open shape");
}

static void test_save_load_shapes(void) {
    Level src;
    level_init(&src);
    int walls[4];
    ShapeId shape = add_rectangle(&src, v2(0, 0), 100, 100, walls);
    check(level_close_shape(&src, shape), "prepare a closed shape");
    level_add_door(&src, src.walls[walls[0]].id, 0.5f, 20);

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_shapes_%ld.lvl",
             (long)getpid());
    LevelError err;
    check(level_save(&src, path, &err), "save a closed filled shape");

    char file[8192] = { 0 };
    FILE* f = fopen(path, "rb");
    check(f != NULL, "saved shape file is readable");
    if (f) {
        size_t got = fread(file, 1, sizeof file - 1, f);
        file[got] = '\0';
        fclose(f);
    }
    check(strncmp(file, "ink-level 4\n", 12) == 0,
          "shape save starts with ink-level 4");
    check(strstr(file, "shape 1 1 0\n") != NULL,
          "shape save writes the closed flag and the legacy fill column as 0");
    check(strstr(file, "wall 1 1 0.000 0.000 100.000 0.000\n") != NULL,
          "shape save writes the wall's shape id");

    Level dst;
    level_init(&dst);
    check(level_load(&dst, path, &err), "load a version 2 shape file");
    check(dst.shape_count == 1 && dst.shapes[0].id == 1 &&
              dst.shapes[0].closed,
          "roundtrip preserves the closed flag");
    check(dst.wall_count == 4 && dst.walls[0].shape == 1 &&
              dst.walls[1].shape == 1 && dst.walls[2].shape == 1 &&
              dst.walls[3].shape == 1,
          "roundtrip preserves every wall's shape id");
    check(dst.next_shape_id == 2,
          "shape load sets next_shape_id to max shape id + 1");
    Vec2 polygon[8];
    check(level_shape_polygon(&dst, 1, polygon, 8) == 4 &&
              nearv(polygon[2], v2(100, 100)),
          "the loaded shape keeps its polygon");
    int added = level_add_wall(&dst, v2(0, 0), v2(0, 50));
    check(added == 4 && dst.walls[4].id == 5 && dst.walls[4].shape == 2 &&
              dst.next_shape_id == 3,
          "a wall added after loading gets the next wall and shape ids");

    char v1_path[256];
    snprintf(v1_path, sizeof v1_path, "/tmp/ink_ribbon_v1_%ld.lvl",
             (long)getpid());
    check(write_text_file(v1_path,
                          "ink-level 1\n"
                          "wall 10 0.000 0.000 50.000 0.000\n"
                          "wall 11 50.000 0.000 50.000 50.000\n"),
          "write a version 1 fixture");
    Level old;
    level_init(&old);
    check(level_load(&old, v1_path, &err), "version 1 files still load");
    check(old.shape_count == 2 && old.shapes[0].id == 1 &&
              old.shapes[1].id == 2 && !old.shapes[0].closed &&
              !old.shapes[1].closed &&
              old.walls[0].shape == 1 && old.walls[1].shape == 2,
          "version 1 gives every wall one fresh open shape");
    check(old.next_wall_id == 12 && old.next_shape_id == 3,
          "version 1 load continues both id sequences");

    char bad_path[256];
    snprintf(bad_path, sizeof bad_path, "/tmp/ink_ribbon_bad_shape_%ld.lvl",
             (long)getpid());
    Level intact;
    level_init(&intact);
    level_add_wall(&intact, v2(0, 0), v2(5, 0));
    Level snapshot = intact;

    check(write_text_file(bad_path,
                          "ink-level 2\n"
                          "wall 1 9 0.000 0.000 10.000 0.000\n"),
          "write an unknown-shape fixture");
    check(!level_load(&intact, bad_path, &err),
          "load rejects a wall on an unknown shape");
    check(strncmp(err.message, "line 2:", 7) == 0,
          "unknown shape error names the wall line");
    check(memcmp(&intact, &snapshot, sizeof intact) == 0,
          "a rejected shape load leaves the target level untouched");

    check(write_text_file(bad_path,
                          "ink-level 2\n"
                          "shape 1 0 0\n"
                          "shape 1 0 0\n"),
          "write a duplicate-shape fixture");
    check(!level_load(&intact, bad_path, &err),
          "load rejects duplicate shape ids");

    check(write_text_file(bad_path,
                          "ink-level 2\n"
                          "shape 1 1 0\n"
                          "wall 1 1 0.000 0.000 10.000 0.000\n"
                          "wall 2 1 10.000 0.000 10.000 10.000\n"),
          "write a short closed-shape fixture");
    check(!level_load(&intact, bad_path, &err),
          "load rejects a closed shape with fewer than three walls");

    check(write_text_file(bad_path,
                          "ink-level 2\n"
                          "shape 1 0 7\n"
                          "wall 1 1 0.000 0.000 10.000 0.000\n"),
          "write a legacy-fill fixture");
    check(level_load(&intact, bad_path, &err) && intact.shape_count == 1,
          "load ignores the legacy fill column");
    check(write_text_file(bad_path,
                          "ink-level 3\n"
                          "shape 1 0 0\n"
                          "room 1 4 0.000 0.000 10.000 0.000 10.000 10.000 "
                          "0.000 10.000\n"
                          "wall 1 1 0.000 0.000 10.000 0.000\n"),
          "write a legacy room fixture");
    check(level_load(&intact, bad_path, &err) && intact.wall_count == 1,
          "load skips a legacy room record");

    remove(path);
    remove(v1_path);
    remove(bad_path);
}

static void test_cut_wall_span(void) {
    Level level;
    int dropped = -1;

    /* A middle cut of one wall leaves the near piece on the old wall and the
       far piece on a new wall of the same shape. */
    level_init(&level);
    int index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    ShapeId shape = level.walls[0].shape;
    WallId id = level.walls[0].id;
    check(level_cut_wall_span(&level, index, 0.2f, 0.6f, &dropped),
          "cut the middle out of a wall");
    check(level.wall_count == 2 && level.shape_count == 1 &&
              level.walls[0].id == id && level.walls[1].id != id &&
              level.walls[0].shape == shape && level.walls[1].shape == shape,
          "a middle cut leaves two walls on the one shape with a fresh wall id");
    check(nearv(level.walls[0].a, v2(0, 0)) &&
              nearv(level.walls[0].b, v2(20, 0)) &&
              nearv(level.walls[1].a, v2(60, 0)) &&
              nearv(level.walls[1].b, v2(100, 0)),
          "the cut leaves the walls on either side of the removed section");
    check(dropped == 0, "a cut with no doors drops no doors");

    /* The two parameters are an interval, not a direction. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    check(level_cut_wall_span(&level, index, 0.6f, 0.2f, &dropped) &&
              level.wall_count == 2 && nearv(level.walls[0].b, v2(20, 0)) &&
              nearv(level.walls[1].a, v2(60, 0)),
          "a reversed pair of parameters cuts the same section");

    /* Cutting a middle section of a closed outline keeps the shape record
       closed and adds one wall to it. */
    level_init(&level);
    int rect_walls[4];
    ShapeId rect = add_rectangle(&level, v2(0, 0), 100, 100, rect_walls);
    check(level_close_shape(&level, rect), "close the rectangle before a cut");
    check(level_cut_wall_span(&level, rect_walls[0], 0.2f, 0.6f, &dropped),
          "cut the middle out of a closed rectangle's top wall");
    const Shape* record = level_shape_by_id_const(&level, rect);
    int top_pieces = 0;
    for (int i = 0; i < level.wall_count; i++) {
        const Wall* w = &level.walls[i];
        if (w->shape == rect && nearf(w->a.y, 0) && nearf(w->b.y, 0)) top_pieces++;
    }
    check(level.wall_count == 5 && level.shape_count == 1 && record &&
              record->closed && top_pieces == 2,
          "a middle cut splits one wall in two and leaves the shape closed");

    /* A cut from the start removes the wall and leaves only the far piece. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    id = level.walls[0].id;
    check(level_cut_wall_span(&level, index, 0.0f, 0.4f, &dropped),
          "cut a wall from its start");
    check(level.wall_count == 1 && level.walls[0].id != id &&
              nearv(level.walls[0].a, v2(40, 0)) &&
              nearv(level.walls[0].b, v2(100, 0)),
          "a cut from the start leaves only the remaining wall");

    /* A cut to the end keeps the old wall for the near piece. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    id = level.walls[0].id;
    check(level_cut_wall_span(&level, index, 0.6f, 1.0f, &dropped),
          "cut a wall to its end");
    check(level.wall_count == 1 && level.walls[0].id == id &&
              nearv(level.walls[0].a, v2(0, 0)) &&
              nearv(level.walls[0].b, v2(60, 0)),
          "a cut to the end leaves one wall that keeps the old id");

    /* Removing every wall removes the shape with it. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    check(level_cut_wall_span(&level, index, 0.0f, 1.0f, &dropped) &&
              level.wall_count == 0 && level.shape_count == 0,
          "a cut of the whole wall removes the empty shape");

    /* Parameters outside 0..1 are clamped to the wall. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    check(level_cut_wall_span(&level, index, -0.5f, 1.5f, &dropped) &&
              level.wall_count == 0 && level.shape_count == 0,
          "parameters outside 0..1 clamp to the whole wall");

    /* Doors sort by centre: inside goes, before stays on the shortened wall,
       after moves to the new wall, and both keep their world centre. */
    level_init(&level);
    index = level_add_wall(&level, v2(0, 0), v2(100, 0));
    WallId host = level.walls[0].id;
    check(level_add_door(&level, host, 0.1f, 10) == 0 &&
              level_add_door(&level, host, 0.35f, 10) == 1 &&
              level_add_door(&level, host, 0.8f, 10) == 2,
          "place a door before, inside, and after the span");
    dropped = -1;
    check(level_cut_wall_span(&level, index, 0.2f, 0.6f, &dropped) &&
              level.door_count == 2 && dropped == 1,
          "a door inside the span goes and is counted");
    check(level.doors[0].wall == host &&
              nearv(level_door_center(&level, &level.doors[0]), v2(10, 0)),
          "a door before the span keeps its wall and world centre");
    check(level.doors[1].wall != host &&
              level.doors[1].wall == level.walls[1].id &&
              nearv(level_door_center(&level, &level.doors[1]), v2(80, 0)),
          "a door beyond the span moves to the new wall and keeps its centre");

    /* Rejections leave the level byte for byte untouched. */
    level_init(&level);
    level_add_wall(&level, v2(0, 0), v2(100, 0));
    level_add_door(&level, level.walls[0].id, 0.5f, 10);
    Level snapshot = level;
    dropped = 7;
    check(!level_cut_wall_span(&level, 0, 0.5f, 0.5f, &dropped) &&
              memcmp(&level, &snapshot, sizeof level) == 0 && dropped == 0,
          "a zero length span is rejected and changes nothing");
    check(!level_cut_wall_span(&level, 4, 0.1f, 0.2f, &dropped) &&
              memcmp(&level, &snapshot, sizeof level) == 0,
          "a wall index out of range is rejected and changes nothing");
    check(!level_cut_wall_span(&level, 0, 0.1f, 0.1004f, &dropped) &&
              memcmp(&level, &snapshot, sizeof level) == 0,
          "a span shorter than 1e-3 is rejected and changes nothing");
    check(!level_cut_wall_span(&level, 0, NAN, 0.5f, &dropped) &&
              memcmp(&level, &snapshot, sizeof level) == 0,
          "a non-finite parameter is rejected and changes nothing");
}

static bool has_wall(const Level* level, Vec2 a, Vec2 b) {
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        if ((nearv(w->a, a) && nearv(w->b, b)) ||
            (nearv(w->a, b) && nearv(w->b, a))) {
            return true;
        }
    }
    return false;
}

static void test_move_vertex(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId rect = add_rectangle(&level, v2(0, 0), 100, 100, walls);
    check(level_close_shape(&level, rect), "close the rectangle before a corner move");
    check(level_move_vertex(&level, v2(0, 0), v2(20, 30)),
          "move a rectangle corner in both axes");
    check(nearv(level.walls[walls[0]].a, v2(20, 30)) &&
              nearv(level.walls[walls[0]].b, v2(100, 30)),
          "the top wall follows the corner on its free axis");
    check(nearv(level.walls[walls[3]].a, v2(20, 100)) &&
              nearv(level.walls[walls[3]].b, v2(20, 30)),
          "the left wall follows the corner on its free axis");
    check(nearv(level.walls[walls[1]].a, v2(100, 30)) &&
              nearv(level.walls[walls[2]].b, v2(20, 100)),
          "the walls across the rectangle stay joined to the moved sides");
    bool orthogonal = true;
    for (int i = 0; i < level.wall_count; i++) {
        float dx = fabsf(level.walls[i].b.x - level.walls[i].a.x);
        float dy = fabsf(level.walls[i].b.y - level.walls[i].a.y);
        if (dx > 1e-3f && dy > 1e-3f) orthogonal = false;
    }
    const Shape* record = level_shape_by_id_const(&level, rect);
    check(orthogonal && record && record->closed,
          "a corner move keeps every wall orthogonal and the shape closed");
    int at_corner = 0;
    for (int i = 0; i < level.wall_count; i++) {
        if (nearv(level.walls[i].a, v2(20, 30)) ||
            nearv(level.walls[i].b, v2(20, 30))) {
            at_corner++;
        }
    }
    check(at_corner == 2,
          "the moved corner is shared by the two walls that meet there");

    /* A move that would collapse the left wall is rejected whole. */
    Level snapshot = level;
    check(!level_move_vertex(&level, v2(20, 30), v2(20, 100)) &&
              memcmp(&level, &snapshot, sizeof level) == 0,
          "a corner move that would collapse a wall is rejected and changes nothing");

    /* A T junction moves every wall at the shared point. */
    level_init(&level);
    level_add_wall(&level, v2(-50, 0), v2(0, 0));
    level_add_wall(&level, v2(0, 0), v2(50, 0));
    level_add_wall(&level, v2(0, 0), v2(0, 50));
    check(level_move_vertex(&level, v2(0, 0), v2(10, 10)),
          "move the shared corner of a T junction");
    int joined = 0;
    for (int i = 0; i < level.wall_count; i++) {
        if (nearv(level.walls[i].a, v2(10, 10)) ||
            nearv(level.walls[i].b, v2(10, 10))) {
            joined++;
        }
    }
    check(joined == 3 && nearv(level.walls[0].a, v2(-50, 10)) &&
              nearv(level.walls[1].b, v2(50, 10)) &&
              nearv(level.walls[2].b, v2(10, 50)),
          "all three walls at the corner stay joined and orthogonal");
    check(!level_move_vertex(&level, v2(200, 200), v2(210, 210)),
          "a corner move with no wall at the point is rejected");
}

static void test_cut_two_walls(void) {
    Level level;
    level_init(&level);
    int horizontal = level_add_wall(&level, v2(0, 0), v2(100, 0));
    WallId horizontal_id = level.walls[horizontal].id;
    int vertical = level_add_wall(&level, v2(50, -50), v2(50, 50));
    WallId vertical_id = level.walls[vertical].id;

    /* The editor's Delete finds each wall by id because a cut appends a tail
       and can renumber what follows. */
    WallId ids[2] = { horizontal_id, vertical_id };
    bool cut = true;
    for (int i = 0; i < 2; i++) {
        int index = level_find_wall_index(&level, ids[i]);
        int dropped = 0;
        if (index < 0 ||
            !level_cut_wall_span(&level, index, 0.2f, 0.6f, &dropped)) {
            cut = false;
        }
    }
    check(cut && level.wall_count == 4,
          "two spans on two walls cut in one call pattern leave four pieces");
    check(has_wall(&level, v2(0, 0), v2(20, 0)) &&
              has_wall(&level, v2(60, 0), v2(100, 0)) &&
              has_wall(&level, v2(50, -50), v2(50, -30)) &&
              has_wall(&level, v2(50, 10), v2(50, 50)),
          "both walls keep the pieces outside their spans");
    check(level_wall_by_id_const(&level, horizontal_id) &&
              level_wall_by_id_const(&level, vertical_id),
          "each cut wall keeps its id on the near piece");
}

static void test_nav_grid(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId room = add_rectangle(&level, v2(-100, -100), 200, 200, walls);
    level_close_shape(&level, room);
    int inner = level_add_wall(&level, v2(0, -100), v2(0, 100));
    WallId inner_id = level.walls[inner].id;
    NavGrid nav;
    check(nav_build(&nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav grid builds inside the room");
    int start = nav_cell_at_world(&nav, v2(-40, 0));
    int goal = nav_cell_at_world(&nav, v2(40, 0));
    int path[NAV_MAX_PATH];
    check(start >= 0 && goal >= 0, "nav finds the start and goal cells");
    check(nav_find_path(&nav, start, goal, path, NAV_MAX_PATH) == 0,
          "a solid wall blocks the path");
    check(!nav_line_clear(&nav, v2(-20, 20), v2(20, 20)),
          "a short line across a solid wall is not clear");

    check(level_add_door(&level, inner_id, 0.5f, 20.0f) == 0,
          "add a door through the blocking wall");
    check(nav_build(&nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav grid rebuilds with the door");
    start = nav_cell_at_world(&nav, v2(-40, 0));
    goal = nav_cell_at_world(&nav, v2(40, 0));
    int count = nav_find_path(&nav, start, goal, path, NAV_MAX_PATH);
    check(count > 1, "the path crosses the door");
    if (count > 1) {
        bool through_door = false;
        for (int i = 1; i < count; i++) {
            Vec2 a = nav_cell_center(&nav, path[i - 1]);
            Vec2 b = nav_cell_center(&nav, path[i]);
            if (a.x <= 0.0f && b.x >= 0.0f) through_door = true;
        }
        check(through_door, "the path crosses from one side of the door to the other");
        Vec2 smooth[NAV_MAX_PATH];
        int smooth_count = nav_smooth_path(&nav, path, count, smooth,
                                           NAV_MAX_PATH);
        check(smooth_count > 1, "the path smooths to at least two waypoints");
        bool clear = true;
        for (int i = 1; i < smooth_count; i++) {
            if (!nav_line_clear(&nav, smooth[i - 1], smooth[i])) clear = false;
        }
        check(clear, "every smoothed segment stays on open cells");
        check(v2_dist(smooth[0], nav_cell_center(&nav, path[0])) < 0.01f &&
                  v2_dist(smooth[smooth_count - 1],
                          nav_cell_center(&nav, path[count - 1])) < 0.01f,
              "smoothing keeps the route endpoints");
        bool centered = false;
        for (int i = 0; i < smooth_count; i++) {
            if (v2_dist(smooth[i], v2(0, 0)) < 0.05f) centered = true;
        }
        check(centered, "the smoothed route passes through the door centre");
    }
}

static void test_nav_solid_wall(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId room = add_rectangle(&level, v2(-100, -100), 200, 200, walls);
    level_close_shape(&level, room);
    level_add_wall(&level, v2(-100, 5), v2(100, 5));
    NavGrid nav;
    check(nav_build(&nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav builds with a solid horizontal wall");
    int start = nav_cell_at_world(&nav, v2(0, -30));
    int goal = nav_cell_at_world(&nav, v2(0, 50));
    int path[NAV_MAX_PATH];
    check(nav_find_path(&nav, start, goal, path, NAV_MAX_PATH) == 0,
          "A* cannot cross a solid wall on a diagonal");
}

/* Sample the smoothed route between two world points and assert the shape
   contract shared by all four doorway directions. */
static void check_nav_door_case(const Level* level, Vec2 from, Vec2 to,
                                Vec2 door_center, const char* label) {
    NavGrid* nav = malloc(sizeof(NavGrid));
    bool built = nav && nav_build(nav, level, NAV_CELL_SIZE, 3.2f);
    bool through = false;
    bool clear = true;
    float worst_turn = 0.0f;
    int count = 0;
    if (built) {
        int start = nav_cell_at_world(nav, from);
        int goal = nav_cell_at_world(nav, to);
        int cells[NAV_MAX_PATH];
        int raw = nav_find_path(nav, start, goal, cells, NAV_MAX_PATH);
        Vec2 path[NAV_MAX_PATH];
        count = raw > 0 ? nav_smooth_path(nav, cells, raw, path, NAV_MAX_PATH)
                        : 0;
        for (int i = 0; i < count; i++) {
            if (v2_dist(path[i], door_center) < 0.05f) through = true;
            if (i > 0 && !nav_line_clear(nav, path[i - 1], path[i])) {
                clear = false;
            }
            if (i > 0 && i + 1 < count) {
                Vec2 u = v2_sub(path[i], path[i - 1]);
                Vec2 v = v2_sub(path[i + 1], path[i]);
                float lu = v2_len(u);
                float lv = v2_len(v);
                if (lu > 0.0001f && lv > 0.0001f) {
                    float dot =
                        clampf(v2_dot(u, v) / (lu * lv), -1.0f, 1.0f);
                    float turn = acosf(dot) * 57.29578f;
                    if (turn > worst_turn) worst_turn = turn;
                }
            }
        }
    }
    char name[192];
    snprintf(name, sizeof name, "%s", label);
    check(built && count > 0 && through && clear && worst_turn < 30.0f &&
              count < 120,
          name);
    free(nav);
}

static void test_nav_door_both_directions(void) {
    /* A vertical doorway joins left and right rooms: eastbound and westbound
       walks must both pass its centre without bending backwards. */
    Level vertical;
    level_init(&vertical);
    check(level_add_rect_shape(&vertical,
                               (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "door test: add the left room");
    check(level_add_rect_shape(&vertical,
                               (Rect){ { 100, 0 }, { 200, 100 } }) != 0,
          "door test: add the right room");
    WallId vwall = 0;
    for (int i = 0; i < vertical.wall_count; i++) {
        const Wall* w = &vertical.walls[i];
        if (fabsf(w->a.x - 100.0f) < 0.01f &&
            fabsf(w->b.x - 100.0f) < 0.01f) {
            vwall = w->id;
            break;
        }
    }
    check(vwall != 0 && level_add_door(&vertical, vwall, 0.5f, 10.0f) >= 0,
          "door test: open the vertical doorway");
    check_nav_door_case(&vertical, v2(50, 20), v2(150, 80), v2(100, 50),
                        "eastbound door route crosses the centre smoothly");
    check_nav_door_case(&vertical, v2(150, 80), v2(50, 20), v2(100, 50),
                        "westbound door route crosses the centre smoothly");
    check_nav_door_case(&vertical, v2(88, 12), v2(112, 88), v2(100, 50),
                        "steep door approach still passes the door centre");

    /* A horizontal doorway joins upper and lower rooms: southbound and
       northbound walks must curve the other way without an S-loop. */
    Level horizontal;
    level_init(&horizontal);
    check(level_add_rect_shape(&horizontal,
                               (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "door test: add the upper room");
    check(level_add_rect_shape(&horizontal,
                               (Rect){ { 0, 100 }, { 100, 200 } }) != 0,
          "door test: add the lower room");
    WallId hwall = 0;
    for (int i = 0; i < horizontal.wall_count; i++) {
        const Wall* w = &horizontal.walls[i];
        if (fabsf(w->a.y - 100.0f) < 0.01f &&
            fabsf(w->b.y - 100.0f) < 0.01f) {
            hwall = w->id;
            break;
        }
    }
    check(hwall != 0 && level_add_door(&horizontal, hwall, 0.5f, 10.0f) >= 0,
          "door test: open the horizontal doorway");
    check_nav_door_case(&horizontal, v2(20, 50), v2(80, 150), v2(50, 100),
                        "southbound door route crosses the centre smoothly");
    check_nav_door_case(&horizontal, v2(80, 150), v2(20, 50), v2(50, 100),
                        "northbound door route crosses the centre smoothly");
}

static void test_nav_nearest_open_cell_wall_aware(void) {
    Level level;
    level_init(&level);
    check(level_add_rect_shape(&level,
                               (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "snap test: add the left room");
    check(level_add_rect_shape(&level,
                               (Rect){ { 100, 0 }, { 200, 100 } }) != 0,
          "snap test: add the right room");
    NavGrid* nav = malloc(sizeof(NavGrid));
    check(nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
          "snap test: build the split floor");
    if (nav) {
        int left = nav_cell_at_world(nav, v2(50, 50));
        int snapped = nav_nearest_open_cell_clear(nav, v2(99.5f, 50.0f), 3, 0);
        check(snapped >= 0 && nav_cell_center(nav, snapped).x < 100.0f,
              "a point beside a solid wall never snaps across it");
        uint16_t comp = nav_cell_component(nav, left);
        snapped = nav_nearest_open_cell_clear(nav, v2(99.5f, 50.0f), 3, comp);
        check(snapped >= 0 && nav_cell_center(nav, snapped).x < 100.0f &&
                  nav_cell_component(nav, snapped) == comp,
              "the preferred component keeps the snap on the same side");
        free(nav);
    }
}

static void test_nav_components_and_unreachable(void) {
    Level level;
    level_init(&level);
    check(level_add_rect_shape(&level,
                               (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "component test: add the left room");
    check(level_add_rect_shape(&level,
                               (Rect){ { 100, 0 }, { 200, 100 } }) != 0,
          "component test: add the right room");
    NavGrid* nav = malloc(sizeof(NavGrid));
    bool built = nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f);
    check(built, "component test: build the closed pair");
    if (built) {
        int left = nav_cell_at_world(nav, v2(50, 50));
        int right = nav_cell_at_world(nav, v2(150, 50));
        int path[NAV_MAX_PATH];
        check(!nav_cells_connected(nav, left, right) &&
                  nav_find_path(nav, left, right, path, NAV_MAX_PATH) == 0,
              "a solid shared wall leaves the rooms unreachable");
        WallId shared = 0;
        for (int i = 0; i < level.wall_count; i++) {
            const Wall* w = &level.walls[i];
            if (fabsf(w->a.x - 100.0f) < 0.01f &&
                fabsf(w->b.x - 100.0f) < 0.01f) {
                shared = w->id;
                break;
            }
        }
        check(shared != 0 && level_add_door(&level, shared, 0.5f, 10.0f) >= 0 &&
                  nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
              "component test: rebuild with a doorway");
        left = nav_cell_at_world(nav, v2(50, 50));
        right = nav_cell_at_world(nav, v2(150, 50));
        check(nav_cells_connected(nav, left, right) &&
                  nav_find_path(nav, left, right, path, NAV_MAX_PATH) > 0,
              "a doorway joins the two components");
        free(nav);
    }
}

static bool test_segment_clip_rect(Vec2 a, Vec2 b, Rect r, float* out_t0,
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

static void test_nav_stair_no_diagonal_shortcut(void) {
    Level level;
    level_init(&level);
    int walls[4];
    ShapeId room = add_rectangle(&level, v2(0, 0), 200, 200, walls);
    level_close_shape(&level, room);
    int stair = level_add_stairs(&level, (Rect){ { 80, 60 }, { 100, 180 } },
                                 STAIRS_V, 12);
    check(stair >= 0, "stair shortcut test: add a vertical run");
    check(level_place_player(&level, v2(60, 185), 0.0f),
          "stair shortcut test: place the player at the run foot");
    NavGrid* nav = malloc(sizeof(NavGrid));
    bool built = nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f);
    check(built, "stair shortcut test: build the floor");
    if (built) {
        int start = nav_cell_at_world(nav, v2(60, 185));
        int goal = nav_cell_at_world(nav, v2(90, 120));
        int cells[NAV_MAX_PATH];
        int raw = nav_find_path(nav, start, goal, cells, NAV_MAX_PATH);
        Vec2 filtered[NAV_MAX_PATH];
        int fn = raw > 0 ? nav_filter_path(nav, cells, raw, filtered,
                                           NAV_MAX_PATH)
                         : 0;
        check(raw > 0 && fn >= 2,
              "stair shortcut test: route reaches the middle of the run");
        Rect r = level_stairs_rect(&level.stairs[0]);
        bool diagonal_cut = false;
        for (int i = 1; i < fn; i++) {
            Vec2 a = filtered[i - 1];
            Vec2 b = filtered[i];
            if (fabsf(a.x - b.x) < 0.01f || fabsf(a.y - b.y) < 0.01f) {
                continue;
            }
            float t0 = 0.0f, t1 = 0.0f;
            if (test_segment_clip_rect(a, b, r, &t0, &t1) &&
                v2_dist(v2_lerp(a, b, t0), v2_lerp(a, b, t1)) > 2.0f) {
                diagonal_cut = true;
            }
        }
        check(!diagonal_cut,
              "line-of-sight filtering never cuts diagonally across treads");
        free(nav);
    }
}

static void test_nav_dda_matches_clearance(void) {
    Level level;
    level_init(&level);
    check(level_add_rect_shape(&level,
                               (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "DDA test: add the left room");
    check(level_add_rect_shape(&level,
                               (Rect){ { 100, 0 }, { 200, 100 } }) != 0,
          "DDA test: add the right room");
    WallId shared = 0;
    for (int i = 0; i < level.wall_count; i++) {
        const Wall* w = &level.walls[i];
        if (fabsf(w->a.x - 100.0f) < 0.01f &&
            fabsf(w->b.x - 100.0f) < 0.01f) {
            shared = w->id;
            break;
        }
    }
    check(shared != 0 && level_add_door(&level, shared, 0.5f, 10.0f) >= 0,
          "DDA test: open a vertical doorway");
    NavGrid* nav = malloc(sizeof(NavGrid));
    bool built = nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f);
    check(built, "DDA test: build the doorway floor");
    if (built) {
        check(nav_line_clear(nav, v2(92, 50), v2(108, 50)),
              "DDA test: a doorway centre line is clear");
        check(!nav_line_clear(nav, v2(92, 59), v2(108, 59)),
              "DDA test: a line shifted into the jamb is blocked");
        check(!nav_line_clear(nav, v2(92, 20), v2(108, 20)),
              "DDA test: a line through solid wall is blocked");
        free(nav);
    }
}

static void test_player(void) {
    Level level;
    level_init(&level);
    check(level_is_empty(&level), "a level with no player is empty");
    check(level_place_player(&level, v2(12, 34), 1.5f),
          "place the one player marker");
    check(level.player_present && nearv(level.player_pos, v2(12, 34)) &&
              nearf(level.player_heading, 1.5f),
          "the player keeps its position and heading");
    Rect b = level_bounds(&level);
    check(nearv(b.min, v2(12, 34)) && nearv(b.max, v2(12, 34)),
          "the player contributes to the level bounds");
    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_player_%ld.lvl", (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save a player level");
    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err) && loaded.player_present &&
              nearv(loaded.player_pos, v2(12, 34)) &&
              nearf(loaded.player_heading, 1.5f),
          "the player survives save and load");
    check(level_remove_player(&loaded) && !loaded.player_present,
          "remove the player");
    remove(path);
}


static void test_onion_skins(void) {
    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_onion_%ld.lvl",
             (long)getpid());

    Level level;
    level_init(&level);
    check(level.onion.floor_index == -1 &&
              nearf(level.onion.floor_alpha, 0.25f) &&
              nearf(level.onion.image_alpha, 0.35f) &&
              nearf(level.onion.image_scale, 1.0f),
          "a new level starts with onion skins off and default opacities");
    level.onion.image_present = true;
    snprintf(level.onion.image_path, sizeof level.onion.image_path,
             "/tmp/reference floor skin.png");
    level.onion.image_show = false;
    level.onion.image_alpha = 0.42f;
    level.onion.image_scale = 1.75f;
    level.onion.image_offset = v2(12.5f, -7.25f);
    level.onion.image_fit = (Rect){ { 1, 2 }, { 301, 202 } };
    level.onion.image_pivot = v2(-17.5f, 42.25f);
    level.onion.image_pivot_set = true;
    level.onion.floor_index = 2;
    level.onion.floor_alpha = 0.61f;

    LevelError err;
    check(level_save(&level, path, &err), "save onion skin state");
    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err), "load onion skin state");
    check(loaded.onion.image_present &&
              strcmp(loaded.onion.image_path,
                     "/tmp/reference floor skin.png") == 0 &&
              !loaded.onion.image_show &&
              nearf(loaded.onion.image_alpha, 0.42f) &&
              nearf(loaded.onion.image_scale, 1.75f) &&
              nearv(loaded.onion.image_offset, v2(12.5f, -7.25f)) &&
              nearv(loaded.onion.image_fit.min, v2(1, 2)) &&
              nearv(loaded.onion.image_fit.max, v2(301, 202)) &&
              loaded.onion.image_pivot_set &&
              nearv(loaded.onion.image_pivot, v2(-17.5f, 42.25f)) &&
              loaded.onion.floor_index == 2 &&
              nearf(loaded.onion.floor_alpha, 0.61f),
          "onion skins survive save and load, including a path with spaces");
    remove(path);
}

static void test_path_clearance_and_door_center(void) {
    Level level;
    level_init(&level);
    check(level_add_rect_shape(&level, (Rect){ { 0, 0 }, { 100, 100 } }) != 0,
          "add the left room");
    check(level_add_rect_shape(&level, (Rect){ { 100, 0 }, { 200, 100 } }) != 0,
          "add the right room");
    WallId shared = 0;
    for (int i = 0; i < level.wall_count; i++) {
        const Wall* w = &level.walls[i];
        if (fabsf(w->a.x - 100.0f) < 0.01f &&
            fabsf(w->b.x - 100.0f) < 0.01f) {
            shared = w->id;
            break;
        }
    }
    check(shared != 0, "find the shared wall");
    check(level_add_door(&level, shared, 0.5f, 10.0f) >= 0,
          "add a door between the rooms");
    level_place_player(&level, v2(50, 50), 0.0f);

    NavGrid* nav = malloc(sizeof(NavGrid));
    check(nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav builds around the doorway");
    if (nav) {
        int start = nav_cell_at_world(nav, v2(50, 50));
        int goal = nav_cell_at_world(nav, v2(150, 20));
        int cells[NAV_MAX_PATH];
        int raw = nav_find_path(nav, start, goal, cells, NAV_MAX_PATH);
        check(raw > 0, "find a path between the rooms");
        Vec2 path[NAV_MAX_PATH];
        int count = nav_smooth_path(nav, cells, raw, path, NAV_MAX_PATH);
        check(count >= 2, "smooth the doorway path");
        bool through_door = false;
        bool clear = true;
        float worst_turn = 0.0f;
        for (int i = 0; i < count; i++) {
            if (v2_dist(path[i], v2(100, 50)) < 0.05f) through_door = true;
            if (i > 0 && !nav_line_clear(nav, path[i - 1], path[i])) {
                clear = false;
            }
            if (i > 0 && i + 1 < count) {
                Vec2 u = v2_sub(path[i], path[i - 1]);
                Vec2 v = v2_sub(path[i + 1], path[i]);
                float lu = v2_len(u);
                float lv = v2_len(v);
                if (lu > 0.0001f && lv > 0.0001f) {
                    float dot = clampf(v2_dot(u, v) / (lu * lv), -1.0f, 1.0f);
                    float turn = acosf(dot) * 57.29578f;
                    if (turn > worst_turn) worst_turn = turn;
                }
            }
        }
        check(through_door, "the path passes through the door centre");
        check(clear, "every smoothed segment clears the walls");
        check(worst_turn < 30.0f, "the door path has no sharp kink");
        free(nav);
    }
}

static void test_hybrid_room_navigation(void) {
    Level level;
    level_init(&level);
    ShapeId a = level_add_shape(&level);
    ShapeId b = level_add_shape(&level);
    check(a != 0 && b != 0, "start two partial wall chains");
    /* Two open chains whose walls together enclose the player's room. */
    level_add_wall_to_shape(&level, a, v2(0, 0), v2(100, 0));
    level_add_wall_to_shape(&level, a, v2(100, 0), v2(100, 100));
    level_add_wall_to_shape(&level, b, v2(100, 100), v2(0, 100));
    level_add_wall_to_shape(&level, b, v2(0, 100), v2(0, 0));

    NavGrid* nav = malloc(sizeof(NavGrid));
    check(nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav builds before the player is placed");
    if (nav) {
        int cell = nav_cell_at_world(nav, v2(50, 50));
        check(nav_cell_is_open(nav, cell),
              "an enclosed hybrid room accepts the first placement");
        free(nav);
    }

    level_place_player(&level, v2(50, 50), 0.0f);
    nav = malloc(sizeof(NavGrid));
    check(nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav builds from the player's hybrid room");
    if (nav) {
        int cell = nav_cell_at_world(nav, v2(50, 50));
        check(nav_cell_is_open(nav, cell),
              "a room assembled from multiple open chains is walkable");
        int a_cell = nav_cell_at_world(nav, v2(20, 20));
        int b_cell = nav_cell_at_world(nav, v2(80, 80));
        int cells[NAV_MAX_PATH];
        check(nav_cell_is_open(nav, a_cell) &&
                  nav_cell_is_open(nav, b_cell) &&
                  nav_find_path(nav, a_cell, b_cell, cells, NAV_MAX_PATH) > 0,
              "paths cross a hybrid room assembled from open chains");
        free(nav);
    }
}

static void test_line_loop_navigation(void) {
    Level level;
    level_init(&level);
    ShapeId line = level_add_shape(&level);
    check(line != 0, "start a line-drawn room");
    level_add_wall_to_shape(&level, line, v2(0, 0), v2(100, 0));
    level_add_wall_to_shape(&level, line, v2(100, 0), v2(100, 100));
    level_add_wall_to_shape(&level, line, v2(100, 100), v2(0, 100));
    level_add_wall_to_shape(&level, line, v2(0, 100), v2(0, 0));
    check(!level.shapes[0].closed, "the line loop starts with no closed flag");
    ShapeId rect = level_add_rect_shape(&level, (Rect){ { 200, 0 }, { 300, 100 } });
    check(rect != 0, "add a rectangle room beside the line room");

    NavGrid* nav = malloc(sizeof(NavGrid));
    check(nav && nav_build(nav, &level, NAV_CELL_SIZE, 3.2f),
          "nav builds across mixed line and rectangle rooms");
    if (nav) {
        int line_cell = nav_cell_at_world(nav, v2(50, 50));
        int rect_cell = nav_cell_at_world(nav, v2(250, 50));
        check(nav_cell_is_open(nav, line_cell),
              "a visually closed line room is walkable");
        check(nav_cell_is_open(nav, rect_cell),
              "a rectangle room is walkable");
        free(nav);
    }

    char path[256];
    snprintf(path, sizeof path, "/tmp/ink_ribbon_line_loop_%ld.lvl",
             (long)getpid());
    LevelError err;
    check(level_save(&level, path, &err), "save the line loop room");
    Level loaded;
    level_init(&loaded);
    check(level_load(&loaded, path, &err) && loaded.shape_count >= 1 &&
              loaded.shapes[0].closed,
          "loading a geometric line loop normalizes it to closed");
    remove(path);
}

static bool load_floor(const char* path, Level* level) {
    LevelError err;
    return level_load(level, path, &err);
}

static float rect_overlap_area(Rect a, Rect b) {
    float x0 = a.min.x > b.min.x ? a.min.x : b.min.x;
    float y0 = a.min.y > b.min.y ? a.min.y : b.min.y;
    float x1 = a.max.x < b.max.x ? a.max.x : b.max.x;
    float y1 = a.max.y < b.max.y ? a.max.y : b.max.y;
    if (x1 <= x0 || y1 <= y0) return 0.0f;
    return (x1 - x0) * (y1 - y0);
}

static float rect_area(Rect r) {
    return (r.max.x - r.min.x) * (r.max.y - r.min.y);
}

int matching_stair(const Level* a, int ai, const Level* b) {
    Rect ra = level_stairs_rect(&a->stairs[ai]);
    int best = -1;
    float best_frac = 0.0f;
    for (int i = 0; i < b->stairs_count; i++) {
        Rect rb = level_stairs_rect(&b->stairs[i]);
        float overlap = rect_overlap_area(ra, rb);
        float frac = overlap / rect_area(ra);
        if (overlap > 0.0f && overlap / (rect_area(ra) + rect_area(rb) - overlap) >
                                  best_frac) {
            best_frac = frac;
            best = i;
        }
    }
    return best;
}

/* Pick a cell in the largest walkable region. Without a player marker, the
   old "first open cell" seed could land in a tiny enclosed fixture and make
   every stair look unreachable; the largest region is the map's real walk
   area. */
static int largest_walk_region_cell(const NavGrid* nav) {
    static int component[NAV_MAX_CELLS];
    static int queue[NAV_MAX_CELLS];
    static const int dx[8] = { 1, -1, 0, 0, 1, -1, 1, -1 };
    static const int dy[8] = { 0, 0, 1, -1, -1, -1, 1, 1 };
    int total = nav->cols * nav->rows;
    for (int i = 0; i < total; i++) component[i] = 0;
    int best_cell = -1;
    int best_size = 0;
    int region = 0;
    for (int seed = 0; seed < total; seed++) {
        if (!nav_cell_is_open(nav, seed) || component[seed]) continue;
        region++;
        int head = 0, tail = 0, size = 0;
        queue[tail++] = seed;
        component[seed] = region;
        while (head < tail) {
            int cell = queue[head++];
            size++;
            int x = cell % nav->cols;
            int y = cell / nav->cols;
            for (int d = 0; d < 8; d++) {
                if (!(nav->links[cell] & (1u << d))) continue;
                int nx = x + dx[d];
                int ny = y + dy[d];
                if (nx < 0 || ny < 0 || nx >= nav->cols || ny >= nav->rows) {
                    continue;
                }
                int next = ny * nav->cols + nx;
                if (!nav_cell_is_open(nav, next) || component[next]) continue;
                component[next] = region;
                queue[tail++] = next;
            }
        }
        if (size > best_size) {
            best_size = size;
            best_cell = seed;
        }
    }
    return best_cell;
}

static void test_floors(void) {
    Level f1, f2, f3;
    check(load_floor("levels/re2-library-1f.lvl", &f1), "loads the 1F floor");
    check(load_floor("levels/re2-library-2f.lvl", &f2), "loads the 2F floor");
    check(load_floor("levels/re2-library.lvl", &f3), "loads the 3F floor");
    int owners = (f1.player_present ? 1 : 0) + (f2.player_present ? 1 : 0) +
                 (f3.player_present ? 1 : 0);
    check(owners <= 1, "at most one floor document owns the player marker");

    Level* floors[3] = { &f1, &f2, &f3 };
    NavGrid* navs[3] = { NULL, NULL, NULL };
    for (int fi = 0; fi < 3; fi++) {
        Level* level = floors[fi];
        if (level->wall_count == 0 && level->stairs_count == 0 &&
            level->stairwell_count == 0) {
            continue;
        }
        NavGrid* nav = malloc(sizeof(NavGrid));
        check(nav && nav_build(nav, level, NAV_CELL_SIZE, 3.2f),
              "floor nav grid builds");
        navs[fi] = nav;
        int start = -1;
        if (level->player_present) {
            start = nav_cell_at_world(nav, level->player_pos);
        } else {
            /* With no player marker, seed the walk from the west stairwell
               that the whole floor set shares. */
            for (int i = 0; i < level->stairs_count && start < 0; i++) {
                Rect r = level_stairs_rect(&level->stairs[i]);
                Vec2 c = v2((r.min.x + r.max.x) * 0.5f,
                            (r.min.y + r.max.y) * 0.5f);
                int cell = nav_cell_at_world(nav, c);
                if (nav_cell_is_open(nav, cell)) start = cell;
            }
            if (start < 0) start = largest_walk_region_cell(nav);
        }
        check(nav_cell_is_open(nav, start), "floor has a walkable start cell");
    }

    /* Every 3D stairwell mouth meets an open cell on the floor it serves. */
    for (int fi = 0; fi < 2; fi++) {
        for (int i = 0; i < floors[fi]->stairwell_count; i++) {
            const Stairwell* sw = &floors[fi]->stairwells[i];
            int lo = sw->low_floor;
            int hi = sw->high_floor;
            if (lo < 0 || hi >= 3 || !navs[lo] || !navs[hi]) continue;
            Vec3 lo_mouth = stairwell_mouth_point(sw, false, 4.0f);
            Vec3 hi_mouth = stairwell_mouth_point(sw, true, 4.0f);
            int lc = nav_cell_at_world(navs[lo], v3_xy(lo_mouth));
            int hc = nav_cell_at_world(navs[hi], v3_xy(hi_mouth));
            if (!nav_cell_is_open(navs[lo], lc)) {
                lc = nav_nearest_open_cell_clear(navs[lo], v3_xy(lo_mouth), 3,
                                                 0);
            }
            if (!nav_cell_is_open(navs[hi], hc)) {
                hc = nav_nearest_open_cell_clear(navs[hi], v3_xy(hi_mouth), 3,
                                                 0);
            }
            check(lc >= 0 && nav_cell_is_open(navs[lo], lc),
                  "stairwell low mouth meets an open cell");
            check(hc >= 0 && nav_cell_is_open(navs[hi], hc),
                  "stairwell high mouth meets an open cell");
        }
    }
    for (int fi = 0; fi < 3; fi++) free(navs[fi]);

}

/* The shipped level set holds two Link pairs on the top-right floor switcher.
   Each side is a one-way record whose gate sits on the top edge of the right
   run. Upward travel crosses it southbound and downward travel northbound, and
   the walk leaves the gate on the destination floor at the landing past the
   run the player comes down. */
static Stairwell make_straight(int low, int high, Rect r, StairClimbDir dir,
                               int steps) {
    Stairwell sw;
    bool ok = stairwell_build_preset(STAIRWELL_STRAIGHT, r, dir, true, low,
                                     high, steps, 16.0f, STAIR_FADE_SMOOTH,
                                     0.0f, 0.68f, &sw);
    check(ok, "straight preset builds");
    return sw;
}

/* Unit tests for the procedural 3D Stairwell model: validation, preset and
   chain builders, flip/mirror, 3D sampling, and ink-level 4 round-trip. */
static void test_stairwells(void) {
    Level level;
    level_init(&level);
    check(level_is_empty(&level), "empty level has no stairwells");

    Rect box = { { 100.0f, 100.0f }, { 120.0f, 160.0f } };
    Stairwell sw = make_straight(0, 1, box, STAIR_CLIMB_NORTH, 12);
    check(sw.flight_count == 1 && sw.landing_count == 0,
          "straight stairwell has one flight");
    check(nearf(sw.flights[0].z_low, 0.0f) &&
              nearf(sw.flights[0].z_high, 1.0f),
          "straight stairwell spans 1F to 2F");
    check(level_stairwell_valid(&sw), "valid straight stairwell");
    check(level_add_stairwell(&level, &sw) == 0 &&
              level.stairwell_count == 1,
          "adds a stairwell");
    check(!level_is_empty(&level), "level with a stairwell is non-empty");

    /* Validation rejects the obvious bad records. */
    Stairwell bad = sw;
    bad.low_floor = 1;
    bad.high_floor = 0;
    check(!level_stairwell_valid(&bad), "rejects low_floor >= high_floor");
    bad = sw;
    bad.landing_count = 1;
    check(!level_stairwell_valid(&bad),
          "rejects landing_count != flight_count - 1");
    bad = sw;
    bad.flights[0].rect.max.y = bad.flights[0].rect.min.y + 4.0f;
    check(!level_stairwell_valid(&bad), "rejects a flight shorter than the run");
    bad = sw;
    bad.flights[0].rect.max.x = bad.flights[0].rect.min.x + 2.0f;
    check(!level_stairwell_valid(&bad),
          "rejects a flight narrower than the minimum width");
    bad = sw;
    bad.flights[0].steps = 1;
    check(!level_stairwell_valid(&bad), "rejects a step count below the floor");
    bad = sw;
    bad.flights[0].z_high = 0.5f;
    check(!level_stairwell_valid(&bad), "rejects a broken elevation chain");

    /* Every preset orientation and both turn sides builds and validates. */
    Rect square = { { 0.0f, 0.0f }, { 80.0f, 80.0f } };
    for (int dir = 0; dir < 4; dir++) {
        for (int right = 0; right <= 1; right++) {
            Stairwell s;
            check(stairwell_build_preset(
                      STAIRWELL_STRAIGHT, box, (StairClimbDir)dir, right != 0,
                      0, 1, 13, 16.0f, STAIR_FADE_SMOOTH, 0.0f, 0.68f, &s),
                  "straight preset builds for every direction");
            check(stairwell_build_preset(
                      STAIRWELL_L_TURN, square, (StairClimbDir)dir, right != 0,
                      0, 1, 13, 16.0f, STAIR_FADE_SMOOTH, 0.0f, 0.68f, &s),
                  "L-turn preset builds for every direction and side");
            check(level_stairwell_valid(&s),
                  "L-turn preset validates for every direction and side");
            check(stairwell_build_preset(
                      STAIRWELL_U_TURN, square, (StairClimbDir)dir, right != 0,
                      0, 1, 13, 16.0f, STAIR_FADE_SMOOTH, 0.0f, 0.68f, &s),
                  "U-switchback preset builds for every direction and side");
            check(level_stairwell_valid(&s),
                  "U-switchback preset validates for every direction and side");
            check(s.flight_count == 2 && s.landing_count == 1 &&
                      nearf(s.landings[0].z, 0.5f),
                  "U-switchback lands at 1.5F");
        }
    }

    /* Chain mode auto-generates the connecting landing. The published example:
       Flight 1 north, Flight 2 south, landing at 1.5F across both. */
    Rect chain_rects[2] = {
        { { 312.0f, -128.0f }, { 328.0f, -92.0f } },
        { { 328.0f, -128.0f }, { 344.0f, -92.0f } },
    };
    StairClimbDir chain_dirs[2] = { STAIR_CLIMB_NORTH, STAIR_CLIMB_SOUTH };
    int chain_steps[2] = { 13, 13 };
    Stairwell chain;
    check(stairwell_build_chain(chain_rects, chain_dirs, chain_steps, 2, 0, 1,
                                STAIR_FADE_SMOOTH, 0.0f, 0.68f, &chain),
          "builds a two-flight chain");
    check(chain.flight_count == 2 && chain.landing_count == 1,
          "chain has one landing");
    check(nearf(chain.flights[0].z_high, 0.5f) &&
              nearf(chain.flights[1].z_low, 0.5f) &&
              nearf(chain.landings[0].z, 0.5f),
          "chain splits elevation at 1.5F");
    check(nearv(chain.landings[0].rect.min, v2(312.0f, -144.0f)) &&
              nearv(chain.landings[0].rect.max, v2(344.0f, -128.0f)),
          "chain generates the minimal enclosing landing");

    Rect l_rects[2] = {
        { { 312.0f, -128.0f }, { 328.0f, -92.0f } },
        { { 328.0f, -136.0f }, { 344.0f, -92.0f } },
    };
    StairClimbDir l_dirs[2] = { STAIR_CLIMB_NORTH, STAIR_CLIMB_EAST };
    Stairwell l_chain;
    check(stairwell_build_chain(l_rects, l_dirs, chain_steps, 2, 0, 1,
                                STAIR_FADE_SMOOTH, 0.0f, 0.68f, &l_chain),
          "builds a two-flight L chain");
    check(level_stairwell_valid(&l_chain), "L chain validates");

    Rect three_rects[3] = {
        { { 0.0f, 0.0f }, { 16.0f, 32.0f } },
        { { 16.0f, 0.0f }, { 32.0f, 32.0f } },
        { { 32.0f, 0.0f }, { 48.0f, 32.0f } },
    };
    StairClimbDir three_dirs[3] = { STAIR_CLIMB_NORTH, STAIR_CLIMB_SOUTH,
                                   STAIR_CLIMB_NORTH };
    int three_steps[3] = { 8, 8, 8 };
    Stairwell three;
    check(stairwell_build_chain(three_rects, three_dirs, three_steps, 3, 0, 1,
                                STAIR_FADE_SMOOTH, 0.0f, 0.68f, &three),
          "builds a three-flight chain");
    check(three.landing_count == 2 && nearf(three.landings[0].z, 1.0f / 3.0f) &&
              nearf(three.landings[1].z, 2.0f / 3.0f),
          "three-flight chain splits elevation evenly");

    /* Flip and mirror keep a valid climbing record. */
    Stairwell flipped = chain;
    stairwell_flip_direction(&flipped);
    check(level_stairwell_valid(&flipped), "flipped stairwell validates");
    check(nearf(flipped.flights[0].z_low, 0.0f) &&
              nearf(flipped.flights[0].z_high, 0.5f) &&
              nearf(flipped.flights[1].z_high, 1.0f),
          "flipped stairwell still ascends from low to high");
    check(flipped.flights[0].dir == STAIR_CLIMB_NORTH,
          "flip reverses the climb directions");
    Stairwell mirrored = l_chain;
    stairwell_mirror_turn(&mirrored);
    check(level_stairwell_valid(&mirrored), "mirrored stairwell validates");
    check(nearv(mirrored.flights[0].rect.min, v2(328.0f, -128.0f)),
          "mirror moves the low flight to the other side");
    check(mirrored.flights[1].dir == STAIR_CLIMB_WEST,
          "mirror flips the cross-axis flight direction");

    /* L-turn geometry must keep both flights at the requested width, even
       on a non-square box, and the three parts may only share edges. */
    for (int dir = 0; dir < 4; dir++) {
        for (int right = 0; right <= 1; right++) {
            Stairwell l;
            check(stairwell_build_preset(
                      STAIRWELL_L_TURN, square, (StairClimbDir)dir, right != 0,
                      0, 1, 13, 16.0f, STAIR_FADE_SMOOTH, 0.0f, 0.68f, &l),
                  "non-square L-turn builds for every direction and side");
            if (l.flight_count != 2 || l.landing_count != 1) continue;
            bool horizontal = stairwell_flight_is_horizontal(
                l.flights[0].dir);
            float cross =
                horizontal
                    ? l.flights[0].rect.max.y - l.flights[0].rect.min.y
                    : l.flights[0].rect.max.x - l.flights[0].rect.min.x;
            check(nearf(cross, 16.0f),
                  "L-turn low flight keeps its requested width");
            check(rect_overlap_area(l.flights[0].rect, l.landings[0].rect) ==
                          0.0f &&
                      rect_overlap_area(l.flights[1].rect, l.landings[0].rect) ==
                          0.0f &&
                      rect_overlap_area(l.flights[0].rect, l.flights[1].rect) ==
                          0.0f,
                  "L-turn flights and landing do not overlap");
            check(rect_overlaps(l.flights[0].rect, l.landings[0].rect) &&
                      rect_overlaps(l.flights[1].rect, l.landings[0].rect),
                  "L-turn landing touches both flights");
        }
    }
    Rect tiny = { { 0.0f, 0.0f }, { 12.0f, 12.0f } };
    Stairwell tiny_l;
    check(!stairwell_build_preset(STAIRWELL_L_TURN, tiny, STAIR_CLIMB_NORTH,
                                  true, 0, 1, 13, 16.0f,
                                  STAIR_FADE_SMOOTH, 0.0f, 0.68f, &tiny_l),
          "L-turn rejects a box without a legal corner width");

    /* Point queries return exact elevations along the run. */
    Vec3 p;
    float s = 0.0f;
    int kind = -1, idx = -1;
    check(stairwell_query_point(&sw, v2(110.0f, 160.0f), 0.0f, 0.55f, &p, &s,
                                &kind, &idx) &&
              nearf(p.z, 0.0f),
          "query at the low edge returns 1F");
    check(stairwell_query_point(&sw, v2(110.0f, 145.0f), 0.25f, 0.55f, &p, &s,
                                &kind, &idx) &&
              nearf(p.z, 0.25f),
          "query a quarter up returns z=0.25");
    check(stairwell_query_point(&sw, v2(110.0f, 130.0f), 0.5f, 0.55f, &p, &s,
                                &kind, &idx) &&
              nearf(p.z, 0.5f) && idx == 0 && kind == 0,
          "query mid-flight returns z=0.5");
    check(stairwell_query_point(&sw, v2(110.0f, 115.0f), 0.75f, 0.55f, &p, &s,
                                &kind, &idx) &&
              nearf(p.z, 0.75f),
          "query three quarters up returns z=0.75");
    check(stairwell_query_point(&sw, v2(110.0f, 100.0f), 1.0f, 0.55f, &p, &s,
                                &kind, &idx) &&
              nearf(p.z, 1.0f),
          "query at the high edge returns 2F");
    check(stairwell_query_point(&chain, v2(328.0f, -140.0f), 0.5f, 0.55f, &p,
                                &s, &kind, &idx) &&
              nearf(p.z, 0.5f) && kind == 1 && idx == 0,
          "query on the mid landing returns z=0.5");
    check(stairwell_query_point(&chain, v2(327.8f, -110.0f), 0.25f, 0.55f, &p,
                                &s, &kind, &idx) &&
              nearf(p.z, 0.25f) && kind == 0 && idx == 0 && s < 0.5f,
          "divider query stays on the lower flight at z=0.25");
    check(stairwell_query_point(&chain, v2(328.2f, -110.0f), 0.75f, 0.55f, &p,
                                &s, &kind, &idx) &&
              nearf(p.z, 0.75f) && kind == 0 && idx == 1 && s > 0.5f,
          "divider query stays on the upper flight at z=0.75");

    /* Two stacked stairwells share a footprint but separate by ref_z. */
    Level stacked;
    level_init(&stacked);
    Stairwell lower = chain;
    Stairwell upper;
    Rect upper_rects[2] = {
        { { 312.0f, -128.0f }, { 328.0f, -92.0f } },
        { { 328.0f, -128.0f }, { 344.0f, -92.0f } },
    };
    check(stairwell_build_chain(upper_rects, chain_dirs, chain_steps, 2, 1, 2,
                                STAIR_FADE_SMOOTH, 0.0f, 0.68f, &upper),
          "builds the upper stacked stairwell");
    check(level_add_stairwell(&stacked, &lower) == 0 &&
              level_add_stairwell(&stacked, &upper) == 1,
          "stacks two stairwells on the same footprint");
    check(stairwell_query_point(&stacked.stairwells[0], v2(328.0f, -140.0f),
                                0.5f, 0.55f, &p, &s, &kind, &idx) &&
              nearf(p.z, 0.5f),
          "stacked query at 1.5F picks the lower record");
    check(stairwell_query_point(&stacked.stairwells[1], v2(328.0f, -140.0f),
                                1.5f, 0.55f, &p, &s, &kind, &idx) &&
              nearf(p.z, 1.5f),
          "stacked query at 2.5F picks the upper record");

    /* 3D sampling follows the centerline and carries continuous z. */
    Vec3 pts[STAIRWELL_CENTERLINE_MAX];
    int n = stairwell_sample_range_3d(&sw, 0.0f, 1.0f, pts,
                                      STAIRWELL_CENTERLINE_MAX);
    check(n >= 2, "full upward sample emits points");
    bool monotonic = true;
    for (int i = 1; i < n; i++) {
        if (pts[i].z < pts[i - 1].z - 1e-4f) monotonic = false;
    }
    check(monotonic && nearf(pts[0].z, 0.0f) && nearf(pts[n - 1].z, 1.0f),
          "full upward sample rises monotonically from 0 to 1");
    Vec3 down[STAIRWELL_CENTERLINE_MAX];
    int dn = stairwell_sample_range_3d(&sw, 1.0f, 0.0f, down,
                                       STAIRWELL_CENTERLINE_MAX);
    bool descending = dn >= 2;
    for (int i = 1; i < dn; i++) {
        if (down[i].z > down[i - 1].z + 1e-4f) descending = false;
    }
    check(descending && nearf(down[0].z, 1.0f) &&
              nearf(down[dn - 1].z, 0.0f),
          "full downward sample runs from 1 to 0 in order");
    Vec3 sub[STAIRWELL_CENTERLINE_MAX];
    int sn = stairwell_sample_range_3d(&sw, 0.25f, 0.75f, sub,
                                       STAIRWELL_CENTERLINE_MAX);
    check(sn >= 2 && nearf(sub[0].z, 0.25f) && nearf(sub[sn - 1].z, 0.75f),
          "mid-stair sub-range samples 0.25 to 0.75");
    Vec3 loop[STAIRWELL_CENTERLINE_MAX];
    int ln = stairwell_sample_range_3d(&chain, 0.0f, 1.0f, loop,
                                       STAIRWELL_CENTERLINE_MAX);
    bool chain_monotonic = true;
    for (int i = 1; i < ln; i++) {
        if (loop[i].z < loop[i - 1].z - 1e-4f) chain_monotonic = false;
    }
    check(chain_monotonic && nearf(loop[ln - 1].z, 1.0f),
          "two-flight chain sample rises to 2F without dropping");

    /* Malformed stairwell records are rejected at load time. */
    LevelError bad_err;
    Level bad_level;
    const char* bad_path = "/tmp/ink_test_stairwell_bad.lvl";
    check(write_text_file(
              bad_path,
              "ink-level 3\n"
              "stairwell 0 1 0 3 0.000 0.680 1 0 0 8 8 0 8 0 1\n") &&
              !level_load(&bad_level, bad_path, &bad_err),
          "stairwell requires ink-level 4");
    check(write_text_file(
              bad_path,
              "ink-level 4\n"
              "stairwell 0 1 0 3 0.000 0.680 1 "
              "0 0 8 8 0 8 0\n") &&
              !level_load(&bad_level, bad_path, &bad_err),
          "truncated stairwell flight tokens are rejected");
    check(write_text_file(
              bad_path,
              "ink-level 4\n"
              "stairwell 0 1 2 3 0.000 0.680 2 "
              "312 -128 328 -92 0 13 0 0.5 "
              "328 -128 344 -92 2 13 0.5 1\n") &&
              !level_load(&bad_level, bad_path, &bad_err),
          "truncated stairwell landing tokens are rejected");
    check(write_text_file(bad_path,
                          "ink-level 4\n"
                          "stairwell 0 1 0 3 0.000 0.680 9\n") &&
              !level_load(&bad_level, bad_path, &bad_err),
          "out-of-range stairwell flight_count is rejected");
    remove(bad_path);

    /* CRUD and round-trip in ink-level 4. */
    Stairwell edited = sw;
    edited.min_alpha = 0.2f;
    check(level_set_stairwell(&level, 0, &edited), "sets a stairwell");
    check(level_move_stairwell(&level, 0, v2(4.0f, -2.0f)),
          "moves the whole stairwell");
    check(nearv(level.stairwells[0].flights[0].rect.min,
                v2(104.0f, 98.0f)),
          "stairwell move shifts every rect");
    check(level_add_stairwell(&level, &chain) == 1, "adds a second stairwell");
    level.player_present = true;
    level.player_pos = v2(328.0f, -140.0f);
    level.player_heading = 0.0f;
    level.player_z = 0.5f;
    level.player_z_set = true;

    const char* tmp = "/tmp/ink_test_stairwell.lvl";
    LevelError err;
    check(level_save(&level, tmp, &err), "saves a level with stairwells");
    Level loaded;
    check(level_load(&loaded, tmp, &err), "loads a level with stairwells");
    check(loaded.stairwell_count == 2, "reloaded stairwell count matches");
    if (loaded.stairwell_count == 2) {
        check(loaded.stairwells[1].flight_count == 2 &&
                  loaded.stairwells[1].landing_count == 1,
              "reloaded chain keeps its flights and landing");
        check(nearf(loaded.stairwells[1].landings[0].z, 0.5f),
              "reloaded landing elevation matches");
    }
    check(loaded.player_present && loaded.player_z_set &&
              nearf(loaded.player_z, 0.5f),
          "reloaded player keeps its mid-stair elevation");
    remove(tmp);

    check(level_delete_stairwell(&level, 0) && level.stairwell_count == 1,
          "deletes a stairwell");
    check(!level_delete_stairwell(&level, 9), "rejects a bad stairwell index");
}

/* Shipped three-floor RE2 library stairwell network: one procedural stairwell
   on 1F (1F<->2F) and one on 2F (2F<->3F). */
static int label_cell(const NavGrid* nav, const Level* level,
                      const char* text) {
    for (int i = 0; i < level->label_count; i++) {
        if (strcmp(level->labels[i].text, text) != 0) continue;
        int c = nav_cell_at_world(nav, level->labels[i].pos);
        return nav_cell_is_open(nav, c) ? c : -1;
    }
    return -1;
}

static int uf_find(int* parent, int x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static void uf_join(int* parent, int a, int b) {
    a = uf_find(parent, a);
    b = uf_find(parent, b);
    if (a != b) parent[b] = a;
}

static void test_stairwell_network(void) {
    Level floors[3];
    check(load_floor("levels/re2-library-1f.lvl", &floors[0]),
          "loads the 1F document");
    check(load_floor("levels/re2-library-2f.lvl", &floors[1]),
          "loads the 2F document");
    check(load_floor("levels/re2-library.lvl", &floors[2]),
          "loads the 3F document");
    check(floors[0].stairs_count == 0 && floors[1].stairs_count == 0 &&
              floors[2].stairs_count == 0,
          "all legacy 2D stairs are upgraded to 3D stairwells");
    check(floors[0].stairwell_count >= 6 && floors[1].stairwell_count >= 4 &&
              floors[2].stairwell_count == 0,
          "the 1F/2F documents hold the full 10-stairwell network");

    NavGrid navs[3];
    for (int i = 0; i < 3; i++) {
        check(nav_build(&navs[i], &floors[i], NAV_CELL_SIZE, 3.2f),
              "floor nav grid builds");
        int comps = 0;
        uint16_t seen[4096] = { 0 };
        for (int k = 0; k < navs[i].cols * navs[i].rows; k++) {
            uint16_t c = navs[i].open[k] ? navs[i].component[k] : 0;
            if (c && c < 4096 && !seen[c]) {
                seen[c] = 1;
                comps++;
            }
        }
        check(comps == 1, "floor has exactly one walkable component");
    }

    /* Every stairwell mouth is strictly on an open cell on both floors. */
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < floors[f].stairwell_count; i++) {
            const Stairwell* sw = &floors[f].stairwells[i];
            Vec3 lo = stairwell_mouth_point(sw, false, 4.0f);
            Vec3 hi = stairwell_mouth_point(sw, true, 4.0f);
            int lc = nav_cell_at_world(&navs[sw->low_floor], v3_xy(lo));
            int hc = nav_cell_at_world(&navs[sw->high_floor], v3_xy(hi));
            check(lc >= 0 && nav_cell_is_open(&navs[sw->low_floor], lc),
                  "stairwell low mouth is an open cell");
            check(hc >= 0 && nav_cell_is_open(&navs[sw->high_floor], hc),
                  "stairwell high mouth is an open cell");
        }
    }

    /* Multi-floor BFS via union-find over all floor components. */
    int parent[3 * 4096];
    for (int i = 0; i < 3 * 4096; i++) parent[i] = i;
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < floors[f].stairwell_count; i++) {
            const Stairwell* sw = &floors[f].stairwells[i];
            int lc = nav_cell_at_world(
                &navs[sw->low_floor],
                v3_xy(stairwell_mouth_point(sw, false, 4.0f)));
            int hc = nav_cell_at_world(
                &navs[sw->high_floor],
                v3_xy(stairwell_mouth_point(sw, true, 4.0f)));
            if (lc < 0 || hc < 0) continue;
            uint16_t cl = nav_cell_component(&navs[sw->low_floor], lc);
            uint16_t ch = nav_cell_component(&navs[sw->high_floor], hc);
            if (cl && ch) {
                uf_join(parent, sw->low_floor * 4096 + cl,
                        sw->high_floor * 4096 + ch);
            }
        }
    }
    int main_cell = label_cell(&navs[0], &floors[0], "Main Hall");
    check(main_cell >= 0, "1F Main Hall has a walkable label cell");
    int root = uf_find(parent, 0 * 4096 +
                                 nav_cell_component(&navs[0], main_cell));
    check(root > 0, "Main Hall component starts the global graph");
    for (int f = 0; f < 3; f++) {
        for (int i = 0; i < floors[f].label_count; i++) {
            int c = label_cell(&navs[f], &floors[f], floors[f].labels[i].text);
            if (c < 0) continue;
            int cr = uf_find(parent, f * 4096 +
                                         nav_cell_component(&navs[f], c));
            check(cr == root, "every labeled room is globally reachable");
        }
    }
}

int main(void) {
    test_geometry();
    test_view3d();
    test_polygon();
    test_walls();
    test_doors();
    test_labels();
    test_stairs();
    test_teleports();
    test_stair_flights();
    test_stair_flight_edit();
    test_stairwells();
    test_stairs_flip();
    test_onion_skins();
    test_hybrid_room_navigation();
    test_path_clearance_and_door_center();
    test_line_loop_navigation();
    test_rect_union();
    test_rect_union_save_load();
    test_save_load();
    test_stair_migration();
    test_bounds();
    test_history();
    test_shape_lifecycle();
    test_delete_shape();
    test_shape_reshape();
    test_slide_edges_multi();
    test_move_walls();
    test_shape_at();
    test_cut_wall_span();
    test_cut_two_walls();
    test_move_vertex();
    test_delete_edge_reopens_shape();
    test_save_load_shapes();
    test_nav_grid();
    test_nav_solid_wall();
    test_nav_door_both_directions();
    test_nav_nearest_open_cell_wall_aware();
    test_nav_components_and_unreachable();
    test_nav_stair_no_diagonal_shortcut();
    test_nav_dda_matches_clearance();
    test_player();
    test_floors();
    test_stairwell_network();

    if (failures == 0) {
        printf("ALL CORE TESTS PASSED\n");
        return 0;
    }
    printf("%d CORE CHECK(S) FAILED\n", failures);
    return 1;
}
