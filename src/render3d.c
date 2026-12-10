#include "render3d.h"

#include "sokol_app.h"
#include "sokol_gfx.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#define R3D_MAX_VERTS 131072
#define R3D_DOOR_HEIGHT_FRAC 0.54f
#define R3D_WALL_THICKNESS 1.8f
#define R3D_SLAB_THICKNESS 1.6f
#define R3D_PI 3.14159265358979f

typedef struct {
    float x, y, z;
    float nx, ny, nz;
    uint32_t col;
} Vert3D;

typedef struct {
    Vert3D* verts;
    int count;
    int max;
} Mesh3D;

static struct {
    bool valid;
    sg_shader shader;
    sg_pipeline pip_opaque;
    sg_pipeline pip_alpha;
    sg_buffer vbuf_opaque;
    sg_buffer vbuf_alpha;
    sg_buffer staging_opaque;
    sg_buffer staging_alpha;
    Mat4 mvp;
    Rect canvas;
    float dpi;
    Mesh3D opaque;
    Mesh3D alpha;
} r3d;

static Vert3D r3d_opaque_verts[R3D_MAX_VERTS];
static Vert3D r3d_alpha_verts[R3D_MAX_VERTS];

static uint32_t r3d_col(unsigned rgb, float a) {
    unsigned r = (rgb >> 16) & 0xff;
    unsigned g = (rgb >> 8) & 0xff;
    unsigned b = rgb & 0xff;
    unsigned aa = (unsigned)(clampf(a, 0.0f, 1.0f) * 255.0f);
    return r | (g << 8) | (b << 16) | (aa << 24);
}

static const char* R3D_VS =
    "#version 410\n"
    "uniform mat4 u_mvp;\n"
    "in vec3 position;\n"
    "in vec3 normal;\n"
    "in vec4 color0;\n"
    "out vec3 v_normal;\n"
    "out vec4 v_color;\n"
    "void main() {\n"
    "  gl_Position = u_mvp * vec4(position, 1.0);\n"
    "  v_normal = normal;\n"
    "  v_color = color0;\n"
    "}\n";

static const char* R3D_FS =
    "#version 410\n"
    "in vec3 v_normal;\n"
    "in vec4 v_color;\n"
    "out vec4 frag_color;\n"
    "void main() {\n"
    "  vec3 n = normalize(v_normal);\n"
    "  vec3 key_dir = normalize(vec3(0.45, -0.55, 0.70));\n"
    "  vec3 fill_dir = normalize(vec3(-0.60, 0.40, 0.50));\n"
    "  float key_l = max(dot(n, key_dir), 0.0) * 0.52;\n"
    "  float fill_l = max(dot(n, fill_dir), 0.0) * 0.22;\n"
    "  float hemi = (n.z * 0.5 + 0.5) * 0.18 + 0.34;\n"
    "  float lit = clamp(hemi + key_l + fill_l, 0.25, 1.15);\n"
    "  frag_color = vec4(v_color.rgb * lit, v_color.a);\n"
    "}\n";

