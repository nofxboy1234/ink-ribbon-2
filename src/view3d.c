#include "view3d.h"

#include <math.h>
#include <string.h>

static float clamp_fov(float fov) {
    if (!isfinite(fov) || fov < 0.15f) return VIEW3D_DEFAULT_FOV;
    if (fov > 2.4f) return 2.4f;
    return fov;
}

void view3d_init(Camera3D* cam) {
    if (!cam) return;
    memset(cam, 0, sizeof *cam);
    cam->yaw = VIEW3D_DEFAULT_YAW;
    cam->pitch = VIEW3D_DEFAULT_PITCH;
    cam->distance = 600.0f;
    cam->fov_y = VIEW3D_DEFAULT_FOV;
    cam->floor_spacing = VIEW3D_SPACING_DEFAULT;
    cam->initialized = false;
}

void view3d_reset_angles(Camera3D* cam) {
    if (!cam) return;
    cam->yaw = VIEW3D_DEFAULT_YAW;
    cam->pitch = VIEW3D_DEFAULT_PITCH;
}

void view3d_fit_bounds(Camera3D* cam, Rect bounds_xy, float z_min, float z_max,
                       float canvas_w, float canvas_h) {
    if (!cam) return;
    float spacing = cam->floor_spacing;
    if (!(spacing > 1.0f)) spacing = VIEW3D_SPACING_DEFAULT;
    float cx = 0.5f * (bounds_xy.min.x + bounds_xy.max.x);
    float cy = 0.5f * (bounds_xy.min.y + bounds_xy.max.y);
    float zc = 0.5f * (z_min + z_max);
    float hx = 0.5f * (bounds_xy.max.x - bounds_xy.min.x);
    float hy = 0.5f * (bounds_xy.max.y - bounds_xy.min.y);
    float hz = 0.5f * (z_max - z_min) * spacing;
    float radius = sqrtf(hx * hx + hy * hy + hz * hz);
    if (radius < 8.0f) radius = 8.0f;
    float fov = clamp_fov(cam->fov_y);
    float distance = radius / sinf(fov * 0.5f) * 1.15f;
    /* A narrow canvas needs a little more distance so the sphere fits both
       axes. */
    if (canvas_w > 1.0f && canvas_h > 1.0f) {
        float aspect = canvas_w / canvas_h;
        float pad = aspect < 1.0f ? 1.0f / aspect : 1.0f;
        distance *= 1.0f + (pad - 1.0f) * 0.25f;
    }
    cam->distance = clampf(distance, VIEW3D_DIST_MIN, VIEW3D_DIST_MAX);
    cam->target = v3(cx, cy, zc);
    cam->initialized = true;
}

void view3d_basis(const Camera3D* cam, Rect canvas, View3DBasis* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!cam) return;
    float spacing = cam->floor_spacing > 1.0f ? cam->floor_spacing
                                              : VIEW3D_SPACING_DEFAULT;
    float fov = clamp_fov(cam->fov_y);
    out->floor_spacing = spacing;
    out->near_z = VIEW3D_NEAR_Z;
    out->cx = 0.5f * (canvas.min.x + canvas.max.x);
    out->cy = 0.5f * (canvas.min.y + canvas.max.y);
    float h = canvas.max.y - canvas.min.y;
    if (h < 8.0f) h = 8.0f;
    out->focal = (h * 0.5f) / tanf(fov * 0.5f);

    float cp = cosf(cam->pitch);
    float sp = sinf(cam->pitch);
    float cy = cosf(cam->yaw);
    float sy = sinf(cam->yaw);
    Vec3 target_w = v3(cam->target.x, cam->target.y,
                       cam->target.z * spacing);
    out->eye = v3(target_w.x + cam->distance * cp * sy,
                  target_w.y + cam->distance * cp * cy,
                  target_w.z + cam->distance * sp);
    out->forward = v3(-cp * sy, -cp * cy, -sp);
    out->right = v3(cy, -sy, 0.0f);
    out->up = v3(-sp * sy, -sp * cy, cp);
}

