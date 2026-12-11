#include "map_render.h"

#include "sokol_app.h"
#include "sokol_gfx.h"
#include "level.h"
#include "../vendor/stb/stb_image.h"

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
    sg_shader bg_shader;
    sg_pipeline bg_pip;
    sg_image vis_img[3];
    sg_view vis_view[3];
    sg_sampler vis_smp;
    sg_image fallback_img;
    sg_view fallback_view;
    uint8_t fallback_byte;
    uint32_t vis_hash[3];
    int vis_cols[3], vis_rows[3];
    Vec2 vis_origin[3];
    float vis_cell[3];
    /* Pending background request. */
    bool bg_valid;
    int bg_floor;
    Vec2 bg_center;
    float bg_zoom;
    bool bg_play, bg_preview, bg_grid;
    sg_shader ref_shader;
    sg_pipeline ref_pip;
    sg_image ref_img;
    sg_view ref_view;
    char ref_path[3][512];
    sg_shader room_shader;
    sg_pipeline room_pip;
    sg_image dist_img[3];
    sg_view dist_view[3];
    bool dist_ready[3];
    bool room_ready[3];
    int room_end;
    uint8_t dist_data[20000 * 4];
    sg_shader player_shader;
    sg_pipeline player_pip;
    sg_pipeline glow_pip;
    bool player_valid;
    float player_x, player_y, player_size, player_heading;
} mr;
static float bg_uniforms[16];
static MapVert map_verts[MAP_MAX_VERTS];
static uint8_t vis_rgba[20000 * 4];


static const char* VS =
    "#version 410\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_cam;\n"
    "uniform vec4 u_vis;\n"
    "uniform vec4 u_flags;\n"
    "in vec2 position;\n"
    "in vec4 color0;\n"
    "out vec4 v_color;\n"
    "out vec2 v_screen;\n"
    "void main(){\n"
    " vec2 p=(position-u_canvas.xy)/u_canvas.zw;\n"
    " gl_Position=vec4(p.x*2.0-1.0, 1.0-p.y*2.0, 0.0, 1.0);\n"
    " v_color=color0;\n"
    " v_screen=position;\n}\n";
static const char* FS =
    "#version 410\n"
    "in vec4 v_color;\n"
    "in vec2 v_screen;\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_cam;\n"
    "uniform vec4 u_vis;\n"
    "uniform vec4 u_flags;\n"
    "uniform sampler2D u_vis_tex;\n"
    "out vec4 frag_color;\n"
    "void main(){\n"
    " vec2 world = u_cam.xy + (v_screen - u_canvas.xy - u_canvas.zw*0.5)/u_cam.z;\n"
    " vec2 uv = (world - u_vis.xy) / (u_vis.z * vec2(u_flags.z,u_flags.w));\n"
    " float vis = 1.0;\n"
    " if (uv.x>=0.0 && uv.y>=0.0 && uv.x<=1.0 && uv.y<=1.0) {\n"
    "   vis = texture(u_vis_tex, uv).r;\n"
    " }\n"
    " float a = v_color.a;\n"
    " if (vis < 0.5) {\n"
    "   if (u_flags.y > 0.5) discard;\n"
    "   a *= 0.22;\n"
    " }\n"
    " frag_color = vec4(v_color.rgb, a);\n}\n";
static const char* BG_VS =
    "#version 410\n"
    "out vec2 v_uv;\n"
    "void main(){\n"
    " vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    " v_uv = p;\n"
    " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n}\n";
static const char* BG_FS =
    "#version 410\n"
    "in vec2 v_uv;\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_cam;\n"
    "uniform vec4 u_vis;\n"
    "uniform vec4 u_flags;\n"
    "uniform sampler2D u_vis_tex;\n"
    "out vec4 frag_color;\n"
    "void main(){\n"
    " vec2 screen = v_uv * u_canvas.zw;\n"
    " vec2 world = u_cam.xy + (screen - u_canvas.zw * 0.5) / u_cam.z;\n"
    " vec3 base = vec3(4.0,5.0,6.0)/255.0;\n"
    " vec3 col = base;\n"
    " if (u_flags.x > 0.5) {\n"
    "   vec2 q = abs(fract(world/18.0 + 0.5) - 0.5) * 18.0;\n"
    "   float line = 1.0 - smoothstep(0.0, 0.55, min(q.x,q.y));\n"
    "   col = mix(col, vec3(0.114,0.141,0.169), line * 0.42);\n"
    " }\n"
    " vec2 uv = (world - u_vis.xy) / (u_vis.z * vec2(u_flags.z,u_flags.w));\n"
    " float vis = 1.0;\n"
    " if (uv.x>=0.0 && uv.y>=0.0 && uv.x<=1.0 && uv.y<=1.0) {\n"
    "   vis = texture(u_vis_tex, uv).r;\n"
    " }\n"
    " if (vis < 0.5) {\n"
    "   if (u_flags.y > 0.5) { col = base; }\n"
    "   else {\n"
    "     col = vec3(0.045,0.05,0.06);\n"
    "     float h = step(0.5, fract((world.x+world.y)*0.35));\n"
    "     col = mix(col, vec3(0.10,0.13,0.16), h*0.45);\n"
    "   }\n"
    " }\n"
    " frag_color = vec4(col, 1.0);\n}\n";
