#ifndef VIEW3D_H
#define VIEW3D_H

#include "geom.h"

#define VIEW3D_NEAR_Z 2.0f
#define VIEW3D_DIST_MIN 35.0f
#define VIEW3D_DIST_MAX 2400.0f
#define VIEW3D_PITCH_MIN 0.12f
#define VIEW3D_PITCH_MAX 1.50f
#define VIEW3D_SPACING_MIN 24.0f
#define VIEW3D_SPACING_MAX 160.0f
#define VIEW3D_SPACING_DEFAULT 64.0f
#define VIEW3D_DEFAULT_YAW -0.60f
#define VIEW3D_DEFAULT_PITCH 0.58f
#define VIEW3D_DEFAULT_FOV 0.68f
#define VIEW3D_MAX_CLIP_VERTS 128

/* Floor-space camera. target.x / target.y are world units, target.z is a
   floor elevation (1F = 0, 2F = 1, ...). Rendering multiplies z by
   floor_spacing. */
typedef struct {
    Vec3 target;
    float yaw;
    float pitch;
    float distance;
    float fov_y;
    float floor_spacing;
    bool initialized;
} Camera3D;

typedef struct {
    float m[16]; /* column-major */
} Mat4;

typedef struct {
    Vec3 eye;
    Vec3 right;
    Vec3 up;
    Vec3 forward;
    float focal;
    float cx;
    float cy;
    float near_z;
    float floor_spacing;
} View3DBasis;

void view3d_init(Camera3D* cam);
void view3d_reset_angles(Camera3D* cam);
void view3d_fit_bounds(Camera3D* cam, Rect bounds_xy, float z_min, float z_max,
                       float canvas_w, float canvas_h);
void view3d_basis(const Camera3D* cam, Rect canvas, View3DBasis* out);
void view3d_perspective_mvp(const Camera3D* cam, Rect canvas, float near_z,
                            float far_z, Mat4* out);
void view3d_ortho_2d_mvp(Vec2 cam_center, float cam_zoom, Rect canvas,
                         float z_min_world, float z_max_world, Mat4* out);
bool view3d_mvp_project(const Mat4* mvp, Vec3 p_world, Rect canvas,
                        Vec2* out_screen, float* out_ndc_z);
void view3d_orbit(Camera3D* cam, float dx_px, float dy_px);
void view3d_pan(Camera3D* cam, const View3DBasis* basis, float dx_px,
                float dy_px);
void view3d_zoom(Camera3D* cam, float wheel_delta);

/* All z values in this API are floor elevations, not world heights. */
Vec3 view3d_world_to_cam(const View3DBasis* b, Vec3 p_floor_z);
bool view3d_project_point(const View3DBasis* b, Vec3 p_floor_z,
                          Vec2* out_screen, float* out_depth);
bool view3d_clip_segment(const View3DBasis* b, Vec3 a, Vec3 b_pt,
                         Vec2* out_a, Vec2* out_b, float* out_avg_depth);
int view3d_clip_poly(const View3DBasis* b, const Vec3* in_pts, int in_count,
                     Vec2* out_screen, int max_out, float* out_avg_depth);
void view3d_screen_ray(const View3DBasis* b, Vec2 screen,
                       Vec3* out_origin_world, Vec3* out_dir_world);
bool view3d_ray_plane_z(Vec3 ray_origin, Vec3 ray_dir, float plane_z_world,
                        float near_t, Vec2* out_xy, float* out_t);
bool view3d_ray_sloped_rect(Vec3 ray_origin, Vec3 ray_dir, Rect rect,
                            Vec2 climb_dir, float zw_low, float zw_high,
                            float near_t, Vec2* out_xy, float* out_zw,
                            float* out_t);

#endif