void view3d_perspective_mvp(const Camera3D* cam, Rect canvas, float near_z,
                            float far_z, Mat4* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    View3DBasis b;
    view3d_basis(cam, canvas, &b);
    float w = canvas.max.x - canvas.min.x;
    float h = canvas.max.y - canvas.min.y;
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;
    if (near_z < 0.001f) near_z = 0.001f;
    if (far_z <= near_z + 0.001f) far_z = near_z + 0.001f;
    float sx = (2.0f * b.focal) / w;
    float sy = (2.0f * b.focal) / h;
    float A = (far_z + near_z) / (far_z - near_z);
    float B = -(2.0f * far_z * near_z) / (far_z - near_z);
    Vec3 f = b.forward;
    Vec3 r = b.right;
    Vec3 u = b.up;
    out->m[0] = r.x * sx;
    out->m[1] = u.x * sy;
    out->m[2] = A * f.x;
    out->m[3] = f.x;
    out->m[4] = r.y * sx;
    out->m[5] = u.y * sy;
    out->m[6] = A * f.y;
    out->m[7] = f.y;
    out->m[8] = r.z * sx;
    out->m[9] = u.z * sy;
    out->m[10] = A * f.z;
    out->m[11] = f.z;
    out->m[12] = -v2_dot(v2(r.x, r.y), v2(b.eye.x, b.eye.y)) -
                 r.z * b.eye.z;
    out->m[12] *= sx;
    out->m[13] = (-(u.x * b.eye.x + u.y * b.eye.y + u.z * b.eye.z)) * sy;
    float fe = f.x * b.eye.x + f.y * b.eye.y + f.z * b.eye.z;
    out->m[14] = -A * fe + B;
    out->m[15] = -fe;
}

void view3d_ortho_2d_mvp(Vec2 cam_center, float cam_zoom, Rect canvas,
                         float z_min_world, float z_max_world, Mat4* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    float w = canvas.max.x - canvas.min.x;
    float h = canvas.max.y - canvas.min.y;
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;
    if (cam_zoom < 0.0001f) cam_zoom = 0.0001f;
    float half_w = (w * 0.5f) / cam_zoom;
    float half_h = (h * 0.5f) / cam_zoom;
    float range = z_max_world - z_min_world;
    if (range < 0.0001f) range = 0.0001f;
    out->m[0] = 1.0f / half_w;
    out->m[5] = -1.0f / half_h;
    out->m[10] = -2.0f / range;
    out->m[12] = -cam_center.x / half_w;
    out->m[13] = cam_center.y / half_h;
    out->m[14] = 1.0f + 2.0f * z_min_world / range;
    out->m[15] = 1.0f;
}

bool view3d_mvp_project(const Mat4* mvp, Vec3 p_world, Rect canvas,
                        Vec2* out_screen, float* out_ndc_z) {
    if (!mvp || !out_screen) return false;
    const float* m = mvp->m;
    float x = m[0] * p_world.x + m[4] * p_world.y + m[8] * p_world.z + m[12];
    float y = m[1] * p_world.x + m[5] * p_world.y + m[9] * p_world.z + m[13];
    float z = m[2] * p_world.x + m[6] * p_world.y + m[10] * p_world.z + m[14];
    float w = m[3] * p_world.x + m[7] * p_world.y + m[11] * p_world.z + m[15];
    if (w <= 0.00001f) return false;
    x /= w;
    y /= w;
    z /= w;
    float cw = canvas.max.x - canvas.min.x;
    float ch = canvas.max.y - canvas.min.y;
    out_screen->x = canvas.min.x + (x * 0.5f + 0.5f) * cw;
    out_screen->y = canvas.min.y + (0.5f - y * 0.5f) * ch;
    if (out_ndc_z) *out_ndc_z = z;
    return true;
}

void view3d_orbit(Camera3D* cam, float dx_px, float dy_px) {
    if (!cam) return;
    cam->yaw -= dx_px * 0.007f;
    while (cam->yaw > 3.14159265f) cam->yaw -= 6.28318530f;
    while (cam->yaw < -3.14159265f) cam->yaw += 6.28318530f;
    cam->pitch = clampf(cam->pitch + dy_px * 0.007f, VIEW3D_PITCH_MIN,
                        VIEW3D_PITCH_MAX);
}

void view3d_pan(Camera3D* cam, const View3DBasis* basis, float dx_px,
                float dy_px) {
    if (!cam || !basis || basis->focal <= 1e-3f) return;
    Vec2 right = v2(basis->right.x, basis->right.y);
    float rl = v2_len(right);
    if (rl < 1e-4f) return;
    right = v2_scale(right, 1.0f / rl);
    Vec2 fwd = v2(basis->forward.x, basis->forward.y);
    float fl = v2_len(fwd);
    if (fl < 1e-4f) return;
    fwd = v2_scale(fwd, 1.0f / fl);
    float cp = clampf(basis->up.z, 0.02f, 1.0f);
    float sp = sqrtf(fmaxf(0.0f, 1.0f - cp * cp));
    if (sp < 0.05f) sp = 0.05f;
    float scale = cam->distance / basis->focal;
    float a = -dx_px * scale;
    float b = dy_px * scale / sp;
    cam->target.x += right.x * a + fwd.x * b;
    cam->target.y += right.y * a + fwd.y * b;
}