static const char* REF_VS =
    "#version 410\n"
    "out vec2 v_uv;\n"
    "void main(){\n"
    " vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    " v_uv = p;\n"
    " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n}\n";
static const char* REF_FS =
    "#version 410\n"
    "in vec2 v_uv;\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_cam;\n"
    "uniform vec4 u_ref;\n"
    "uniform sampler2D u_ref_tex;\n"
    "out vec4 frag_color;\n"
    "void main(){\n"
    " vec2 screen = u_canvas.xy + v_uv * u_canvas.zw;\n"
    " vec2 world = u_cam.xy + (screen - u_canvas.xy - u_canvas.zw*0.5)/u_cam.z;\n"
    " vec2 uv = (world - u_ref.xy) / u_ref.zw;\n"
    " uv.y = 1.0 - uv.y;\n"
    " if (uv.x<0.0 || uv.y<0.0 || uv.x>1.0 || uv.y>1.0) discard;\n"
    " vec4 c = texture(u_ref_tex, uv);\n"
    " frag_color = vec4(c.rgb, 1.0);\n}\n";
static const char* ROOM_VS =
    "#version 410\n"
    "uniform vec4 u_canvas;\n"
    "in vec2 position;\n"
    "in vec4 color0;\n"
    "out vec4 v_color;\n"
    "out vec2 v_screen;\n"
    "void main(){\n"
    " vec2 p=(position-u_canvas.xy)/u_canvas.zw;\n"
    " gl_Position=vec4(p.x*2.0-1.0, 1.0-p.y*2.0, 0.0, 1.0);\n"
    " v_color=color0;\n"
    " v_screen=position;\n}\n";
static const char* ROOM_FS =
    "#version 410\n"
    "in vec4 v_color;\n"
    "in vec2 v_screen;\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_cam;\n"
    "uniform vec4 u_vis;\n"
    "uniform vec4 u_flags;\n"
    "uniform sampler2D u_vis_tex;\n"
    "uniform sampler2D u_dist_tex;\n"
    "out vec4 frag_color;\n"
    "void main(){\n"
    " vec2 world = u_cam.xy + (v_screen - u_canvas.xy - u_canvas.zw*0.5)/u_cam.z;\n"
    " vec2 uv = (world - u_vis.xy) / (u_vis.z * vec2(u_flags.z,u_flags.w));\n"
    " float vis = 1.0; float d = 1.0;\n"
    " if (uv.x>=0.0 && uv.y>=0.0 && uv.x<=1.0 && uv.y<=1.0) {\n"
    "   vis = texture(u_vis_tex, uv).r;\n"
    "   d = texture(u_dist_tex, uv).r;\n"
    " }\n"
    " float a = v_color.a;\n"
    " if (vis < 0.5) { if (u_flags.y > 0.5) discard; a *= 0.22; }\n"
    " float vig = smoothstep(0.0,0.85,d)*0.58 + 0.42;\n"
    " frag_color = vec4(v_color.rgb * vig, a);\n}\n";
static const char* PLAYER_VS =
    "#version 410\n"
    "out vec2 v_uv;\n"
    "void main(){\n"
    " vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    " v_uv = p;\n"
    " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n}\n";