static void r3d_init(void) {
    if (r3d.valid) return;
    memset(&r3d, 0, sizeof r3d);
    sg_shader_desc sd;
    memset(&sd, 0, sizeof sd);
    sd.vertex_func.source = R3D_VS;
    sd.vertex_func.entry = "main";
    sd.fragment_func.source = R3D_FS;
    sd.fragment_func.entry = "main";
    sd.attrs[0].glsl_name = "position";
    sd.attrs[1].glsl_name = "normal";
    sd.attrs[2].glsl_name = "color0";
    sd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    sd.uniform_blocks[0].size = sizeof(Mat4);
    sd.uniform_blocks[0].glsl_uniforms[0].glsl_name = "u_mvp";
    sd.uniform_blocks[0].glsl_uniforms[0].type = SG_UNIFORMTYPE_MAT4;
    sd.uniform_blocks[0].glsl_uniforms[0].array_count = 1;
    sd.label = "r3d-shader";
    r3d.shader = sg_make_shader(&sd);

    sg_pipeline_desc pd;
    memset(&pd, 0, sizeof pd);
    pd.shader = r3d.shader;
    pd.layout.buffers[0].stride = sizeof(Vert3D);
    pd.layout.attrs[0].offset = offsetof(Vert3D, x);
    pd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    pd.layout.attrs[1].offset = offsetof(Vert3D, nx);
    pd.layout.attrs[1].format = SG_VERTEXFORMAT_FLOAT3;
    pd.layout.attrs[2].offset = offsetof(Vert3D, col);
    pd.layout.attrs[2].format = SG_VERTEXFORMAT_UBYTE4N;
    pd.index_type = SG_INDEXTYPE_NONE;
    pd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    pd.cull_mode = SG_CULLMODE_NONE;
    pd.sample_count = sapp_sample_count();
    if (pd.sample_count < 1) pd.sample_count = 1;
    pd.depth.compare = SG_COMPAREFUNC_LESS_EQUAL;
    pd.depth.write_enabled = true;
    pd.label = "r3d-opaque";
    r3d.pip_opaque = sg_make_pipeline(&pd);

    pd.depth.write_enabled = false;
    pd.colors[0].blend.enabled = true;
    pd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    pd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    pd.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    pd.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    pd.label = "r3d-alpha";
    r3d.pip_alpha = sg_make_pipeline(&pd);

    sg_buffer_desc bd;
    memset(&bd, 0, sizeof bd);
    bd.size = (size_t)R3D_MAX_VERTS * sizeof(Vert3D);
    bd.usage.vertex_buffer = true;
    bd.usage.copy_dst = true;
    bd.label = "r3d-vbuf-opaque";
    r3d.vbuf_opaque = sg_make_buffer(&bd);
    bd.label = "r3d-vbuf-alpha";
    r3d.vbuf_alpha = sg_make_buffer(&bd);
    memset(&bd, 0, sizeof bd);
    bd.size = (size_t)R3D_MAX_VERTS * sizeof(Vert3D);
    bd.usage.staging_buffer = true;
    bd.usage.write_transient = true;
    bd.usage.copy_src = true;
    bd.label = "r3d-staging-opaque";
    r3d.staging_opaque = sg_make_buffer(&bd);
    bd.label = "r3d-staging-alpha";
    r3d.staging_alpha = sg_make_buffer(&bd);

    r3d.opaque.verts = r3d_opaque_verts;
    r3d.opaque.max = R3D_MAX_VERTS;
    r3d.alpha.verts = r3d_alpha_verts;
    r3d.alpha.max = R3D_MAX_VERTS;
    r3d.valid = true;

}

void render3d_shutdown(void) {
    if (!r3d.valid) return;
    sg_destroy_buffer(r3d.staging_alpha);
    sg_destroy_buffer(r3d.staging_opaque);
    sg_destroy_buffer(r3d.vbuf_alpha);
    sg_destroy_buffer(r3d.vbuf_opaque);
    sg_destroy_pipeline(r3d.pip_alpha);
    sg_destroy_pipeline(r3d.pip_opaque);
    sg_destroy_shader(r3d.shader);
    memset(&r3d, 0, sizeof r3d);
}

void render3d_begin(const Mat4* mvp, Rect canvas, float dpi_scale) {
    r3d_init();
    if (!r3d.valid) return;
    if (mvp) r3d.mvp = *mvp;
    r3d.canvas = canvas;
    r3d.dpi = dpi_scale > 0.01f ? dpi_scale : 1.0f;
    r3d.opaque.count = 0;
    r3d.alpha.count = 0;
}

static void push_vert(Mesh3D* m, float x, float y, float z, float nx, float ny,
                      float nz, uint32_t col) {
    if (m->count >= m->max) return;
    Vert3D* v = &m->verts[m->count++];
    v->x = x;
    v->y = y;
    v->z = z;
    v->nx = nx;
    v->ny = ny;
    v->nz = nz;
    v->col = col;
}

