#ifndef MAP_RENDER_H
#include <stdint.h>
#define MAP_RENDER_H

#include "geom.h"
#include "level.h"

void map_render_begin(Rect canvas, float dpi_scale);
void map_render_background(int floor, const uint8_t* visible, int cols,
                           int rows, Vec2 origin, float cell,
                           Vec2 cam_center, float zoom, bool play,
                           bool preview_hidden, bool show_grid);
void map_render_tri(float x0, float y0, unsigned c0, float x1, float y1,
                    unsigned c1, float x2, float y2, unsigned c2);
void map_render_quad(float x0, float y0, float x1, float y1,
                     unsigned c00, unsigned c10, unsigned c11, unsigned c01);
void map_render_line(float x0, float y0, float x1, float y1, float width,
                     unsigned color);
void map_render_line_plain(float x0, float y0, float x1, float y1,
                           float width, unsigned color);
void map_render_reference(int floor, const char* path, Vec2 origin,
                          float px_per_world);
void map_render_rooms(int floor, const Level* level, float alpha);
void map_render_player(float screen_x, float screen_y, float size,
                       float heading);
void map_render_finish(void);
void map_render_draw(void);
void map_render_shutdown(void);

#endif