void view3d_zoom(Camera3D* cam, float wheel_delta) {
    if (!cam) return;
    cam->distance = clampf(cam->distance * powf(0.88f, wheel_delta),
                           VIEW3D_DIST_MIN, VIEW3D_DIST_MAX);
}

Vec3 view3d_world_to_cam(const View3DBasis* b, Vec3 p_floor_z) {
    Vec3 p = v3(p_floor_z.x, p_floor_z.y, p_floor_z.z * b->floor_spacing);
    Vec3 d = v3(p.x - b->eye.x, p.y - b->eye.y, p.z - b->eye.z);
    return v3(v2_dot(v2(d.x, d.y), v2(b->right.x, b->right.y)) +
                  d.z * b->right.z,
              d.x * b->up.x + d.y * b->up.y + d.z * b->up.z,
              d.x * b->forward.x + d.y * b->forward.y + d.z * b->forward.z);
}

static bool project_cam(const View3DBasis* b, Vec3 cam, Vec2* out_screen,
                        float* out_depth) {
    if (cam.z < b->near_z - 1e-4f) return false;
    float inv = 1.0f / cam.z;
    out_screen->x = b->cx + cam.x * inv * b->focal;
    out_screen->y = b->cy - cam.y * inv * b->focal;
    if (out_depth) *out_depth = cam.z;
    return true;
}

bool view3d_project_point(const View3DBasis* b, Vec3 p_floor_z,
                          Vec2* out_screen, float* out_depth) {
    if (!b || !out_screen) return false;
    Vec3 cam = view3d_world_to_cam(b, p_floor_z);
    return project_cam(b, cam, out_screen, out_depth);
}

bool view3d_clip_segment(const View3DBasis* b, Vec3 a, Vec3 b_pt,
                         Vec2* out_a, Vec2* out_b, float* out_avg_depth) {
    if (!b || !out_a || !out_b) return false;
    Vec3 ca = view3d_world_to_cam(b, a);
    Vec3 cb = view3d_world_to_cam(b, b_pt);
    bool ina = ca.z >= b->near_z;
    bool inb = cb.z >= b->near_z;
    if (!ina && !inb) return false;
    if (!ina) {
        float dz = cb.z - ca.z;
        if (fabsf(dz) < 1e-6f) return false;
        float t = (b->near_z - ca.z) / dz;
        ca = v3_lerp(ca, cb, t);
        ca.z = b->near_z;
    } else if (!inb) {
        float dz = cb.z - ca.z;
        if (fabsf(dz) < 1e-6f) return false;
        float t = (b->near_z - ca.z) / dz;
        cb = v3_lerp(ca, cb, t);
        cb.z = b->near_z;
    }
    if (!project_cam(b, ca, out_a, NULL) || !project_cam(b, cb, out_b, NULL)) {
        return false;
    }
    if (out_avg_depth) *out_avg_depth = 0.5f * (ca.z + cb.z);
    return true;
}

int view3d_clip_poly(const View3DBasis* b, const Vec3* in_pts, int in_count,
                     Vec2* out_screen, int max_out, float* out_avg_depth) {
    if (!b || !in_pts || !out_screen || in_count <= 0 || max_out <= 0) return 0;
    if (in_count > VIEW3D_MAX_CLIP_VERTS) in_count = VIEW3D_MAX_CLIP_VERTS;
    Vec3 cam[VIEW3D_MAX_CLIP_VERTS];
    Vec3 clip[VIEW3D_MAX_CLIP_VERTS + 4];
    int n = 0;
    for (int i = 0; i < in_count; i++) {
        cam[i] = view3d_world_to_cam(b, in_pts[i]);
    }
    for (int i = 0; i < in_count; i++) {
        Vec3 a = cam[i];
        Vec3 c = cam[(i + 1) % in_count];
        bool ina = a.z >= b->near_z;
        bool inc = c.z >= b->near_z;
        if (ina) {
            if (n < (int)(sizeof clip / sizeof clip[0])) clip[n++] = a;
        }
        if (ina != inc) {
            float dz = c.z - a.z;
            if (fabsf(dz) < 1e-6f) continue;
            float t = (b->near_z - a.z) / dz;
            if (n < (int)(sizeof clip / sizeof clip[0])) {
                clip[n] = v3_lerp(a, c, t);
                clip[n].z = b->near_z;
                n++;
            }
        }
    }
    if (n < 3) return 0;
    float depth_sum = 0.0f;
    int out = 0;
    for (int i = 0; i < n && out < max_out; i++) {
        if (!project_cam(b, clip[i], &out_screen[out], NULL)) continue;
        depth_sum += clip[i].z;
        out++;
    }
    if (out < 3) return 0;
    if (out_avg_depth) *out_avg_depth = depth_sum / (float)out;
    return out;
}