static void tri(Mesh3D* m, Vec3 a, Vec3 b, Vec3 c, Vec3 n, uint32_t col) {
    push_vert(m, a.x, a.y, a.z, n.x, n.y, n.z, col);
    push_vert(m, b.x, b.y, b.z, n.x, n.y, n.z, col);
    push_vert(m, c.x, c.y, c.z, n.x, n.y, n.z, col);
}

static void quad(Mesh3D* m, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n,
                 uint32_t col) {
    tri(m, a, b, c, n, col);
    tri(m, a, c, d, n, col);
}

static void box(Mesh3D* m, Vec3 lo, Vec3 hi, uint32_t top, uint32_t side) {
    if (hi.x <= lo.x || hi.y <= lo.y || hi.z <= lo.z) return;
    Vec3 p000 = v3(lo.x, lo.y, lo.z), p100 = v3(hi.x, lo.y, lo.z);
    Vec3 p110 = v3(hi.x, hi.y, lo.z), p010 = v3(lo.x, hi.y, lo.z);
    Vec3 p001 = v3(lo.x, lo.y, hi.z), p101 = v3(hi.x, lo.y, hi.z);
    Vec3 p111 = v3(hi.x, hi.y, hi.z), p011 = v3(lo.x, hi.y, hi.z);
    quad(m, p001, p101, p111, p011, v3(0, 0, 1), top);
    quad(m, p000, p100, p101, p001, v3(0, -1, 0), side);
    quad(m, p000, p010, p011, p001, v3(-1, 0, 0), side);
    quad(m, p100, p110, p111, p101, v3(1, 0, 0), side);
    quad(m, p000, p100, p110, p010, v3(0, 0, -1), side);
    quad(m, p010, p110, p111, p011, v3(0, 1, 0), side);
}

static void rect_slab(Mesh3D* m, float x0, float y0, float x1, float y1,
                      float z_top, float thickness, uint32_t top,
                      uint32_t side) {
    box(m, v3(x0, y0, z_top - thickness), v3(x1, y1, z_top), top, side);
}

static Mesh3D* mesh_for(float alpha) {
    return alpha < 0.999f ? &r3d.alpha : &r3d.opaque;
}

static void add_floor_decks(Mesh3D* m, const NavGrid* nav, float z,
                            uint32_t top, uint32_t side) {
    if (!nav || !nav->built) return;
    static bool visited[NAV_MAX_CELLS];
    int total = nav->cols * nav->rows;
    if (total <= 0 || total > NAV_MAX_CELLS) return;
    memset(visited, 0, sizeof(bool) * (size_t)total);
    for (int cy = 0; cy < nav->rows; cy++) {
        for (int cx = 0; cx < nav->cols; cx++) {
            int idx = cy * nav->cols + cx;
            if (visited[idx] || !nav->open[idx]) continue;
            int x1 = cx;
            while (x1 + 1 < nav->cols &&
                   nav->open[cy * nav->cols + x1 + 1] &&
                   !visited[cy * nav->cols + x1 + 1]) {
                x1++;
            }
            int y1 = cy;
            bool grow = true;
            while (grow && y1 + 1 < nav->rows) {
                for (int x = cx; x <= x1; x++) {
                    int k = (y1 + 1) * nav->cols + x;
                    if (!nav->open[k] || visited[k]) {
                        grow = false;
                        break;
                    }
                }
                if (grow) y1++;
            }
            for (int y = cy; y <= y1; y++) {
                for (int x = cx; x <= x1; x++) {
                    visited[y * nav->cols + x] = true;
                }
            }
            float wx0 = nav->origin.x + (float)cx * nav->cell;
            float wy0 = nav->origin.y + (float)cy * nav->cell;
            float wx1 = nav->origin.x + (float)(x1 + 1) * nav->cell;
            float wy1 = nav->origin.y + (float)(y1 + 1) * nav->cell;
            rect_slab(m, wx0, wy0, wx1, wy1, z, R3D_SLAB_THICKNESS, top, side);
        }
    }
}

