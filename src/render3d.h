#ifndef RENDER3D_H
#define RENDER3D_H

#include "geom.h"
#include "level.h"
#include "nav.h"
#include "view3d.h"

/* Hardware-accelerated 3D architectural renderer. The editor builds one scene
   per frame; the module owns the sokol_gfx shader, pipelines, vertex buffers
   and the depth-tested/alpha draw order. */
void render3d_begin(const Mat4* mvp, Rect canvas, float dpi_scale);
void render3d_end(void);
void render3d_draw(void);
void render3d_shutdown(void);

void render3d_add_floor(const Level* level, const NavGrid* nav, int floor,
                        float spacing, float wall_height_frac, float alpha,
                        bool active, const float* door_open);
void render3d_add_stairwells(const Level* level, float spacing, float alpha,
                             int floor_lo, int floor_hi,
                             unsigned hidden_mask);
void render3d_add_player(Vec2 pos, float heading, float player_z,
                         float spacing, float height_world);
void render3d_add_route(const Vec3* points, int count, float spacing,
                        unsigned rgb);

#endif