static const char* PLAYER_FS =
    "#version 410\n"
    "in vec2 v_uv;\n"
    "uniform vec4 u_canvas;\n"
    "uniform vec4 u_player;\n"
    "uniform vec4 u_flags;\n"
    "out vec4 frag_color;\n"
    "float seg(vec2 p, vec2 a, vec2 b){ vec2 pa=p-a, ba=b-a; float h=clamp(dot(pa,ba)/dot(ba,ba),0.0,1.0); return length(pa-ba*h); }\n"
    "void main(){\n"
    " vec2 screen = u_canvas.xy + v_uv * u_canvas.zw;\n"
    " vec2 d = screen - u_player.xy;\n"
    " float r = length(d) / max(u_player.z * 2.4, 1.0);\n"
    " if (u_flags.x > 0.5) {\n"
    "   float g = 0.42 * exp(-3.6*r*r) * smoothstep(1.0,0.12,r);\n"
    "   frag_color = vec4(vec3(1.0,0.94,0.76)*g, g);\n"
    "   return;\n"
    " }\n"
    " float cs=cos(u_player.w), sn=sin(u_player.w);\n"
    " vec2 local=vec2(d.x*cs - d.y*sn, d.x*sn + d.y*cs);\n"
    " vec2 fwd=vec2(0.0,1.0);\n"
    " vec2 q=vec2(dot(local,vec2(1.0,0.0)), dot(local,vec2(0.0,1.0)));\n"
    " float s=u_player.z;\n"
    " vec2 tip=vec2(0.0, s*0.62);\n"
    " vec2 wl=vec2(-s*0.78,-s*0.38), wr=vec2(s*0.78,-s*0.38);\n"
    " float dist=min(seg(q,tip,wl),seg(q,tip,wr));\n"
    " float outer=dist - s*0.26;\n"
    " float inner=dist - s*0.17;\n"
    " float aa=1.0 / max(s,1.0);\n"
    " if (outer < 0.0) {\n"
    "   vec3 gold = mix(vec3(0.847,0.702,0.353), vec3(1.0,0.914,0.6), clamp(q.y/s+0.5,0.0,1.0));\n"
    "   float edge = smoothstep(0.0, aa, -outer);\n"
    "   vec3 col = inner < 0.0 ? gold : vec3(0.094,0.063,0.024);\n"
    "   frag_color = vec4(col, edge);\n"
    " } else discard;\n"
    "}\n";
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
    sd.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    sd.uniform_blocks[0].size = sizeof bg_uniforms;
    for (int i = 0; i < 4; i++) {
        sd.uniform_blocks[0].glsl_uniforms[i].glsl_name =
            i == 0 ? "u_canvas" : i == 1 ? "u_cam" : i == 2 ? "u_vis"
                                                           : "u_flags";
        sd.uniform_blocks[0].glsl_uniforms[i].type = SG_UNIFORMTYPE_FLOAT4;
        sd.uniform_blocks[0].glsl_uniforms[i].array_count = 1;
    }
    sd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    sd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    sd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    sd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    sd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    sd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    sd.texture_sampler_pairs[0].view_slot = 0;
    sd.texture_sampler_pairs[0].sampler_slot = 0;
    sd.texture_sampler_pairs[0].glsl_name = "u_vis_tex";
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
    memset(&bd, 0, sizeof bd);
    bd.size = (size_t)MAP_MAX_VERTS * sizeof(MapVert);
    bd.usage.staging_buffer = true;
    bd.usage.write_transient = true;
    bd.usage.copy_src = true;
    mr.staging = sg_make_buffer(&bd);

    sg_shader_desc bsd;
    memset(&bsd, 0, sizeof bsd);
    bsd.vertex_func.source = BG_VS;
    bsd.vertex_func.entry = "main";
    bsd.fragment_func.source = BG_FS;
    bsd.fragment_func.entry = "main";
    bsd.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    bsd.uniform_blocks[0].size = sizeof bg_uniforms;
    for (int i = 0; i < 4; i++) {
        bsd.uniform_blocks[0].glsl_uniforms[i].glsl_name =
            i == 0 ? "u_canvas" : i == 1 ? "u_cam" : i == 2 ? "u_vis"
                                                           : "u_flags";
        bsd.uniform_blocks[0].glsl_uniforms[i].type = SG_UNIFORMTYPE_FLOAT4;
        bsd.uniform_blocks[0].glsl_uniforms[i].array_count = 1;
    }
    bsd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    bsd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    bsd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    bsd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    bsd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    bsd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    bsd.texture_sampler_pairs[0].view_slot = 0;
    bsd.texture_sampler_pairs[0].sampler_slot = 0;
    bsd.texture_sampler_pairs[0].glsl_name = "u_vis_tex";
    mr.bg_shader = sg_make_shader(&bsd);
    sg_pipeline_desc bpd;
    memset(&bpd, 0, sizeof bpd);
    bpd.shader = mr.bg_shader;
    bpd.index_type = SG_INDEXTYPE_NONE;
    bpd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    bpd.cull_mode = SG_CULLMODE_NONE;
    bpd.sample_count = pd.sample_count;
    bpd.colors[0].blend.enabled = false;
    mr.bg_pip = sg_make_pipeline(&bpd);
    mr.vis_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
        .wrap_u = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v = SG_WRAP_CLAMP_TO_EDGE,
    });
    mr.fallback_byte = 255;
    mr.fallback_img = sg_make_image(&(sg_image_desc){
        .type = SG_IMAGETYPE_2D,
        .width = 1,
        .height = 1,
        .num_mipmaps = 1,
        .pixel_format = SG_PIXELFORMAT_R8,
        .data = { &mr.fallback_byte, 1 },
    });
    mr.fallback_view =
        sg_make_view(&(sg_view_desc){ .texture.image = mr.fallback_img });
    sg_shader_desc refsd;
    memset(&refsd, 0, sizeof refsd);
    refsd.vertex_func.source = REF_VS;
    refsd.vertex_func.entry = "main";
    refsd.fragment_func.source = REF_FS;
    refsd.fragment_func.entry = "main";
    refsd.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    refsd.uniform_blocks[0].size = sizeof bg_uniforms;
    for (int i = 0; i < 3; i++) {
        refsd.uniform_blocks[0].glsl_uniforms[i].glsl_name =
            i == 0 ? "u_canvas" : i == 1 ? "u_cam" : "u_ref";
        refsd.uniform_blocks[0].glsl_uniforms[i].type = SG_UNIFORMTYPE_FLOAT4;
        refsd.uniform_blocks[0].glsl_uniforms[i].array_count = 1;
    }
    refsd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    refsd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    refsd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    refsd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    refsd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    refsd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    refsd.texture_sampler_pairs[0].view_slot = 0;
    refsd.texture_sampler_pairs[0].sampler_slot = 0;
    refsd.texture_sampler_pairs[0].glsl_name = "u_ref_tex";
    mr.ref_shader = sg_make_shader(&refsd);
    sg_pipeline_desc refpd;
    memset(&refpd, 0, sizeof refpd);
    refpd.shader = mr.ref_shader;
    refpd.index_type = SG_INDEXTYPE_NONE;
    refpd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    refpd.cull_mode = SG_CULLMODE_NONE;
    refpd.sample_count = pd.sample_count;
    mr.ref_pip = sg_make_pipeline(&refpd);

    sg_shader_desc rsd;
    memset(&rsd, 0, sizeof rsd);
    rsd.vertex_func.source = ROOM_VS;
    rsd.vertex_func.entry = "main";
    rsd.fragment_func.source = ROOM_FS;
    rsd.fragment_func.entry = "main";
    rsd.attrs[0].glsl_name = "position";
    rsd.attrs[1].glsl_name = "color0";
    rsd.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.uniform_blocks[0].size = sizeof bg_uniforms;
    for (int i = 0; i < 4; i++) {
        rsd.uniform_blocks[0].glsl_uniforms[i].glsl_name =
            i == 0 ? "u_canvas" : i == 1 ? "u_cam" : i == 2 ? "u_vis"
                                                           : "u_flags";
        rsd.uniform_blocks[0].glsl_uniforms[i].type = SG_UNIFORMTYPE_FLOAT4;
        rsd.uniform_blocks[0].glsl_uniforms[i].array_count = 1;
    }
    rsd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.views[0].texture.image_type = SG_IMAGETYPE_2D;
    rsd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    rsd.views[1].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.views[1].texture.image_type = SG_IMAGETYPE_2D;
    rsd.views[1].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    rsd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    rsd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.texture_sampler_pairs[0].view_slot = 0;
    rsd.texture_sampler_pairs[0].sampler_slot = 0;
    rsd.texture_sampler_pairs[0].glsl_name = "u_vis_tex";
    rsd.texture_sampler_pairs[1].stage = SG_SHADERSTAGE_FRAGMENT;
    rsd.texture_sampler_pairs[1].view_slot = 1;
    rsd.texture_sampler_pairs[1].sampler_slot = 0;
    rsd.texture_sampler_pairs[1].glsl_name = "u_dist_tex";
    mr.room_shader = sg_make_shader(&rsd);
    sg_pipeline_desc rpd;
    memset(&rpd, 0, sizeof rpd);
    rpd.shader = mr.room_shader;
    rpd.layout.buffers[0].stride = sizeof(MapVert);
    rpd.layout.attrs[0].offset = offsetof(MapVert, x);
    rpd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT2;
    rpd.layout.attrs[1].offset = offsetof(MapVert, col);
    rpd.layout.attrs[1].format = SG_VERTEXFORMAT_UBYTE4N;
    rpd.index_type = SG_INDEXTYPE_NONE;
    rpd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    rpd.cull_mode = SG_CULLMODE_NONE;
    rpd.sample_count = pd.sample_count;
    rpd.colors[0].blend.enabled = true;
    rpd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    rpd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    rpd.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    rpd.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    mr.room_pip = sg_make_pipeline(&rpd);

    sg_shader_desc psd;
    memset(&psd, 0, sizeof psd);
    psd.vertex_func.source = PLAYER_VS;
    psd.vertex_func.entry = "main";
    psd.fragment_func.source = PLAYER_FS;
    psd.fragment_func.entry = "main";
    psd.uniform_blocks[0].stage = SG_SHADERSTAGE_FRAGMENT;
    psd.uniform_blocks[0].size = sizeof bg_uniforms;
    psd.uniform_blocks[0].glsl_uniforms[0].glsl_name = "u_canvas";
    psd.uniform_blocks[0].glsl_uniforms[0].type = SG_UNIFORMTYPE_FLOAT4;
    psd.uniform_blocks[0].glsl_uniforms[0].array_count = 1;
    psd.uniform_blocks[0].glsl_uniforms[1].glsl_name = "u_player";
    psd.uniform_blocks[0].glsl_uniforms[1].type = SG_UNIFORMTYPE_FLOAT4;
    psd.uniform_blocks[0].glsl_uniforms[1].array_count = 1;
    psd.uniform_blocks[0].glsl_uniforms[2].glsl_name = "u_flags";
    psd.uniform_blocks[0].glsl_uniforms[2].type = SG_UNIFORMTYPE_FLOAT4;
    psd.uniform_blocks[0].glsl_uniforms[2].array_count = 1;
    mr.player_shader = sg_make_shader(&psd);
    sg_pipeline_desc ppd;
    memset(&ppd, 0, sizeof ppd);
    ppd.shader = mr.player_shader;
    ppd.index_type = SG_INDEXTYPE_NONE;
    ppd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    ppd.cull_mode = SG_CULLMODE_NONE;
    ppd.sample_count = pd.sample_count;
    ppd.colors[0].blend.enabled = true;
    ppd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    ppd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    ppd.colors[0].blend.src_factor_alpha = SG_BLENDFACTOR_ONE;
    ppd.colors[0].blend.dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    mr.player_pip = sg_make_pipeline(&ppd);
    ppd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    ppd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE;
    mr.glow_pip = sg_make_pipeline(&ppd);
    mr.valid = true;
}