static void add_panel(Mesh3D* m, Vec2 a, Vec2 b, float z0, float z1,
                      float thickness, uint32_t top, uint32_t side) {
    Vec2 d = v2_sub(b, a);
    float len = v2_len(d);
    if (len < 0.01f) return;
    d = v2_scale(d, 1.0f / len);
    Vec2 n = v2(-d.y, d.x);
    Vec2 n2 = v2_scale(n, thickness * 0.5f);
    Vec3 a0 = v3(a.x - n2.x, a.y - n2.y, z0);
    Vec3 a1 = v3(a.x + n2.x, a.y + n2.y, z0);
    Vec3 b0 = v3(b.x - n2.x, b.y - n2.y, z0);
    Vec3 b1 = v3(b.x + n2.x, b.y + n2.y, z0);
    Vec3 A0 = v3(a0.x, a0.y, z1), A1 = v3(a1.x, a1.y, z1);
    Vec3 B0 = v3(b0.x, b0.y, z1), B1 = v3(b1.x, b1.y, z1);
    Vec3 n0 = v3(-n.x, -n.y, 0.0f);
    Vec3 n1 = v3(n.x, n.y, 0.0f);
    quad(m, a0, b0, B0, A0, n0, side);
    quad(m, a1, b1, B1, A1, n1, side);
    quad(m, a0, a1, A1, A0, v3(-d.x, -d.y, 0), side);
    quad(m, b0, b1, B1, B0, v3(d.x, d.y, 0), side);
    quad(m, A0, A1, B1, B0, v3(0, 0, 1), top);
}

static void add_beam(Mesh3D* m, Vec3 a, Vec3 b, float thickness, float height,
                     uint32_t top, uint32_t side) {
    Vec2 d = v2(b.x - a.x, b.y - a.y);
    float len = v2_len(d);
    if (len < 0.01f) return;
    d = v2_scale(d, 1.0f / len);
    Vec2 n = v2(-d.y, d.x);
    Vec2 o = v2_scale(n, thickness * 0.5f);
    Vec3 a0 = v3(a.x - o.x, a.y - o.y, a.z);
    Vec3 a1 = v3(a.x + o.x, a.y + o.y, a.z);
    Vec3 b0 = v3(b.x - o.x, b.y - o.y, b.z);
    Vec3 b1 = v3(b.x + o.x, b.y + o.y, b.z);
    Vec3 A0 = v3(a0.x, a0.y, a0.z + height), A1 = v3(a1.x, a1.y, a1.z + height);
    Vec3 B0 = v3(b0.x, b0.y, b0.z + height), B1 = v3(b1.x, b1.y, b1.z + height);
    quad(m, a0, b0, B0, A0, v3(-n.x, -n.y, 0), side);
    quad(m, a1, b1, B1, A1, v3(n.x, n.y, 0), side);
    quad(m, a0, a1, A1, A0, v3(-d.x, -d.y, 0), side);
    quad(m, b0, b1, B1, B0, v3(d.x, d.y, 0), side);
    quad(m, A0, A1, B1, B0, v3(0, 0, 1), top);
}