void view3d_screen_ray(const View3DBasis* b, Vec2 screen,
                       Vec3* out_origin_world, Vec3* out_dir_world) {
    if (!b) return;
    if (out_origin_world) *out_origin_world = b->eye;
    float x = (screen.x - b->cx) / b->focal;
    float y = -(screen.y - b->cy) / b->focal;
    Vec3 dir = v3(b->forward.x + b->right.x * x + b->up.x * y,
                  b->forward.y + b->right.y * x + b->up.y * y,
                  b->forward.z + b->right.z * x + b->up.z * y);
    float len = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (len < 1e-5f) {
        dir = b->forward;
        len = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    }
    if (len > 1e-5f) {
        dir.x /= len;
        dir.y /= len;
        dir.z /= len;
    }
    if (out_dir_world) *out_dir_world = dir;
}

bool view3d_ray_plane_z(Vec3 ray_origin, Vec3 ray_dir, float plane_z_world,
                        float near_t, Vec2* out_xy, float* out_t) {
    if (fabsf(ray_dir.z) < 1e-6f) return false;
    float t = (plane_z_world - ray_origin.z) / ray_dir.z;
    if (!isfinite(t) || t <= near_t) return false;
    if (out_xy) {
        out_xy->x = ray_origin.x + ray_dir.x * t;
        out_xy->y = ray_origin.y + ray_dir.y * t;
    }
    if (out_t) *out_t = t;
    return true;
}

bool view3d_ray_sloped_rect(Vec3 ray_origin, Vec3 ray_dir, Rect rect,
                            Vec2 climb_dir, float zw_low, float zw_high,
                            float near_t, Vec2* out_xy, float* out_zw,
                            float* out_t) {
    float kx = 0.0f;
    float ky = 0.0f;
    float k0 = 0.0f;
    if (fabsf(climb_dir.x) > 0.5f) {
        float run = rect.max.x - rect.min.x;
        if (run <= 1e-5f) return false;
        kx = (zw_high - zw_low) * climb_dir.x / run;
        float x_low = climb_dir.x > 0.0f ? rect.min.x : rect.max.x;
        k0 = zw_low - kx * x_low;
    } else if (fabsf(climb_dir.y) > 0.5f) {
        float run = rect.max.y - rect.min.y;
        if (run <= 1e-5f) return false;
        ky = (zw_high - zw_low) * climb_dir.y / run;
        float y_low = climb_dir.y > 0.0f ? rect.min.y : rect.max.y;
        k0 = zw_low - ky * y_low;
    } else {
        return false;
    }
    float denom = ray_dir.z - kx * ray_dir.x - ky * ray_dir.y;
    if (fabsf(denom) < 1e-6f) return false;
    float t = (kx * ray_origin.x + ky * ray_origin.y + k0 - ray_origin.z) /
              denom;
    if (!isfinite(t) || t <= near_t) return false;
    Vec2 hit = v2(ray_origin.x + ray_dir.x * t,
                  ray_origin.y + ray_dir.y * t);
    Rect padded = rect;
    padded.min.x -= 0.5f;
    padded.min.y -= 0.5f;
    padded.max.x += 0.5f;
    padded.max.y += 0.5f;
    if (!rect_contains(padded, hit)) return false;
    float zw = ray_origin.z + ray_dir.z * t;
    zw = clampf(zw, fminf(zw_low, zw_high), fmaxf(zw_low, zw_high));
    if (out_xy) *out_xy = hit;
    if (out_zw) *out_zw = zw;
    if (out_t) *out_t = t;
    return true;
}
