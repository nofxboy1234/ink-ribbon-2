#include "map_render.h"

#include "sokol_app.h"
#include "sokol_gfx.h"

#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#define MAP_MAX_VERTS 524288
#define MAP_PI 3.14159265358979f

typedef struct {
    float x, y;
    uint32_t col;
} MapVert;

static struct {
    bool valid;
    sg_shader shader;
    sg_pipeline pip;
    sg_buffer vbuf;
    sg_buffer staging;
    int count;
    Rect canvas;
    float dpi;
} mr;
static MapVert map_verts[MAP_MAX_VERTS];


static const char* VS =
    "#version 410\n"
    "uniform vec4 u_canvas;\n"
    "in vec2 position;\n"
    "in vec4 color0;\n"
    "out vec4 v_color;\n"
    "void main(){\n"
    " vec2 p=(position-u_canvas.xy)/u_canvas.zw;\n"
    " gl_Position=vec4(p.x*2.0-1.0, 1.0-p.y*2.0, 0.0, 1.0);\n"
    " v_color=color0;\n}\n";
static const char* FS =
    "#version 410\n"
    "in vec4 v_color;\n"
    "out vec4 frag_color;\n"
    "void main(){ frag_color=v_color; }\n";

static void m_init(void) {
    if (mr.valid) return;
    memset(&mr, 0, sizeof mr);
    sg_shader_desc sd;
    memset(&sd, 0, sizeof sd);
    sd.vertex_func.source = VS;
    sd.vertex_func.entry = "main";
    sd.fragment_func.source = FS;
    sd.fragment_func.entry = "main";
    sd.attrs[0].glsl_name = "position";
    sd.attrs[1].glsl_name = "color0";
    sd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    sd.uniform_blocks[0].size = sizeof(float) * 4;
    sd.uniform_blocks[0].glsl_uniforms[0].glsl_name = "u_canvas";
    sd.uniform_blocks[0].glsl_uniforms[0].type = SG_UNIFORMTYPE_FLOAT4;
    sd.uniform_blocks[0].glsl_uniforms[0].array_count = 1;
    mr.shader = sg_make_shader(&sd);
    sg_pipeline_desc pd;
    memset(&pd, 0, sizeof pd);
    pd.shader = mr.shader;
    pd.layout.buffers[0].stride = sizeof(MapVert);
    pd.layout.attrs[0].offset = offsetof(MapVert, x);
    pd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT2;
    pd.layout.attrs[1].offset = offsetof(MapVert, col);
    pd.layout.attrs[1].format = SG_VERTEXFORMAT_UBYTE4N;
    pd.index_type = SG_INDEXTYPE_NONE;
    pd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    pd.cull_mode = SG_CULLMODE_NONE;
    pd.sample_count = sapp_sample_count();
    if (pd.sample_count < 1) pd.sample_count = 1;
    pd.colors[0].blend.enabled = true;
    pd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    pd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    pd.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    pd.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    mr.pip = sg_make_pipeline(&pd);
    sg_buffer_desc bd;
    memset(&bd, 0, sizeof bd);
    bd.size = (size_t)MAP_MAX_VERTS * sizeof(MapVert);
    bd.usage.vertex_buffer = true;
    bd.usage.copy_dst = true;
    mr.vbuf = sg_make_buffer(&bd);
    memset(&bd, 0, sizeof bd);
    bd.size = (size_t)MAP_MAX_VERTS * sizeof(MapVert);
    bd.usage.staging_buffer = true;
    bd.usage.write_transient = true;
    bd.usage.copy_src = true;
    mr.staging = sg_make_buffer(&bd);
    mr.valid = true;
}

void map_render_begin(Rect canvas, float dpi_scale) {
    m_init();
    mr.canvas = canvas;
    mr.dpi = dpi_scale > 0.01f ? dpi_scale : 1.0f;
    mr.count = 0;
}

static void push(float x, float y, unsigned c) {
    if (mr.count >= MAP_MAX_VERTS) return;
    map_verts[mr.count++] = (MapVert){ x, y, c };
}