void render3d_add_floor(const Level* level, const NavGrid* nav, int floor,
                        float spacing, float wall_height_frac, float alpha,
                        bool active, const float* door_open) {
    if (!r3d.valid || !level) return;
    Mesh3D* m = mesh_for(alpha);
    float z = (float)floor * spacing;
    float wall_h = clampf(wall_height_frac, 0.25f, 1.0f) * spacing;
    float door_h = R3D_DOOR_HEIGHT_FRAC * spacing;
    uint32_t deck_top = r3d_col(active ? 0x27303d : 0x1b212a, alpha);
    uint32_t deck_side = r3d_col(active ? 0x1b212a : 0x151a21, alpha);
    add_floor_decks(m, nav, z, deck_top, deck_side);
    uint32_t wall_side = r3d_col(0x5c6673, alpha);
    uint32_t wall_top = r3d_col(0x9aa3af, alpha);
    uint32_t rail_side = r3d_col(0x596270, alpha);
    uint32_t rail_top = r3d_col(0x6e7784, alpha);
    for (int i = 0; i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        float t0[16];
        float t1[16];
        float height = w->detail ? 0.22f * spacing : wall_h;
        float thick = w->detail ? 0.9f : R3D_WALL_THICKNESS;
        uint32_t side = w->detail ? rail_side : wall_side;
        uint32_t top = w->detail ? rail_top : wall_top;
        int n = level_wall_solid_spans_ex(level, w->id, 0.0f, true, t0, t1,
                                          16);
        Vec2 dir = v2_sub(w->b, w->a);
        float len = v2_len(dir);
        if (len < 0.001f) continue;
        dir = v2_scale(dir, 1.0f / len);
        Vec2 nrm = v2_scale(v2(-dir.y, dir.x), thick * 0.5f);
        for (int k = 0; k < n; k++) {
            Vec2 a = segment_point(w->a, w->b, t0[k]);
            Vec2 b = segment_point(w->a, w->b, t1[k]);
            box(m, v3(fminf(a.x, b.x) - fabsf(nrm.x),
                      fminf(a.y, b.y) - fabsf(nrm.y), z),
                v3(fmaxf(a.x, b.x) + fabsf(nrm.x),
                   fmaxf(a.y, b.y) + fabsf(nrm.y), z + height),
                top, side);
        }
        if (w->detail) continue;
        for (int d = 0; d < level->door_count; d++) {
            const Door* door = &level->doors[d];
            if (door->hidden || door->wall != w->id) continue;
            Vec2 a, b;
            level_door_span(level, door, &a, &b);
            if (wall_h > door_h) {
                Vec2 dn = v2_scale(v2(-dir.y, dir.x), R3D_WALL_THICKNESS * 0.5f);
                box(m, v3(fminf(a.x, b.x) - fabsf(dn.x),
                          fminf(a.y, b.y) - fabsf(dn.y), z + door_h),
                    v3(fmaxf(a.x, b.x) + fabsf(dn.x),
                       fmaxf(a.y, b.y) + fabsf(dn.y), z + wall_h),
                    wall_top, wall_side);
            }
            float open = door_open ? clampf(door_open[d], 0.0f, 1.0f) : 0.0f;
            float panel_len = v2_dist(a, b) - 0.6f;
            if (panel_len < 0.2f) continue;
            Vec2 hinge = a;
            Vec2 pd = v2_sub(b, a);
            float plen = v2_len(pd);
            if (plen < 0.001f) continue;
            pd = v2_scale(pd, 1.0f / plen);
            float angle = -open * (R3D_PI * 0.48f);
            Vec2 rot = v2(pd.x * cosf(angle) - pd.y * sinf(angle),
                          pd.x * sinf(angle) + pd.y * cosf(angle));
            Vec2 end = v2_add(hinge, v2_scale(rot, panel_len));
            add_panel(m, hinge, end, z + 0.05f, z + door_h,
                      1.6f, r3d_col(0xf2f2f2, 0.96f * alpha),
                      r3d_col(0xd2d4d8, 0.96f * alpha));
        }
    }
}