void map_render_begin(Rect canvas, float dpi_scale) {
    m_init();
    mr.canvas = canvas;
    mr.dpi = dpi_scale > 0.01f ? dpi_scale : 1.0f;
    mr.count = 0;
    mr.player_valid = false;
}

void map_render_background(int floor, const uint8_t* visible, int cols,
                           int rows, Vec2 origin, float cell,
                           Vec2 cam_center, float zoom, bool play,
                           bool preview_hidden, bool show_grid) {
    m_init();
    if (!mr.valid || !visible || cols <= 0 || rows <= 0 || floor < 0 ||
        floor >= 3) {
        return;
    }
    uint32_t hash = 2166136261u;
    int total = cols * rows;
    for (int i = 0; i < total; i++) {
        hash = (hash ^ visible[i]) * 16777619u;
    }
    if (hash != mr.vis_hash[floor] || cols != mr.vis_cols[floor] ||
        rows != mr.vis_rows[floor]) {
        if (mr.vis_view[floor].id) sg_destroy_view(mr.vis_view[floor]);
        if (mr.vis_img[floor].id) sg_destroy_image(mr.vis_img[floor]);
        sg_image_desc id;
        memset(&id, 0, sizeof id);
        id.type = SG_IMAGETYPE_2D;
        id.width = cols;
        id.height = rows;
        id.num_mipmaps = 1;
        id.pixel_format = SG_PIXELFORMAT_RGBA8;
        id.usage.write_unsealed = true;
        for (int i = 0; i < total; i++) {
            uint8_t v = visible[i] ? 255 : 0;
            vis_rgba[i * 4 + 0] = v;
            vis_rgba[i * 4 + 1] = v;
            vis_rgba[i * 4 + 2] = v;
            vis_rgba[i * 4 + 3] = 255;
        }
        mr.vis_img[floor] = sg_make_image(&id);
        sg_write_image_unsealed(&(sg_write_image_desc){
            .src = { .data = { .ptr = vis_rgba,
                               .size = (size_t)total * 4 } },
            .dst = { .image = mr.vis_img[floor], .mip_level = 0 },
            .size = { .width = cols, .height = rows, .num_slices = 1 },
        });
        sg_seal_image(mr.vis_img[floor]);
        mr.vis_view[floor] =
            sg_make_view(&(sg_view_desc){ .texture.image = mr.vis_img[floor] });
        mr.vis_hash[floor] = hash;
        mr.vis_cols[floor] = cols;
        mr.vis_rows[floor] = rows;
    }
    mr.vis_origin[floor] = origin;
    mr.vis_cell[floor] = cell;
    mr.bg_valid = true;
    mr.bg_floor = floor;
    mr.bg_center = cam_center;
    mr.bg_zoom = zoom;
    mr.bg_play = play;
    mr.bg_preview = preview_hidden;
    mr.bg_grid = show_grid;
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

static void build_dist(int floor, const Level* level) {
    if (mr.dist_ready[floor] || !level || !level->vis.initialized) return;
    const VisGrid* vis = &level->vis;
    int total = vis->cols * vis->rows;
    if (total <= 0 || total > 20000) return;
    for (int i = 0; i < total; i++) {
        int c = i % vis->cols, r = i / vis->cols;
        Vec2 p = v2(vis->origin.x + (c + 0.5f) * vis->cell,
                    vis->origin.y + (r + 0.5f) * vis->cell);
        float best = 18.0f;
        for (int wi = 0; wi < level->wall_count; wi++) {
            const Wall* w = &level->walls[wi];
            if (w->detail) continue;
            float d = point_segment_dist(p, w->a, w->b);
            if (d < best) best = d;
            if (best <= 0.01f) break;
        }
        uint8_t v = (uint8_t)clampf(255.0f * best / 18.0f, 0.0f, 255.0f);
        mr.dist_data[i * 4 + 0] = v;
        mr.dist_data[i * 4 + 1] = v;
        mr.dist_data[i * 4 + 2] = v;
        mr.dist_data[i * 4 + 3] = 255;
    }
    sg_image_desc id;
    memset(&id, 0, sizeof id);
    id.type = SG_IMAGETYPE_2D;
    id.width = vis->cols;
    id.height = vis->rows;
    id.num_mipmaps = 1;
    id.pixel_format = SG_PIXELFORMAT_RGBA8;
    id.usage.write_unsealed = true;
    mr.dist_img[floor] = sg_make_image(&id);
    sg_write_image_unsealed(&(sg_write_image_desc){
        .src = { .data = { .ptr = mr.dist_data,
                           .size = (size_t)total * 4 } },
        .dst = { .image = mr.dist_img[floor], .mip_level = 0 },
        .size = { .width = vis->cols, .height = vis->rows, .num_slices = 1 },
    });
    sg_seal_image(mr.dist_img[floor]);
    mr.dist_view[floor] =
        sg_make_view(&(sg_view_desc){ .texture.image = mr.dist_img[floor] });
    mr.dist_ready[floor] = true;
}

void map_render_reference(int floor, const char* path, Vec2 origin,
                          float px_per_world) {
    m_init();
    if (!mr.valid || floor < 0 || floor >= 3 || !path || !path[0]) return;
    if (strcmp(mr.ref_path[floor], path) == 0 && mr.ref_img.id) return;
    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(path, &w, &h, &ch, 4);
    if (!pixels) { fprintf(stderr, "ref load failed: %s\n", path); return; }
    if (mr.ref_view.id) sg_destroy_view(mr.ref_view);
    if (mr.ref_img.id) sg_destroy_image(mr.ref_img);
    sg_image_desc id;
    memset(&id, 0, sizeof id);
    id.type = SG_IMAGETYPE_2D;
    id.width = w;
    id.height = h;
    id.num_mipmaps = 1;
    id.pixel_format = SG_PIXELFORMAT_RGBA8;
    id.data = (sg_range){ pixels, (size_t)w * (size_t)h * 4 };
    mr.ref_img = sg_make_image(&id);
    mr.ref_view = sg_make_view(&(sg_view_desc){ .texture.image = mr.ref_img });
    snprintf(mr.ref_path[floor], sizeof mr.ref_path[floor], "%s", path);
    mr.vis_cell[floor] = px_per_world;
    stbi_image_free(pixels);
}

void map_render_rooms(int floor, const Level* level, float alpha) {
    m_init();
    if (!mr.valid || !level || floor < 0 || floor >= 3 || !mr.bg_valid ||
        alpha <= 0.001f) {
        return;
    }
    if (!level->vis.initialized) return;
    build_dist(floor, level);
    if (!mr.dist_ready[floor]) return;
    int start = mr.count;
    for (int i = 0; i < level->room_count; i++) {
        const RoomRegion* room = &level->rooms[i];
        unsigned rgb = room->color == ROOM_COLOR_RED   ? 0x5c1619
                       : room->color == ROOM_COLOR_BLUE ? 0x1e3c4e
                                                        : 0x040506;
        float a = room->color == ROOM_COLOR_NONE ? 0.0f : 0.62f * alpha;
        if (a <= 0.0f) continue;
        for (int k = 0; k < room->rect_count; k++) {
            Vec2 lo = room->rects[k].min, hi = room->rects[k].max;
            float x0 = mr.canvas.min.x +
                       ((lo.x - mr.bg_center.x) * mr.bg_zoom) +
                       (mr.canvas.max.x - mr.canvas.min.x) * 0.5f;
            float y0 = mr.canvas.min.y +
                       ((lo.y - mr.bg_center.y) * mr.bg_zoom) +
                       (mr.canvas.max.y - mr.canvas.min.y) * 0.5f;
            float x1 = mr.canvas.min.x +
                       ((hi.x - mr.bg_center.x) * mr.bg_zoom) +
                       (mr.canvas.max.x - mr.canvas.min.x) * 0.5f;
            float y1 = mr.canvas.min.y +
                       ((hi.y - mr.bg_center.y) * mr.bg_zoom) +
                       (mr.canvas.max.y - mr.canvas.min.y) * 0.5f;
            unsigned rr = (rgb >> 16) & 0xffu;
            unsigned gg = (rgb >> 8) & 0xffu;
            unsigned bb = rgb & 0xffu;
            unsigned col = rr | (gg << 8) | (bb << 16) |
                           ((unsigned)(a * 255.0f) << 24);
            map_render_quad(x0, y0, x1, y1, col, col, col, col);
        }
    }
    mr.room_end = mr.count;
    (void)start;
}

void map_render_player(float screen_x, float screen_y, float size,
                       float heading) {
    mr.player_valid = true;
    mr.player_x = screen_x;
    mr.player_y = screen_y;
    mr.player_size = size;
    mr.player_heading = heading;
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
    if (!mr.valid || (mr.count <= 0 && !mr.ref_view.id && !mr.bg_valid)) {
        return;
    }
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
    if (mr.bg_valid && mr.vis_view[mr.bg_floor].id) {
        sg_apply_pipeline(mr.bg_pip);
        sg_apply_bindings(&(sg_bindings){
            .views[0] = mr.vis_view[mr.bg_floor],
            .samplers[0] = mr.vis_smp,
        });
        bg_uniforms[0] = cv[0];
        bg_uniforms[1] = cv[1];
        bg_uniforms[2] = cv[2];
        bg_uniforms[3] = cv[3];
        bg_uniforms[4] = mr.bg_center.x;
        bg_uniforms[5] = mr.bg_center.y;
        bg_uniforms[6] = mr.bg_zoom > 0.0f ? mr.bg_zoom : 1.0f;
        bg_uniforms[7] = 0.0f;
        bg_uniforms[8] = mr.vis_origin[mr.bg_floor].x;
        bg_uniforms[9] = mr.vis_origin[mr.bg_floor].y;
        bg_uniforms[10] = mr.vis_cell[mr.bg_floor];
        bg_uniforms[11] = 0.0f;
        bg_uniforms[12] = mr.bg_grid ? 1.0f : 0.0f;
        bg_uniforms[13] = (mr.bg_play || mr.bg_preview) ? 1.0f : 0.0f;
        bg_uniforms[14] = (float)mr.vis_cols[mr.bg_floor];
        bg_uniforms[15] = (float)mr.vis_rows[mr.bg_floor];
        sg_apply_uniforms(0, &(sg_range){ bg_uniforms, sizeof bg_uniforms });
        sg_draw(0, 3, 1);
    }
    if (mr.ref_view.id) {
        sg_apply_pipeline(mr.ref_pip);
        sg_apply_bindings(&(sg_bindings){
            .views[0] = mr.ref_view,
            .samplers[0] = mr.vis_smp,
        });
        float ru[12] = { cv[0], cv[1], cv[2], cv[3],
                         mr.bg_center.x, mr.bg_center.y, mr.bg_zoom, 0.0f,
                         -1280.0f / 3.0f, -1200.0f / 3.0f,
                         2800.0f / 3.0f, 2350.0f / 3.0f };
        sg_apply_uniforms(0, &(sg_range){ ru, sizeof ru });
        sg_draw(0, 3, 1);
    }
    if (mr.room_end > 0 && mr.dist_ready[mr.bg_floor]) {
        sg_apply_pipeline(mr.room_pip);
        sg_apply_bindings(&(sg_bindings){
            .vertex_buffers[0] = mr.vbuf,
            .views[0] = mr.vis_view[mr.bg_floor],
            .views[1] = mr.dist_view[mr.bg_floor],
            .samplers[0] = mr.vis_smp,
        });
        sg_apply_uniforms(0, &(sg_range){ bg_uniforms, sizeof bg_uniforms });
        sg_draw(0, mr.room_end, 1);
    }
    sg_apply_pipeline(mr.pip);
    sg_apply_bindings(&(sg_bindings){
        .vertex_buffers[0] = mr.vbuf,
        .views[0] = mr.bg_valid && mr.vis_view[mr.bg_floor].id
                        ? mr.vis_view[mr.bg_floor]
                        : mr.fallback_view,
        .samplers[0] = mr.vis_smp,
    });
    if (mr.bg_valid) {
        sg_apply_uniforms(0, &(sg_range){ bg_uniforms, sizeof bg_uniforms });
    } else {
        float u[16] = { cv[0], cv[1], cv[2], cv[3],
                        0.0f, 0.0f, 1.0f, 0.0f,
                        0.0f, 0.0f, 8.0f, 0.0f,
                        0.0f, 0.0f, 1.0f, 1.0f };
        sg_apply_uniforms(0, &(sg_range){ u, sizeof u });
    }
    if (mr.room_end > 0) {
        if (mr.count > mr.room_end) {
            sg_draw(mr.room_end, mr.count - mr.room_end, 1);
        }
    } else {
        sg_draw(0, mr.count, 1);
    }
    if (mr.player_valid) {
        float u[12] = { cv[0], cv[1], cv[2], cv[3],
                        mr.player_x, mr.player_y, mr.player_size,
                        mr.player_heading,
                        mr.player_x, mr.player_y, mr.player_size,
                        mr.player_heading };
        u[8] = 1.0f;
        u[9] = 0.0f;
        u[10] = 0.0f;
        u[11] = 0.0f;
        sg_apply_pipeline(mr.glow_pip);
        sg_apply_uniforms(0, &(sg_range){ u, sizeof u });
        sg_draw(0, 3, 1);
        u[8] = 0.0f;
        sg_apply_pipeline(mr.player_pip);
        sg_apply_uniforms(0, &(sg_range){ u, sizeof u });
        sg_draw(0, 3, 1);
    }
}

void map_render_shutdown(void) {
    if (!mr.valid) return;
    sg_destroy_buffer(mr.staging);
    sg_destroy_buffer(mr.vbuf);
    sg_destroy_pipeline(mr.pip);
    for (int i = 0; i < 3; i++) {
        if (mr.vis_view[i].id) sg_destroy_view(mr.vis_view[i]);
        if (mr.vis_img[i].id) sg_destroy_image(mr.vis_img[i]);
    }
    if (mr.fallback_view.id) sg_destroy_view(mr.fallback_view);
    if (mr.fallback_img.id) sg_destroy_image(mr.fallback_img);
    sg_destroy_sampler(mr.vis_smp);
    for (int i = 0; i < 3; i++) {
        if (mr.dist_view[i].id) sg_destroy_view(mr.dist_view[i]);
        if (mr.dist_img[i].id) sg_destroy_image(mr.dist_img[i]);
    }
    if (mr.ref_view.id) sg_destroy_view(mr.ref_view);
    if (mr.ref_img.id) sg_destroy_image(mr.ref_img);
    sg_destroy_pipeline(mr.ref_pip);
    sg_destroy_shader(mr.ref_shader);
    sg_destroy_pipeline(mr.room_pip);
    sg_destroy_shader(mr.room_shader);
    sg_destroy_pipeline(mr.glow_pip);
    sg_destroy_pipeline(mr.player_pip);
    sg_destroy_shader(mr.player_shader);
    sg_destroy_pipeline(mr.bg_pip);
    sg_destroy_shader(mr.bg_shader);
    sg_destroy_shader(mr.shader);
    memset(&mr, 0, sizeof mr);
}