void map_render_tri(float x0, float y0, unsigned c0, float x1, float y1,
                    unsigned c1, float x2, float y2, unsigned c2) {
    push(x0, y0, c0); push(x1, y1, c1); push(x2, y2, c2);
}

void map_render_quad(float x0, float y0, float x1, float y1, unsigned c00,
                     unsigned c10, unsigned c11, unsigned c01) {
    map_render_tri(x0, y0, c00, x1, y0, c10, x1, y1, c11);
    map_render_tri(x0, y0, c00, x1, y1, c11, x0, y1, c01);
}

static void line_quad(float x0, float y0, float x1, float y1, float width,
                      unsigned color) {
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.001f) return;
    float nx = -dy / len * width * 0.5f;
    float ny = dx / len * width * 0.5f;
    float ax = x0 + nx, ay = y0 + ny;
    float bx = x1 + nx, by = y1 + ny;
    float cx = x1 - nx, cy = y1 - ny;
    float ex = x0 - nx, ey = y0 - ny;
    map_render_tri(ax, ay, color, bx, by, color, cx, cy, color);
    map_render_tri(ax, ay, color, cx, cy, color, ex, ey, color);
}

void map_render_line_plain(float x0, float y0, float x1, float y1,
                           float width, unsigned color) {
    line_quad(x0, y0, x1, y1, width, color);
}

void map_render_line(float x0, float y0, float x1, float y1, float width,
                     unsigned color) {
    unsigned a = (color >> 24) & 0xffu;
    unsigned halo = (color & 0x00ffffffu) | ((a * 3u / 10u) << 24);
    line_quad(x0, y0, x1, y1, width + 2.0f, halo);
    line_quad(x0, y0, x1, y1, width, color);
}

void map_render_finish(void) {
    if (!mr.valid) return;
    if (mr.count <= 0) return;
    size_t bytes = (size_t)mr.count * sizeof(MapVert);
    sg_write_buffer_transient(&(sg_write_buffer_desc){
        .src = { .data = { .ptr = map_verts, .size = bytes } },
        .dst = { .buffer = mr.staging, .offset = 0 },
        .size = bytes,
    });
    sg_copy_buffer_to_buffer(&(sg_copy_buffer_to_buffer_desc){
        .src = { .buffer = mr.staging, .offset = 0 },
        .dst = { .buffer = mr.vbuf, .offset = 0 },
        .size = bytes,
    });
}

void map_render_draw(void) {
    if (!mr.valid || mr.count <= 0) return;
    float dpi = mr.dpi;
    sg_apply_viewportf(mr.canvas.min.x * dpi, mr.canvas.min.y * dpi,
                       (mr.canvas.max.x - mr.canvas.min.x) * dpi,
                       (mr.canvas.max.y - mr.canvas.min.y) * dpi, true);
    sg_apply_scissor_rectf(mr.canvas.min.x * dpi, mr.canvas.min.y * dpi,
                           (mr.canvas.max.x - mr.canvas.min.x) * dpi,
                           (mr.canvas.max.y - mr.canvas.min.y) * dpi, true);
    float cv[4] = { mr.canvas.min.x, mr.canvas.min.y,
                    fmaxf(mr.canvas.max.x - mr.canvas.min.x, 1.0f),
                    fmaxf(mr.canvas.max.y - mr.canvas.min.y, 1.0f) };
    sg_apply_pipeline(mr.pip);
    sg_apply_bindings(&(sg_bindings){ .vertex_buffers[0] = mr.vbuf });
    sg_apply_uniforms(0, &(sg_range){ cv, sizeof cv });
    sg_draw(0, mr.count, 1);
}

void map_render_shutdown(void) {
    if (!mr.valid) return;
    sg_destroy_buffer(mr.staging);
    sg_destroy_buffer(mr.vbuf);
    sg_destroy_pipeline(mr.pip);
    sg_destroy_shader(mr.shader);
    memset(&mr, 0, sizeof mr);
}