void render3d_add_stairwells(const Level* level, float spacing, float alpha,
                             int floor_lo, int floor_hi,
                             unsigned hidden_mask) {
    if (!r3d.valid || !level) return;
    Mesh3D* m = mesh_for(alpha);
    for (int si = 0; si < level->stairwell_count; si++) {
        const Stairwell* sw = &level->stairwells[si];
        if ((hidden_mask & (1u << sw->low_floor)) &&
            (hidden_mask & (1u << sw->high_floor))) {
            continue;
        }
        bool touches_lo = floor_lo < 0 ||
                          (sw->low_floor <= floor_lo &&
                           floor_lo <= sw->high_floor);
        bool touches_hi = floor_hi >= 0 &&
                          (sw->low_floor <= floor_hi &&
                           floor_hi <= sw->high_floor);
        if (!touches_lo && !touches_hi) continue;
        for (int k = 0; k < sw->flight_count; k++) {
            const StairwellFlight* fl = &sw->flights[k];
            Rect r = fl->rect;
            float z0w = fl->z_low * spacing;
            float z1w = fl->z_high * spacing;
            bool horizontal = stairwell_flight_is_horizontal(fl->dir);
            float low = horizontal
                            ? (fl->dir == STAIR_CLIMB_EAST ? r.min.x : r.max.x)
                            : (fl->dir == STAIR_CLIMB_NORTH ? r.max.y
                                                            : r.min.y);
            float high = horizontal
                             ? (fl->dir == STAIR_CLIMB_EAST ? r.max.x : r.min.x)
                             : (fl->dir == STAIR_CLIMB_NORTH ? r.min.y
                                                             : r.max.y);
            int steps = fl->steps;
            if (steps < 1) steps = 1;
            if (steps > 24) steps = 24;
            for (int i = 0; i < steps; i++) {
                float t0 = (float)i / (float)steps;
                float t1 = (float)(i + 1) / (float)steps;
                float za = lerpf(z0w, z1w, t0);
                float zb = lerpf(z0w, z1w, t1);
                float c0 = lerpf(low, high, t0);
                float c1 = lerpf(low, high, t1);
                float s0 = fminf(c0, c1);
                float s1 = fmaxf(c0, c1);
                float tn = 0.9f;
                if (horizontal) {
                    rect_slab(m, s0, r.min.y, s1, r.max.y, zb, tn,
                              r3d_col(0x8b97a6, alpha),
                              r3d_col(0x4a5362, alpha));
                    box(m, v3(c0 - 0.25f, r.min.y, za),
                        v3(c0 + 0.25f, r.max.y, zb),
                        r3d_col(0x3d4654, alpha), r3d_col(0x3d4654, alpha));
                } else {
                    rect_slab(m, r.min.x, s0, r.max.x, s1, zb, tn,
                              r3d_col(0x8b97a6, alpha),
                              r3d_col(0x4a5362, alpha));
                    box(m, v3(r.min.x, c0 - 0.25f, za),
                        v3(r.max.x, c0 + 0.25f, zb),
                        r3d_col(0x3d4654, alpha), r3d_col(0x3d4654, alpha));
                }
            }
            float rail_h = 3.4f;
            float thick = 0.7f;
            uint32_t rail_top = r3d_col(0x8f99a6, alpha);
            uint32_t rail_side = r3d_col(0x626c79, alpha);
            if (horizontal) {
                add_beam(m, v3(low, r.min.y, z0w + rail_h),
                         v3(high, r.min.y, z1w + rail_h), thick, thick,
                         rail_top, rail_side);
                add_beam(m, v3(low, r.max.y, z0w + rail_h),
                         v3(high, r.max.y, z1w + rail_h), thick, thick,
                         rail_top, rail_side);
            } else {
                add_beam(m, v3(r.min.x, low, z0w + rail_h),
                         v3(r.min.x, high, z1w + rail_h), thick, thick,
                         rail_top, rail_side);
                add_beam(m, v3(r.max.x, low, z0w + rail_h),
                         v3(r.max.x, high, z1w + rail_h), thick, thick,
                         rail_top, rail_side);
            }
        }
        for (int k = 0; k < sw->landing_count; k++) {
            const StairwellLanding* ld = &sw->landings[k];
            Rect r = ld->rect;
            float z = ld->z * spacing;
            rect_slab(m, r.min.x, r.min.y, r.max.x, r.max.y, z, 2.0f,
                      r3d_col(0x4b4a56, alpha), r3d_col(0x282b34, alpha));
            float trim_h = 0.5f;
            uint32_t trim = r3d_col(0xffb86c, alpha);
            add_beam(m, v3(r.min.x, r.min.y, z + 0.02f),
                     v3(r.max.x, r.min.y, z + 0.02f), trim_h, 0.08f, trim,
                     trim);
            add_beam(m, v3(r.max.x, r.min.y, z + 0.02f),
                     v3(r.max.x, r.max.y, z + 0.02f), trim_h, 0.08f, trim,
                     trim);
            add_beam(m, v3(r.max.x, r.max.y, z + 0.02f),
                     v3(r.min.x, r.max.y, z + 0.02f), trim_h, 0.08f, trim,
                     trim);
            add_beam(m, v3(r.min.x, r.max.y, z + 0.02f),
                     v3(r.min.x, r.min.y, z + 0.02f), trim_h, 0.08f, trim,
                     trim);
        }
    }
}

static void capsule_band(Mesh3D* m, Vec2 c, float z0, float z1, float r0,
                         float r1, float nz0, float nz1, uint32_t col) {
    const int seg = 16;
    for (int i = 0; i < seg; i++) {
        float a0 = (float)i / (float)seg * 2.0f * R3D_PI;
        float a1 = (float)(i + 1) / (float)seg * 2.0f * R3D_PI;
        Vec3 p00 = v3(c.x + cosf(a0) * r0, c.y + sinf(a0) * r0, z0);
        Vec3 p10 = v3(c.x + cosf(a1) * r0, c.y + sinf(a1) * r0, z0);
        Vec3 p01 = v3(c.x + cosf(a0) * r1, c.y + sinf(a0) * r1, z1);
        Vec3 p11 = v3(c.x + cosf(a1) * r1, c.y + sinf(a1) * r1, z1);
        float am = (a0 + a1) * 0.5f;
        Vec3 n0 = v3(cosf(am) * (1.0f - fabsf(nz0) * 0.5f),
                     sinf(am) * (1.0f - fabsf(nz0) * 0.5f), nz0);
        Vec3 n1 = v3(cosf(am) * (1.0f - fabsf(nz1) * 0.5f),
                     sinf(am) * (1.0f - fabsf(nz1) * 0.5f), nz1);
        (void)n1;
        quad(m, p00, p10, p11, p01, n0, col);
    }
}

void render3d_add_player(Vec2 pos, float heading, float player_z,
                         float spacing, float height_world) {
    if (!r3d.valid) return;
    Mesh3D* m = &r3d.opaque;
    float z = player_z * spacing + 0.05f;
    float radius = 2.8f;
    float h = height_world;
    if (h < radius * 2.2f) h = radius * 2.2f;

    float r = radius;
    uint32_t purple = r3d_col(0xbd93f9, 1.0f);
    int rings = 5;
    for (int i = 0; i < rings; i++) {
        float t0 = -R3D_PI * 0.5f + R3D_PI * 0.5f * (float)i / (float)rings;
        float t1 = -R3D_PI * 0.5f + R3D_PI * 0.5f * (float)(i + 1) /
                                      (float)rings;
        capsule_band(m, pos, z + r + sinf(t0) * r, z + r + sinf(t1) * r,
                     cosf(t0) * r, cosf(t1) * r, sinf(t0), sinf(t1), purple);
    }
    capsule_band(m, pos, z + r, z + h - r, r, r, 0.0f, 0.0f, purple);
    for (int i = 0; i < rings; i++) {
        float t0 = R3D_PI * 0.5f * (float)i / (float)rings;
        float t1 = R3D_PI * 0.5f * (float)(i + 1) / (float)rings;
        capsule_band(m, pos, z + h - r + sinf(t0) * r,
                     z + h - r + sinf(t1) * r, cosf(t0) * r, cosf(t1) * r,
                     sinf(t0), sinf(t1), purple);
    }
    Vec2 fwd = v2(sinf(heading), -cosf(heading));
    Vec2 right = v2(cosf(heading), sinf(heading));
    Vec2 visor = v2_add(pos, v2_scale(fwd, r * 0.9f));
    float vz = z + h * 0.72f;
    Vec2 va = v2_add(visor, v2_scale(right, -0.85f));
    Vec2 vb = v2_add(visor, v2_scale(right, 0.85f));
    add_panel(m, va, vb, vz - 0.7f, vz + 0.7f, 1.6f,
              r3d_col(0xf8f8f2, 1.0f), r3d_col(0xd8d8d8, 1.0f));

}

void render3d_add_route(const Vec3* points, int count, float spacing,
                        unsigned rgb) {
    if (!r3d.valid || !points || count < 2) return;
    Mesh3D* m = &r3d.alpha;
    uint32_t col = r3d_col(rgb, 0.88f);
    for (int i = 0; i + 1 < count; i++) {
        Vec3 a = v3(points[i].x, points[i].y, points[i].z * spacing + 1.2f);
        Vec3 b = v3(points[i + 1].x, points[i + 1].y,
                    points[i + 1].z * spacing + 1.2f);
        Vec2 d = v2(b.x - a.x, b.y - a.y);
        float len = v2_len(d);
        if (len < 0.01f) continue;
        d = v2_scale(d, 1.0f / len);
        Vec2 n = v2_scale(v2(-d.y, d.x), 1.0f);
        Vec3 a0 = v3(a.x - n.x, a.y - n.y, a.z);
        Vec3 a1 = v3(a.x + n.x, a.y + n.y, a.z);
        Vec3 b0 = v3(b.x - n.x, b.y - n.y, b.z);
        Vec3 b1 = v3(b.x + n.x, b.y + n.y, b.z);
        quad(m, a0, b0, b1, a1, v3(0, 0, 1), col);
    }
}

void render3d_end(void) {
    if (!r3d.valid) return;
    if (r3d.opaque.count > 0) {
        size_t bytes = (size_t)r3d.opaque.count * sizeof(Vert3D);
        sg_write_buffer_transient(&(sg_write_buffer_desc){
            .src = { .data = { .ptr = r3d.opaque.verts, .size = bytes } },
            .dst = { .buffer = r3d.staging_opaque, .offset = 0 },
            .size = bytes,
        });
        sg_copy_buffer_to_buffer(&(sg_copy_buffer_to_buffer_desc){
            .src = { .buffer = r3d.staging_opaque, .offset = 0 },
            .dst = { .buffer = r3d.vbuf_opaque, .offset = 0 },
            .size = bytes,
        });
    }
    if (r3d.alpha.count > 0) {
        size_t bytes = (size_t)r3d.alpha.count * sizeof(Vert3D);
        sg_write_buffer_transient(&(sg_write_buffer_desc){
            .src = { .data = { .ptr = r3d.alpha.verts, .size = bytes } },
            .dst = { .buffer = r3d.staging_alpha, .offset = 0 },
            .size = bytes,
        });
        sg_copy_buffer_to_buffer(&(sg_copy_buffer_to_buffer_desc){
            .src = { .buffer = r3d.staging_alpha, .offset = 0 },
            .dst = { .buffer = r3d.vbuf_alpha, .offset = 0 },
            .size = bytes,
        });
    }
}

void render3d_draw(void) {
    if (!r3d.valid) return;

    if (r3d.opaque.count == 0 && r3d.alpha.count == 0) return;
    float dpi = r3d.dpi;
    sg_apply_viewportf(r3d.canvas.min.x * dpi, r3d.canvas.min.y * dpi,
                       (r3d.canvas.max.x - r3d.canvas.min.x) * dpi,
                       (r3d.canvas.max.y - r3d.canvas.min.y) * dpi, true);
    sg_apply_scissor_rectf(r3d.canvas.min.x * dpi, r3d.canvas.min.y * dpi,
                           (r3d.canvas.max.x - r3d.canvas.min.x) * dpi,
                           (r3d.canvas.max.y - r3d.canvas.min.y) * dpi, true);
    sg_range mvp_range = { &r3d.mvp, sizeof(Mat4) };
    if (r3d.opaque.count > 0) {
        sg_apply_pipeline(r3d.pip_opaque);
        sg_apply_bindings(&(sg_bindings){ .vertex_buffers[0] =
                                              r3d.vbuf_opaque });
        sg_apply_uniforms(0, &mvp_range);
        sg_draw(0, r3d.opaque.count, 1);
    }
    if (r3d.alpha.count > 0) {
        sg_apply_pipeline(r3d.pip_alpha);
        sg_apply_bindings(&(sg_bindings){ .vertex_buffers[0] =
                                              r3d.vbuf_alpha });
        sg_apply_uniforms(0, &mvp_range);
        sg_draw(0, r3d.alpha.count, 1);
    }
}
