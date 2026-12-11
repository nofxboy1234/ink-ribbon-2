#include "level.h"

#include <errno.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ORTHO_EPS 0.001f
#define LOAD_LINE_MAX 16384

static void set_error(LevelError* err, const char* fmt, ...) {
    if (!err) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err->message, sizeof err->message, fmt, ap);
    va_end(ap);
}

static bool fail_line(LevelError* err, int line, const char* fmt, ...) {
    if (err) {
        char message[200];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(message, sizeof message, fmt, ap);
        va_end(ap);
        snprintf(err->message, sizeof err->message, "line %d: %s", line, message);
    }
    return false;
}

static bool wall_ok(Vec2 a, Vec2 b) {
    float dx = fabsf(b.x - a.x);
    float dy = fabsf(b.y - a.y);
    if (dx <= ORTHO_EPS && dy <= ORTHO_EPS) return false;
    return dx <= ORTHO_EPS || dy <= ORTHO_EPS;
}

/* 0 slides a vertical wall on x, 1 slides a horizontal wall on y. */
static int wall_slide_axis(const Wall* wall) {
    float dx = fabsf(wall->b.x - wall->a.x);
    float dy = fabsf(wall->b.y - wall->a.y);
    if (dy <= ORTHO_EPS && dx > ORTHO_EPS) return 1;
    if (dx <= ORTHO_EPS && dy > ORTHO_EPS) return 0;
    return -1;
}

static int shape_index_by_id(const Level* level, ShapeId id) {
    if (id == 0) return -1;
    for (int i = 0; i < level->shape_count; i++) {
        if (level->shapes[i].id == id) return i;
    }
    return -1;
}

static void remove_shape_at(Level* level, int shape_index) {
    memmove(&level->shapes[shape_index], &level->shapes[shape_index + 1],
            (size_t)(level->shape_count - shape_index - 1) * sizeof(Shape));
    level->shape_count--;
}

static void remove_wall_at(Level* level, int wall_index) {
    WallId id = level->walls[wall_index].id;
    memmove(&level->walls[wall_index], &level->walls[wall_index + 1],
            (size_t)(level->wall_count - wall_index - 1) * sizeof(Wall));
    level->wall_count--;

    int keep = 0;
    for (int i = 0; i < level->door_count; i++) {
        if (level->doors[i].wall == id) continue;
        if (keep != i) level->doors[keep] = level->doors[i];
        keep++;
    }
    level->door_count = keep;
}

static int append_wall(Level* level, ShapeId shape, Vec2 a, Vec2 b) {
    if (level->wall_count >= LEVEL_MAX_WALLS) return -1;
    if (!wall_ok(a, b)) return -1;

    int index = level->wall_count++;
    level->walls[index] = (Wall){ level->next_wall_id++, shape, a, b, false, false };
    return index;
}

static bool shape_has_walls(const Level* level, ShapeId id) {
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].shape == id) return true;
    }
    return false;
}

/* Walks the shape's walls in insertion order, choosing each wall's start so the
   chain stays connected. Writes one start point per wall when out is non-NULL. */
static int shape_loop(const Level* level, ShapeId id, Vec2* out, int cap) {
    int indices[LEVEL_MAX_WALLS];
    int count = 0;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].shape == id) indices[count++] = i;
    }
    if (count < 3) return -1;

    const Wall* first = &level->walls[indices[0]];
    Vec2 start = first->a;
    Vec2 far = first->b;
    if (out && cap > 0) out[0] = start;

    for (int i = 1; i < count; i++) {
        const Wall* wall = &level->walls[indices[i]];
        Vec2 near;
        if (v2_equal(wall->a, far, ORTHO_EPS)) {
            near = wall->a;
            far = wall->b;
        } else if (v2_equal(wall->b, far, ORTHO_EPS)) {
            near = wall->b;
            far = wall->a;
        } else {
            return -1;
        }
        if (out && i < cap) out[i] = near;
    }
    if (!v2_equal(far, start, ORTHO_EPS)) return -1;
    return count;
}

static int clamp_steps(int steps) {
    if (steps < STAIR_MIN_STEPS) return STAIR_MIN_STEPS;
    if (steps > STAIR_MAX_STEPS) return STAIR_MAX_STEPS;
    return steps;
}

/* A stair footprint must be finite and at least STAIR_MIN_SIZE on both axes.
   Everything that accepts a Rect from outside the model checks this. */
static bool stairs_footprint_ok(Rect rect) {
    if (!isfinite(rect.min.x) || !isfinite(rect.min.y) ||
        !isfinite(rect.max.x) || !isfinite(rect.max.y)) {
        return false;
    }
    return rect.max.x - rect.min.x >= STAIR_MIN_SIZE &&
           rect.max.y - rect.min.y >= STAIR_MIN_SIZE;
}

static bool teleport_rect_ok(Rect rect) {
    if (!isfinite(rect.min.x) || !isfinite(rect.min.y) ||
        !isfinite(rect.max.x) || !isfinite(rect.max.y)) {
        return false;
    }
    return rect.max.x - rect.min.x >= TELEPORT_MIN_SIZE &&
           rect.max.y - rect.min.y >= TELEPORT_MIN_SIZE;
}

static bool stair_flight_rect_ok(Rect rect) {
    if (!isfinite(rect.min.x) || !isfinite(rect.min.y) ||
        !isfinite(rect.max.x) || !isfinite(rect.max.y)) {
        return false;
    }
    return rect.max.x - rect.min.x >= STAIR_FLIGHT_MIN_SIZE &&
           rect.max.y - rect.min.y >= STAIR_FLIGHT_MIN_SIZE;
}

/* A flight links one floor state to another. A mid endpoint belongs to the
   half landing between its floor and the next floor up, so it may only move
   between that floor and its immediate upper neighbour. */
static bool stair_flight_ok(int from_floor, bool from_mid, int to_floor,
                            bool to_mid, StairFlightDir dir, Rect entry,
                            Vec2 exit) {
    if (from_floor < 0 || from_floor >= LEVEL_MAX_FLOORS ||
        to_floor < 0 || to_floor >= LEVEL_MAX_FLOORS) {
        return false;
    }
    if (from_floor == to_floor && from_mid == to_mid) return false;
    if (from_mid && to_mid) return false;
    if (from_mid && from_floor + 1 >= LEVEL_MAX_FLOORS) return false;
    if (to_mid && to_floor + 1 >= LEVEL_MAX_FLOORS) return false;
    if (!from_mid && !to_mid &&
        (from_floor > to_floor ? from_floor - to_floor : to_floor - from_floor) !=
            1) {
        return false;
    }
    if (from_mid && to_floor != from_floor && to_floor != from_floor + 1) {
        return false;
    }
    if (to_mid && from_floor != to_floor && from_floor != to_floor + 1) {
        return false;
    }
    if (dir < STAIR_FLIGHT_NORTH || dir > STAIR_FLIGHT_WEST) return false;
    if (!stair_flight_rect_ok(entry)) return false;
    if (!isfinite(exit.x) || !isfinite(exit.y)) return false;
    return true;
}

static void copy_label_text(char* dst, const char* src) {
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= LEVEL_LABEL_LEN) n = LEVEL_LABEL_LEN - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void sanitize_label(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
    }
    dst[i] = '\0';
}

static void rect_grow(Rect* r, bool* has, Vec2 p) {
    if (!*has) {
        r->min = p;
        r->max = p;
        *has = true;
        return;
    }
    if (p.x < r->min.x) r->min.x = p.x;
    if (p.y < r->min.y) r->min.y = p.y;
    if (p.x > r->max.x) r->max.x = p.x;
    if (p.y > r->max.y) r->max.y = p.y;
}

static char* next_token(char** save) {
    return strtok_r(NULL, " \t\r\n", save);
}

static bool parse_float(const char* s, float* out) {
    char* end = NULL;
    errno = 0;
    float v = strtof(s, &end);
    if (end == s || *end != '\0' || !isfinite(v)) return false;
    *out = v;
    return true;
}

static bool parse_uint(const char* s, uint32_t* out) {
    if (s[0] == '-') return false;
    char* end = NULL;
    errno = 0;
    unsigned long v = strtoul(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE || v > UINT32_MAX) return false;
    *out = (uint32_t)v;
    return true;
}

static bool parse_int(const char* s, int* out) {
    char* end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static bool read_float(char** save, float* out) {
    char* tok = next_token(save);
    return tok && parse_float(tok, out);
}

static bool read_uint(char** save, uint32_t* out) {
    char* tok = next_token(save);
    return tok && parse_uint(tok, out);
}

static bool read_int(char** save, int* out) {
    char* tok = next_token(save);
    return tok && parse_int(tok, out);
}

void level_init(Level* level) {
    memset(level, 0, sizeof *level);
    level->next_wall_id = 1;
    level->next_shape_id = 1;
    level->player_z = 0.0f;
    level->player_z_set = false;
    level->onion.floor_index = -1;
    level->onion.floor_alpha = 0.25f;
    level->onion.image_alpha = 0.35f;
    level->onion.image_scale = 1.0f;
    level->onion.image_show = true;
}

bool level_is_empty(const Level* level) {
    return level->wall_count == 0 && level->door_count == 0 &&
           level->label_count == 0 && level->stairs_count == 0 &&
           level->teleport_count == 0 && level->stair_flight_count == 0 &&
           level->stairwell_count == 0 && !level->player_present;
}

Rect level_bounds(const Level* level) {
    Rect r = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    bool has = false;

    for (int i = 0; i < level->wall_count; i++) {
        rect_grow(&r, &has, level->walls[i].a);
        rect_grow(&r, &has, level->walls[i].b);
    }
    for (int i = 0; i < level->label_count; i++) {
        const Label* label = &level->labels[i];
        Vec2 extent = {
            label->size * 0.6f * (float)strlen(label->text),
            label->size,
        };
        rect_grow(&r, &has, label->pos);
        rect_grow(&r, &has, v2_add(label->pos, extent));
    }
    for (int i = 0; i < level->stairs_count; i++) {
        Rect sr = level_stairs_rect(&level->stairs[i]);
        rect_grow(&r, &has, sr.min);
        rect_grow(&r, &has, sr.max);
    }
    for (int i = 0; i < level->teleport_count; i++) {
        rect_grow(&r, &has, level->teleports[i].rect.min);
        rect_grow(&r, &has, level->teleports[i].rect.max);
    }
    for (int i = 0; i < level->stair_flight_count; i++) {
        rect_grow(&r, &has, level->stair_flights[i].entry.min);
        rect_grow(&r, &has, level->stair_flights[i].entry.max);
        rect_grow(&r, &has, level->stair_flights[i].exit);
    }
    for (int i = 0; i < level->stairwell_count; i++) {
        const Stairwell* sw = &level->stairwells[i];
        for (int k = 0; k < sw->flight_count; k++) {
            rect_grow(&r, &has, sw->flights[k].rect.min);
            rect_grow(&r, &has, sw->flights[k].rect.max);
        }
        for (int k = 0; k < sw->landing_count; k++) {
            rect_grow(&r, &has, sw->landings[k].rect.min);
            rect_grow(&r, &has, sw->landings[k].rect.max);
        }
    }
    if (level->player_present) {
        rect_grow(&r, &has, level->player_pos);
    }
    return r;
}

int level_wall_solid_spans_ex(const Level* level, WallId wall_id, float radius,
                              bool include_hidden, float* t0, float* t1,
                              int max) {
    if (!level || !t0 || !t1 || max <= 0) return 0;
    const Wall* wall = level_wall_by_id_const(level, wall_id);
    if (!wall) return 0;
    float len = wall_length(wall);
    if (len <= 0.0001f) return 0;
    float pad = radius / len;
    float holes[LEVEL_MAX_DOORS * 2];
    int hole_count = 0;
    bool vertical = wall_is_vertical(wall);
    for (int i = 0; i < level->door_count; i++) {
        const Door* d = &level->doors[i];
        if (d->hidden && !include_hidden) continue;
        const Wall* host = level_wall_by_id_const(level, d->wall);
        if (!host) continue;
        if (wall_is_vertical(host) != vertical) continue;
        Vec2 center = level_door_center(level, d);
        float t = point_segment_t(center, wall->a, wall->b);
        Vec2 on = segment_point(wall->a, wall->b, t);
        if (v2_dist(center, on) > 0.5f) continue;
        float half = d->width * 0.5f / len;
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

int level_wall_solid_spans(const Level* level, WallId wall_id, float* t0,
                           float* t1, int max) {
    return level_wall_solid_spans_ex(level, wall_id, 0.0f, false, t0, t1, max);
}

int level_add_wall(Level* level, Vec2 a, Vec2 b) {
    if (level->wall_count >= LEVEL_MAX_WALLS) return -1;
    if (level->shape_count >= LEVEL_MAX_SHAPES) return -1;
    if (!wall_ok(a, b)) return -1;

    ShapeId shape = level_add_shape(level);
    if (shape == 0) return -1;
    return append_wall(level, shape, a, b);
}

ShapeId level_add_shape(Level* level) {
    if (level->shape_count >= LEVEL_MAX_SHAPES) return 0;

    ShapeId id = level->next_shape_id++;
    level->shapes[level->shape_count++] = (Shape){ id, false };
    return id;
}

Shape* level_shape_by_id(Level* level, ShapeId id) {
    int index = shape_index_by_id(level, id);
    return index < 0 ? NULL : &level->shapes[index];
}

const Shape* level_shape_by_id_const(const Level* level, ShapeId id) {
    int index = shape_index_by_id(level, id);
    return index < 0 ? NULL : &level->shapes[index];
}

int level_add_wall_to_shape(Level* level, ShapeId shape, Vec2 a, Vec2 b) {
    if (!level_shape_by_id(level, shape)) return -1;
    return append_wall(level, shape, a, b);
}

bool level_close_shape(Level* level, ShapeId id) {
    Shape* shape = level_shape_by_id(level, id);
    if (!shape) return false;
    if (shape_loop(level, id, NULL, 0) < 3) return false;
    shape->closed = true;
    return true;
}

ShapeId level_add_rect_shape(Level* level, Rect rect) {
    if (!level) return 0;
    if (!isfinite(rect.min.x) || !isfinite(rect.min.y) ||
        !isfinite(rect.max.x) || !isfinite(rect.max.y)) {
        return 0;
    }
    if (!(rect.max.x > rect.min.x) || !(rect.max.y > rect.min.y)) return 0;
    if (level->wall_count + 4 > LEVEL_MAX_WALLS) return 0;

    Vec2 pts[4] = {
        rect.min,
        v2(rect.max.x, rect.min.y),
        rect.max,
        v2(rect.min.x, rect.max.y),
    };
    ShapeId id = level_add_shape(level);
    if (id == 0) return 0;
    for (int i = 0; i < 4; i++) {
        if (level_add_wall_to_shape(level, id, pts[i], pts[(i + 1) % 4]) < 0) {
            level_delete_shape(level, id);
            return 0;
        }
    }
    if (!level_close_shape(level, id)) {
        level_delete_shape(level, id);
        return 0;
    }
    return id;
}

int level_shape_wall_indices(const Level* level, ShapeId id, int* out, int cap) {
    if (!level || !level_shape_by_id_const(level, id)) return -1;
    if (cap <= 0) return 0;

    int total = 0;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].shape != id) continue;
        if (out && total < cap) out[total] = i;
        total++;
    }
    return total < cap ? total : cap;
}

int level_shape_polygon(const Level* level, ShapeId id, Vec2* out, int cap) {
    const Shape* shape = level_shape_by_id_const(level, id);
    if (!shape || !shape->closed || !out || cap <= 0) return -1;

    int count = shape_loop(level, id, NULL, 0);
    if (count < 3 || cap < count) return -1;
    return shape_loop(level, id, out, cap);
}

int level_shape_loop_polygon(const Level* level, ShapeId id, Vec2* out,
                             int cap) {
    if (!level || !out || cap <= 0) return -1;
    int count = shape_loop(level, id, NULL, 0);
    if (count < 3 || cap < count) return -1;
    return shape_loop(level, id, out, cap);
}

/* ---- Orthogonal rectangle union --------------------------------------- */

#define UNION_MAX_LINES (LEVEL_MAX_WALLS + 4)

/* The shape's area plus an optional rectangle, cut into cells by every x and
   y coordinate in the geometry. A cell is wholly inside or outside, so its
   occupancy is exact and the union boundary needs no clipping code. */
typedef struct {
    float xs[UNION_MAX_LINES];
    float ys[UNION_MAX_LINES];
    int nx, ny;
    unsigned char* cell;
} CellMap;

typedef struct {
    Vec2 a, b;
} Edge;

static int cmp_float(const void* pa, const void* pb) {
    float a = *(const float*)pa;
    float b = *(const float*)pb;
    return (a > b) - (a < b);
}

static int unique_sorted(float* values, int count) {
    qsort(values, (size_t)count, sizeof values[0], cmp_float);
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (kept > 0 && fabsf(values[i] - values[kept - 1]) <= ORTHO_EPS) continue;
        values[kept++] = values[i];
    }
    return kept;
}

static void cell_map_free(CellMap* map) {
    free(map->cell);
    map->cell = NULL;
}

static bool cell_map_build(CellMap* map, const Vec2* polygon, int count,
                           const Rect* extra) {
    memset(map, 0, sizeof *map);
    if (!polygon || count < 3 || count > LEVEL_MAX_WALLS) return false;

    int nx = 0;
    int ny = 0;
    for (int i = 0; i < count; i++) {
        map->xs[nx++] = polygon[i].x;
        map->ys[ny++] = polygon[i].y;
    }
    if (extra) {
        map->xs[nx++] = extra->min.x;
        map->xs[nx++] = extra->max.x;
        map->ys[ny++] = extra->min.y;
        map->ys[ny++] = extra->max.y;
    }
    map->nx = unique_sorted(map->xs, nx);
    map->ny = unique_sorted(map->ys, ny);
    if (map->nx < 2 || map->ny < 2) return false;

    int cw = map->nx - 1;
    int ch = map->ny - 1;
    size_t cells = (size_t)cw * (size_t)ch;
    if (cells > (1u << 20)) return false;
    map->cell = calloc(cells, 1);
    if (!map->cell) return false;

    for (int j = 0; j < ch; j++) {
        for (int i = 0; i < cw; i++) {
            Vec2 center = v2((map->xs[i] + map->xs[i + 1]) * 0.5f,
                             (map->ys[j] + map->ys[j + 1]) * 0.5f);
            bool inside = point_in_polygon(polygon, count, center);
            if (!inside && extra && rect_contains(*extra, center)) inside = true;
            if (inside) map->cell[i + j * cw] = 1;
        }
    }
    return true;
}

/* Every occupied cell must be reachable from the first one by sharing a side.
   A rectangle that only touches a corner fails this, so it starts a new shape
   instead of producing a boundary that touches itself. */
static bool cell_map_connected(const CellMap* map) {
    int cw = map->nx - 1;
    int ch = map->ny - 1;
    size_t total = (size_t)cw * (size_t)ch;
    int first = -1;
    for (size_t i = 0; i < total; i++) {
        if (map->cell[i]) {
            first = (int)i;
            break;
        }
    }
    if (first < 0) return false;

    unsigned char* seen = calloc(total, 1);
    int* stack = malloc(total * sizeof(int));
    if (!seen || !stack) {
        free(seen);
        free(stack);
        return false;
    }
    int top = 0;
    stack[top++] = first;
    seen[first] = 1;
    while (top > 0) {
        int index = stack[--top];
        int x = index % cw;
        int y = index / cw;
        static const int dx[4] = { 1, -1, 0, 0 };
        static const int dy[4] = { 0, 0, 1, -1 };
        for (int k = 0; k < 4; k++) {
            int sx = x + dx[k];
            int sy = y + dy[k];
            if (sx < 0 || sy < 0 || sx >= cw || sy >= ch) continue;
            int next = sx + sy * cw;
            if (!map->cell[next] || seen[next]) continue;
            seen[next] = 1;
            stack[top++] = next;
        }
    }
    bool connected = true;
    for (size_t i = 0; i < total; i++) {
        if (map->cell[i] && !seen[i]) {
            connected = false;
            break;
        }
    }
    free(seen);
    free(stack);
    return connected;
}

/* Boundary runs with the inside on one fixed side, so the edges chain into a
   loop. Consecutive unit edges on the same line merge into one wall, which is
   what removes interior lines and doubled walls. */
static int boundary_edges(const CellMap* map, Edge* out, int cap) {
    int cw = map->nx - 1;
    int ch = map->ny - 1;
    int n = 0;

    for (int i = 0; i < map->nx; i++) {
        for (int j = 0; j < ch;) {
            int left = i > 0 ? map->cell[(i - 1) + j * cw] : 0;
            int right = i < cw ? map->cell[i + j * cw] : 0;
            if (left == right) {
                j++;
                continue;
            }
            bool down = right != 0;
            int j0 = j;
            while (j < ch) {
                left = i > 0 ? map->cell[(i - 1) + j * cw] : 0;
                right = i < cw ? map->cell[i + j * cw] : 0;
                if (left == right || (right != 0) != down) break;
                j++;
            }
            if (n >= cap) return -1;
            out[n++] = (Edge){ v2(map->xs[i], map->ys[down ? j0 : j]),
                               v2(map->xs[i], map->ys[down ? j : j0]) };
        }
    }

    for (int j = 0; j < map->ny; j++) {
        for (int i = 0; i < cw;) {
            int below = j < ch ? map->cell[i + j * cw] : 0;
            int above = j > 0 ? map->cell[i + (j - 1) * cw] : 0;
            if (below == above) {
                i++;
                continue;
            }
            bool leftward = below != 0;
            int i0 = i;
            while (i < cw) {
                below = j < ch ? map->cell[i + j * cw] : 0;
                above = j > 0 ? map->cell[i + (j - 1) * cw] : 0;
                if (below == above || (below != 0) != leftward) break;
                i++;
            }
            if (n >= cap) return -1;
            out[n++] = (Edge){ v2(map->xs[leftward ? i : i0], map->ys[j]),
                               v2(map->xs[leftward ? i0 : i], map->ys[j]) };
        }
    }
    return n;
}

static int order_loop(const Edge* edges, int count, Vec2* out, int cap) {
    if (count < 3 || count > cap || count > LEVEL_MAX_WALLS) return -1;
    bool used[LEVEL_MAX_WALLS] = { false };
    Vec2 start = edges[0].a;
    Vec2 cursor = start;
    int n = 0;
    int hint = 0;
    for (int step = 0; step < count; step++) {
        int pick = -1;
        for (int k = 0; k < count; k++) {
            int index = (hint + k) % count;
            if (!used[index] && v2_equal(edges[index].a, cursor, ORTHO_EPS)) {
                pick = index;
                break;
            }
        }
        if (pick < 0) return -1;
        used[pick] = true;
        out[n++] = edges[pick].a;
        cursor = edges[pick].b;
        hint = pick + 1;
    }
    if (!v2_equal(cursor, start, ORTHO_EPS)) return -1;
    return n;
}

LevelUnion level_union_rect(Level* level, ShapeId shape, Rect rect,
                            int* doors_dropped) {
    if (doors_dropped) *doors_dropped = 0;
    if (!level || !isfinite(rect.min.x) || !isfinite(rect.min.y) ||
        !isfinite(rect.max.x) || !isfinite(rect.max.y) ||
        !(rect.max.x > rect.min.x) || !(rect.max.y > rect.min.y)) {
        return LEVEL_UNION_INVALID;
    }
    const Shape* record = level_shape_by_id_const(level, shape);
    if (!record || !record->closed) return LEVEL_UNION_INVALID;

    Vec2 polygon[LEVEL_MAX_WALLS];
    int count = level_shape_polygon(level, shape, polygon, LEVEL_MAX_WALLS);
    if (count < 3) return LEVEL_UNION_INVALID;

    CellMap map;
    if (!cell_map_build(&map, polygon, count, &rect)) return LEVEL_UNION_INVALID;
    bool connected = cell_map_connected(&map);
    if (!connected) {
        cell_map_free(&map);
        return LEVEL_UNION_DISJOINT;
    }

    Edge edges[LEVEL_MAX_WALLS];
    int edge_count = boundary_edges(&map, edges, LEVEL_MAX_WALLS);
    cell_map_free(&map);
    if (edge_count < 4) return LEVEL_UNION_INVALID;

    Vec2 loop[LEVEL_MAX_WALLS];
    int walls = order_loop(edges, edge_count, loop, LEVEL_MAX_WALLS);
    if (walls < 4) return LEVEL_UNION_INVALID;
    for (int i = 0; i < walls; i++) {
        if (!wall_ok(loop[i], loop[(i + 1) % walls])) return LEVEL_UNION_INVALID;
    }

    int old_walls = 0;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].shape == shape) old_walls++;
    }
    if (level->wall_count - old_walls + walls > LEVEL_MAX_WALLS) {
        return LEVEL_UNION_INVALID;
    }

    /* A door keeps its world centre when the union keeps its wall. A door on
       a wall that becomes interior has no wall left to hang on and is dropped. */
    typedef struct {
        Vec2 center;
        float width;
        bool vertical;
    } SavedDoor;
    SavedDoor saved[LEVEL_MAX_DOORS];
    int saved_count = 0;
    for (int i = 0; i < level->door_count; i++) {
        const Door* door = &level->doors[i];
        const Wall* host = level_wall_by_id_const(level, door->wall);
        if (!host || host->shape != shape) continue;
        saved[saved_count].center = level_door_center(level, door);
        saved[saved_count].width = door->width;
        saved[saved_count].vertical = wall_is_vertical(host);
        saved_count++;
    }

    for (int i = level->wall_count - 1; i >= 0; i--) {
        if (level->walls[i].shape == shape) remove_wall_at(level, i);
    }
    for (int i = 0; i < walls; i++) {
        level_add_wall_to_shape(level, shape, loop[i], loop[(i + 1) % walls]);
    }
    Shape* replacement = level_shape_by_id(level, shape);
    if (replacement) replacement->closed = true;

    int dropped = 0;
    for (int i = 0; i < saved_count; i++) {
        int best = -1;
        float best_dist = DOOR_THICKNESS + ORTHO_EPS;
        for (int w = 0; w < level->wall_count; w++) {
            const Wall* wall = &level->walls[w];
            if (wall->shape != shape) continue;
            if (wall_is_vertical(wall) != saved[i].vertical) continue;
            float d = point_segment_dist(saved[i].center, wall->a, wall->b);
            if (d < best_dist) {
                best_dist = d;
                best = w;
            }
        }
        if (best < 0) {
            dropped++;
            continue;
        }
        const Wall* wall = &level->walls[best];
        float t = point_segment_t(saved[i].center, wall->a, wall->b);
        if (level_add_door(level, wall->id, t, saved[i].width) < 0) dropped++;
    }
    if (doors_dropped) *doors_dropped = dropped;
    return LEVEL_UNION_OK;
}

int level_shape_at(const Level* level, Vec2 p) {
    if (!level) return -1;

    Vec2 polygon[LEVEL_MAX_WALLS];
    int best = -1;
    float best_area = INFINITY;
    for (int i = 0; i < level->shape_count; i++) {
        const Shape* shape = &level->shapes[i];
        if (!shape->closed) continue;
        int count = level_shape_polygon(level, shape->id, polygon,
                                        LEVEL_MAX_WALLS);
        if (count < 3 || !point_in_polygon(polygon, count, p)) continue;

        float area = polygon_area(polygon, count);
        /* The newest outline wins a tie, matching draw order: a filled shape
           painted over an identical wall outline must be the click target. */
        if (area <= best_area) {
            best_area = area;
            best = i;
        }
    }
    return best;
}

bool level_delete_wall(Level* level, int wall_index) {
    if (wall_index < 0 || wall_index >= level->wall_count) return false;
    ShapeId shape = level->walls[wall_index].shape;
    remove_wall_at(level, wall_index);

    if (shape == 0) return true;
    Shape* record = level_shape_by_id(level, shape);
    if (!record) return true;
    if (!shape_has_walls(level, shape)) {
        remove_shape_at(level, shape_index_by_id(level, shape));
        return true;
    }
    /* Removing an edge can break the loop. A closed shape that no longer
       closes would save a file the loader rejects, so reopen it. */
    if (record->closed && shape_loop(level, shape, NULL, 0) < 3) {
        record->closed = false;
    }
    return true;
}

bool level_cut_wall_span(Level* level, int wall_index, float t0, float t1,
                         int* dropped_doors) {
    if (dropped_doors) *dropped_doors = 0;
    if (!level || wall_index < 0 || wall_index >= level->wall_count) return false;
    if (!isfinite(t0) || !isfinite(t1)) return false;

    if (t0 > t1) {
        float swap = t0;
        t0 = t1;
        t1 = swap;
    }
    t0 = clampf(t0, 0.0f, 1.0f);
    t1 = clampf(t1, 0.0f, 1.0f);
    if (t1 - t0 < 1e-3f) return false;

    const Wall orig = level->walls[wall_index];
    float len = wall_length(&orig);
    /* A cut that leaves a piece too short to be a wall would break the model's
       own invariant, so it is rejected whole rather than stored as a stub. */
    if (t0 > 0.0f && t0 * len < ORTHO_EPS) return false;
    if (t1 < 1.0f && (1.0f - t1) * len < ORTHO_EPS) return false;
    if (t1 < 1.0f && level->wall_count >= LEVEL_MAX_WALLS) return false;

    Vec2 p0 = segment_point(orig.a, orig.b, t0);
    Vec2 p1 = segment_point(orig.a, orig.b, t1);

    /* Append the far piece before touching the old wall, so a rejected append
       leaves the level exactly as it was. */
    WallId tail_id = 0;
    if (t1 < 1.0f) {
        int tail = append_wall(level, orig.shape, p1, orig.b);
        if (tail < 0) return false;
        tail_id = level->walls[tail].id;
    }

    /* Redistribute the old wall's doors by centre. Inside the span means gone.
       Beyond t1 moves to the new wall. Before t0 stays on the shortened wall.
       A door with no surviving wall on its side goes too. */
    int keep = 0;
    int dropped = 0;
    for (int i = 0; i < level->door_count; i++) {
        Door door = level->doors[i];
        if (door.wall == orig.id) {
            if (door.t > t0 && door.t < t1) {
                dropped++;
                continue;
            }
            if (door.t >= t1) {
                if (tail_id == 0) {
                    dropped++;
                    continue;
                }
                door.wall = tail_id;
                door.t = (door.t - t1) / (1.0f - t1);
            } else {
                if (t0 <= 0.0f) {
                    dropped++;
                    continue;
                }
                door.t = door.t / t0;
            }
        }
        level->doors[keep] = door;
        keep++;
    }
    level->door_count = keep;

    if (t0 > 0.0f) {
        level->walls[wall_index].b = p0;
    } else {
        level_delete_wall(level, wall_index);
    }

    if (dropped_doors) *dropped_doors = dropped;
    return true;
}

bool level_delete_shape(Level* level, ShapeId id) {
    int index = shape_index_by_id(level, id);
    if (index < 0) return false;

    int keep = 0;
    for (int i = 0; i < level->door_count; i++) {
        int wall_index = level_find_wall_index(level, level->doors[i].wall);
        bool hosted = wall_index >= 0 &&
                      level->walls[wall_index].shape == id;
        if (hosted) continue;
        if (keep != i) level->doors[keep] = level->doors[i];
        keep++;
    }
    level->door_count = keep;

    for (int i = level->wall_count - 1; i >= 0; i--) {
        if (level->walls[i].shape == id) remove_wall_at(level, i);
    }
    remove_shape_at(level, index);
    return true;
}

Wall* level_wall_by_id(Level* level, WallId id) {
    if (id == 0) return NULL;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].id == id) return &level->walls[i];
    }
    return NULL;
}

const Wall* level_wall_by_id_const(const Level* level, WallId id) {
    if (id == 0) return NULL;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].id == id) return &level->walls[i];
    }
    return NULL;
}

int level_find_wall_index(const Level* level, WallId id) {
    if (id == 0) return -1;
    for (int i = 0; i < level->wall_count; i++) {
        if (level->walls[i].id == id) return i;
    }
    return -1;
}

bool wall_is_vertical(const Wall* wall) {
    return fabsf(wall->a.x - wall->b.x) <= ORTHO_EPS;
}

int level_nearest_wall(const Level* level, Vec2 p, float max_dist, float* out_t) {
    int best = -1;
    float best_dist = max_dist;
    float best_t = 0.0f;
    for (int i = 0; i < level->wall_count; i++) {
        float t = point_segment_t(p, level->walls[i].a, level->walls[i].b);
        float d = v2_dist(p, segment_point(level->walls[i].a, level->walls[i].b, t));
        if (d <= best_dist) {
            best = i;
            best_dist = d;
            best_t = t;
        }
    }
    if (best < 0) return -1;
    if (out_t) *out_t = best_t;
    return best;
}

/* Coincident endpoints form one vertex group so they move as a unit. */
static int endpoint_group(Vec2* groups, int* count, Vec2 p) {
    for (int i = 0; i < *count; i++) {
        if (v2_equal(groups[i], p, ORTHO_EPS)) return i;
    }
    groups[*count] = p;
    return (*count)++;
}

bool level_slide_edges(Level* level, const bool* selected, int count, Vec2 delta,
                       float min_len) {
    if (!level || !selected) return false;
    if (count < 0 || count > level->wall_count) return false;
    if (!isfinite(delta.x) || !isfinite(delta.y)) return false;
    if (delta.x == 0.0f && delta.y == 0.0f) return false;

    Vec2 group_pos[LEVEL_MAX_WALLS * 2];
    bool group_x[LEVEL_MAX_WALLS * 2] = { false };
    bool group_y[LEVEL_MAX_WALLS * 2] = { false };
    int a_group[LEVEL_MAX_WALLS];
    int b_group[LEVEL_MAX_WALLS];
    int group_count = 0;
    for (int i = 0; i < level->wall_count; i++) {
        a_group[i] = endpoint_group(group_pos, &group_count, level->walls[i].a);
        b_group[i] = endpoint_group(group_pos, &group_count, level->walls[i].b);
    }

    bool move_x = false;
    bool move_y = false;
    for (int i = 0; i < count; i++) {
        if (!selected[i]) continue;
        int axis = wall_slide_axis(&level->walls[i]);
        if (axis == 0) {
            group_x[a_group[i]] = true;
            group_x[b_group[i]] = true;
            move_x = true;
        } else if (axis == 1) {
            group_y[a_group[i]] = true;
            group_y[b_group[i]] = true;
            move_y = true;
        }
    }
    if (!move_x && !move_y) return false;

    float keep = fmaxf(min_len, ORTHO_EPS);
    float lo_x = -INFINITY;
    float hi_x = INFINITY;
    float lo_y = -INFINITY;
    float hi_y = INFINITY;

    for (int i = 0; i < level->wall_count; i++) {
        const Wall* wall = &level->walls[i];
        if (group_x[a_group[i]] != group_x[b_group[i]]) {
            Vec2 fixed = group_x[a_group[i]] ? wall->b : wall->a;
            Vec2 moving = group_x[a_group[i]] ? wall->a : wall->b;
            float along = moving.x - fixed.x;
            float across = moving.y - fixed.y;
            if (fabsf(across) > ORTHO_EPS || fabsf(along) <= ORTHO_EPS) {
                lo_x = fmaxf(lo_x, 0.0f);
                hi_x = fminf(hi_x, 0.0f);
            } else if (along > 0.0f) {
                lo_x = fmaxf(lo_x, keep - along);
            } else {
                hi_x = fminf(hi_x, -keep - along);
            }
        }
        if (group_y[a_group[i]] != group_y[b_group[i]]) {
            Vec2 fixed = group_y[a_group[i]] ? wall->b : wall->a;
            Vec2 moving = group_y[a_group[i]] ? wall->a : wall->b;
            float along = moving.y - fixed.y;
            float across = moving.x - fixed.x;
            if (fabsf(across) > ORTHO_EPS || fabsf(along) <= ORTHO_EPS) {
                lo_y = fmaxf(lo_y, 0.0f);
                hi_y = fminf(hi_y, 0.0f);
            } else if (along > 0.0f) {
                lo_y = fmaxf(lo_y, keep - along);
            } else {
                hi_y = fminf(hi_y, -keep - along);
            }
        }
    }

    float applied_x = 0.0f;
    float applied_y = 0.0f;
    if (move_x && delta.x != 0.0f && lo_x <= hi_x) {
        applied_x = clampf(delta.x, lo_x, hi_x);
    }
    if (move_y && delta.y != 0.0f && lo_y <= hi_y) {
        applied_y = clampf(delta.y, lo_y, hi_y);
    }
    if (!isfinite(applied_x) || fabsf(applied_x) <= 1e-6f) applied_x = 0.0f;
    if (!isfinite(applied_y) || fabsf(applied_y) <= 1e-6f) applied_y = 0.0f;
    if (applied_x != 0.0f &&
        (applied_x > 0.0f) != (delta.x > 0.0f)) {
        applied_x = 0.0f;
    }
    if (applied_y != 0.0f &&
        (applied_y > 0.0f) != (delta.y > 0.0f)) {
        applied_y = 0.0f;
    }
    if (applied_x == 0.0f && applied_y == 0.0f) return false;

    for (int i = 0; i < level->wall_count; i++) {
        Wall* wall = &level->walls[i];
        if (group_x[a_group[i]]) wall->a.x += applied_x;
        if (group_y[a_group[i]]) wall->a.y += applied_y;
        if (group_x[b_group[i]]) wall->b.x += applied_x;
        if (group_y[b_group[i]]) wall->b.y += applied_y;
    }
    return true;
}

bool level_slide_wall_edge(Level* level, int wall_index, float delta,
                           float min_len) {
    if (!level || wall_index < 0 || wall_index >= level->wall_count) return false;
    if (!isfinite(delta) || delta == 0.0f) return false;

    int axis = wall_slide_axis(&level->walls[wall_index]);
    if (axis < 0) return false;

    bool selected[LEVEL_MAX_WALLS] = { false };
    selected[wall_index] = true;
    Vec2 projected = axis == 1 ? v2(0.0f, delta) : v2(delta, 0.0f);
    return level_slide_edges(level, selected, level->wall_count, projected,
                             min_len);
}

bool level_move_walls(Level* level, const bool* selected, int count, Vec2 delta) {
    if (!level || !selected) return false;
    if (count < 0 || count > level->wall_count) return false;
    if (!isfinite(delta.x) || !isfinite(delta.y)) return false;
    if (delta.x == 0.0f && delta.y == 0.0f) return false;

    bool moved = false;
    for (int i = 0; i < count; i++) {
        if (!selected[i]) continue;
        level->walls[i].a = v2_add(level->walls[i].a, delta);
        level->walls[i].b = v2_add(level->walls[i].b, delta);
        moved = true;
    }
    return moved;
}

/* A vertex is a point where wall endpoints meet, grouped by coordinate because
   the level stores walls, not vertices. Moving one corner marks that vertex and
   then every vertex that must follow: the other end of each wall at a moving
   vertex, on the axis across that wall, and every other wall that shares the
   followed vertex. That keeps each wall orthogonal and the outline connected.
   A chain of collinear walls carries the same coordinate farther. The move is
   rejected whole when any wall would collapse or turn diagonal. */
bool level_move_vertex(Level* level, Vec2 from, Vec2 to) {
    if (!level) return false;
    if (!isfinite(from.x) || !isfinite(from.y) || !isfinite(to.x) ||
        !isfinite(to.y)) {
        return false;
    }
    if (v2_equal(from, to, ORTHO_EPS)) return false;

    Vec2 group_pos[LEVEL_MAX_WALLS * 2];
    bool need_x[LEVEL_MAX_WALLS * 2] = { false };
    bool need_y[LEVEL_MAX_WALLS * 2] = { false };
    int a_group[LEVEL_MAX_WALLS];
    int b_group[LEVEL_MAX_WALLS];
    int group_count = 0;
    int from_group = -1;
    for (int i = 0; i < level->wall_count; i++) {
        a_group[i] = endpoint_group(group_pos, &group_count, level->walls[i].a);
        b_group[i] = endpoint_group(group_pos, &group_count, level->walls[i].b);
        if (from_group < 0 && v2_equal(level->walls[i].a, from, ORTHO_EPS)) {
            from_group = a_group[i];
        }
        if (from_group < 0 && v2_equal(level->walls[i].b, from, ORTHO_EPS)) {
            from_group = b_group[i];
        }
    }
    if (from_group < 0) return false;
    need_x[from_group] = true;
    need_y[from_group] = true;

    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < level->wall_count; i++) {
            int axis = wall_slide_axis(&level->walls[i]);
            if (axis < 0) return false;
            bool* need = axis == 0 ? need_x : need_y;
            int a = a_group[i];
            int b = b_group[i];
            if (need[a] != need[b]) {
                need[a] = need[b] = true;
                changed = true;
            }
        }
    }

    Vec2 delta = v2_sub(to, from);
    Vec2 next_a[LEVEL_MAX_WALLS];
    Vec2 next_b[LEVEL_MAX_WALLS];
    for (int i = 0; i < level->wall_count; i++) {
        int a = a_group[i];
        int b = b_group[i];
        Vec2 na = group_pos[a];
        Vec2 nb = group_pos[b];
        if (need_x[a]) na.x += delta.x;
        if (need_y[a]) na.y += delta.y;
        if (need_x[b]) nb.x += delta.x;
        if (need_y[b]) nb.y += delta.y;
        if (!wall_ok(na, nb)) return false;
        next_a[i] = na;
        next_b[i] = nb;
    }
    for (int i = 0; i < level->wall_count; i++) {
        level->walls[i].a = next_a[i];
        level->walls[i].b = next_b[i];
    }
    return true;
}

int level_add_door(Level* level, WallId wall, float t, float width) {
    if (level->door_count >= LEVEL_MAX_DOORS) return -1;
    if (!level_wall_by_id_const(level, wall)) return -1;

    int index = level->door_count++;
    level->doors[index] = (Door){ wall, t, width, DOOR_COLOR_WHITE, false, false };
    level_set_door_span(level, index, t, width);
    return index;
}

bool level_delete_door(Level* level, int door_index) {
    if (door_index < 0 || door_index >= level->door_count) return false;
    memmove(&level->doors[door_index], &level->doors[door_index + 1],
            (size_t)(level->door_count - door_index - 1) * sizeof(Door));
    level->door_count--;
    return true;
}

bool level_set_door_span(Level* level, int door_index, float t, float width) {
    if (door_index < 0 || door_index >= level->door_count) return false;
    Door* door = &level->doors[door_index];
    const Wall* wall = level_wall_by_id_const(level, door->wall);
    if (!wall) return false;

    float len = wall_length(wall);
    if (!(len > 0.0f)) return false;

    if (!isfinite(width)) width = len;
    if (!isfinite(t)) t = 0.5f;
    width = fmaxf(width, DOOR_MIN_WIDTH);
    width = fminf(width, len);
    door->width = width;

    float half = width / (2.0f * len);
    door->t = half >= 0.5f ? 0.5f : clampf(t, half, 1.0f - half);
    return true;
}

Vec2 level_door_center(const Level* level, const Door* door) {
    if (!door) return v2(0.0f, 0.0f);
    const Wall* wall = level_wall_by_id_const(level, door->wall);
    if (!wall) return v2(0.0f, 0.0f);
    return segment_point(wall->a, wall->b, door->t);
}

void level_door_span(const Level* level, const Door* door, Vec2* out_a, Vec2* out_b) {
    if (!door || !out_a || !out_b) return;
    const Wall* wall = level_wall_by_id_const(level, door->wall);
    if (!wall) {
        *out_a = v2(0.0f, 0.0f);
        *out_b = v2(0.0f, 0.0f);
        return;
    }
    Vec2 dir = v2_sub(wall->b, wall->a);
    float len = v2_len(dir);
    dir = len > 0.0f ? v2_scale(dir, 1.0f / len) : v2(0.0f, 0.0f);
    Vec2 half = v2_scale(dir, door->width * 0.5f);
    Vec2 center = segment_point(wall->a, wall->b, door->t);
    *out_a = v2_sub(center, half);
    *out_b = v2_add(center, half);
}

int level_add_label(Level* level, Vec2 pos, const char* text, float size) {
    if (level->label_count >= LEVEL_MAX_LABELS) return -1;
    if (!isfinite(size) || size < 6.0f) size = 6.0f;

    int index = level->label_count++;
    Label* label = &level->labels[index];
    label->pos = pos;
    label->size = size;
    copy_label_text(label->text, text);
    return index;
}

bool level_delete_label(Level* level, int label_index) {
    if (label_index < 0 || label_index >= level->label_count) return false;
    memmove(&level->labels[label_index], &level->labels[label_index + 1],
            (size_t)(level->label_count - label_index - 1) * sizeof(Label));
    level->label_count--;
    return true;
}

bool level_set_label_text(Level* level, int label_index, const char* text) {
    if (label_index < 0 || label_index >= level->label_count) return false;
    copy_label_text(level->labels[label_index].text, text);
    return true;
}

bool level_set_label_size(Level* level, int label_index, float size) {
    if (label_index < 0 || label_index >= level->label_count) return false;
    if (!isfinite(size) || size < 6.0f) size = 6.0f;
    level->labels[label_index].size = size;
    return true;
}

bool level_move_label(Level* level, int label_index, Vec2 pos) {
    if (label_index < 0 || label_index >= level->label_count) return false;
    level->labels[label_index].pos = pos;
    return true;
}

int level_add_stairs(Level* level, Rect rect, StairsDir dir, int steps) {
    if (level->stairs_count >= LEVEL_MAX_STAIRS) return -1;
    if (dir != STAIRS_H && dir != STAIRS_V) return -1;
    if (!stairs_footprint_ok(rect)) return -1;

    int index = level->stairs_count++;
    level->stairs[index] = (Stairs){
        rect.min,
        rect.max.x - rect.min.x,
        rect.max.y - rect.min.y,
        clamp_steps(steps),
        dir,
        false,
        STAIR_FADE_LINEAR,
        STAIR_ALPHA_MIN,
        STAIR_ALPHA_MAX,
        false,
    };
    return index;
}

bool level_delete_stairs(Level* level, int stairs_index) {
    if (stairs_index < 0 || stairs_index >= level->stairs_count) return false;
    memmove(&level->stairs[stairs_index], &level->stairs[stairs_index + 1],
            (size_t)(level->stairs_count - stairs_index - 1) * sizeof(Stairs));
    level->stairs_count--;
    return true;
}

bool level_set_stairs(Level* level, int stairs_index, StairsDir dir, int steps) {
    if (stairs_index < 0 || stairs_index >= level->stairs_count) return false;
    if (dir != STAIRS_H && dir != STAIRS_V) return false;
    level->stairs[stairs_index].dir = dir;
    level->stairs[stairs_index].steps = clamp_steps(steps);
    return true;
}

bool level_set_stairs_fade(Level* level, int stairs_index, StairFade fade,
                           float min_alpha, float max_alpha) {
    if (stairs_index < 0 || stairs_index >= level->stairs_count) return false;
    if (fade < 0 || fade >= STAIR_FADE_COUNT) return false;
    if (!isfinite(min_alpha) || !isfinite(max_alpha)) return false;
    Stairs* stairs = &level->stairs[stairs_index];
    min_alpha = clampf(min_alpha, 0.0f, 1.0f);
    max_alpha = clampf(max_alpha, 0.0f, 1.0f);
    if (min_alpha > max_alpha) {
        float swap = min_alpha;
        min_alpha = max_alpha;
        max_alpha = swap;
    }
    stairs->fade = fade;
    stairs->min_alpha = min_alpha;
    stairs->max_alpha = max_alpha;
    return true;
}

bool level_set_stairs_rect(Level* level, int stairs_index, Rect rect) {
    if (stairs_index < 0 || stairs_index >= level->stairs_count) return false;
    if (!stairs_footprint_ok(rect)) return false;
    Stairs* stairs = &level->stairs[stairs_index];
    stairs->pos = rect.min;
    stairs->width = rect.max.x - rect.min.x;
    stairs->length = rect.max.y - rect.min.y;
    return true;
}

bool level_move_stairs(Level* level, int stairs_index, Vec2 pos) {
    if (stairs_index < 0 || stairs_index >= level->stairs_count) return false;
    level->stairs[stairs_index].pos = pos;
    return true;
}

int level_add_teleport(Level* level, Rect rect, int link, bool green) {
    if (level->teleport_count >= LEVEL_MAX_TELEPORTS) return -1;
    if (link <= 0 || !teleport_rect_ok(rect)) return -1;
    int index = level->teleport_count++;
    level->teleports[index] = (Teleport){ rect, link, green, false };
    return index;
}

bool level_delete_teleport(Level* level, int teleport_index) {
    if (teleport_index < 0 || teleport_index >= level->teleport_count) {
        return false;
    }
    memmove(&level->teleports[teleport_index],
            &level->teleports[teleport_index + 1],
            (size_t)(level->teleport_count - teleport_index - 1) *
                sizeof(Teleport));
    level->teleport_count--;
    return true;
}

bool level_set_teleport_rect(Level* level, int teleport_index, Rect rect) {
    if (teleport_index < 0 || teleport_index >= level->teleport_count) {
        return false;
    }
    if (!teleport_rect_ok(rect)) return false;
    level->teleports[teleport_index].rect = rect;
    return true;
}

int level_add_stair_flight(Level* level, int from_floor, bool from_mid,
                           int to_floor, bool to_mid, StairFlightDir dir,
                           Rect entry, Vec2 exit) {
    if (level->stair_flight_count >= LEVEL_MAX_STAIR_FLIGHTS) return -1;
    if (!stair_flight_ok(from_floor, from_mid, to_floor, to_mid, dir, entry,
                         exit)) {
        return -1;
    }
    int index = level->stair_flight_count++;
    level->stair_flights[index] = (StairFlight){
        from_floor, to_floor, from_mid, to_mid, dir, entry, exit,
    };
    return index;
}

bool level_set_stair_flight(Level* level, int index, int from_floor,
                            bool from_mid, int to_floor, bool to_mid,
                            StairFlightDir dir, Rect entry, Vec2 exit) {
    if (index < 0 || index >= level->stair_flight_count) return false;
    if (!stair_flight_ok(from_floor, from_mid, to_floor, to_mid, dir, entry,
                         exit)) {
        return false;
    }
    level->stair_flights[index] = (StairFlight){
        from_floor, to_floor, from_mid, to_mid, dir, entry, exit,
    };
    return true;
}

bool level_move_stair_flight(Level* level, int index, Vec2 delta) {
    if (index < 0 || index >= level->stair_flight_count) return false;
    if (!isfinite(delta.x) || !isfinite(delta.y)) return false;
    StairFlight next = level->stair_flights[index];
    next.entry.min = v2_add(next.entry.min, delta);
    next.entry.max = v2_add(next.entry.max, delta);
    next.exit = v2_add(next.exit, delta);
    if (!stair_flight_ok(next.from_floor, next.from_mid, next.to_floor,
                         next.to_mid, next.dir, next.entry, next.exit)) {
        return false;
    }
    level->stair_flights[index] = next;
    return true;
}

bool level_stair_flight_valid(int from_floor, bool from_mid, int to_floor,
                              bool to_mid, StairFlightDir dir, Rect entry,
                              Vec2 exit) {
    return stair_flight_ok(from_floor, from_mid, to_floor, to_mid, dir, entry,
                           exit);
}

bool level_delete_stair_flight(Level* level, int stair_flight_index) {
    if (stair_flight_index < 0 ||
        stair_flight_index >= level->stair_flight_count) {
        return false;
    }
    memmove(&level->stair_flights[stair_flight_index],
            &level->stair_flights[stair_flight_index + 1],
            (size_t)(level->stair_flight_count - stair_flight_index - 1) *
                sizeof(StairFlight));
    level->stair_flight_count--;
    return true;
}

Vec2 level_stair_flight_dir_vec(StairFlightDir dir) {
    switch (dir) {
        case STAIR_FLIGHT_NORTH: return v2(0.0f, -1.0f);
        case STAIR_FLIGHT_EAST: return v2(1.0f, 0.0f);
        case STAIR_FLIGHT_SOUTH: return v2(0.0f, 1.0f);
        case STAIR_FLIGHT_WEST: return v2(-1.0f, 0.0f);
        default: return v2(0.0f, 0.0f);
    }
}

/* True when the step crosses the green gate line: the centre line of the
   handoff box across the travel direction, inside the box width, moving in the
   record's direction. Merely standing in the box does not count. */
bool level_stair_flight_crossed(const StairFlight* flight, Vec2 from, Vec2 to) {
    Vec2 dir = level_stair_flight_dir_vec(flight->dir);
    Vec2 center = v2((flight->entry.min.x + flight->entry.max.x) * 0.5f,
                     (flight->entry.min.y + flight->entry.max.y) * 0.5f);
    Vec2 step = v2_sub(to, from);
    if (step.x * dir.x + step.y * dir.y <= 0.0001f) return false;
    if (dir.y != 0.0f) {
        if (fabsf(step.y) < 0.0001f) return false;
        float line = center.y;
        if ((from.y - line) * (to.y - line) > 0.0f) return false;
        float t = (line - from.y) / (to.y - from.y);
        if (t < -0.001f || t > 1.001f) return false;
        float x = from.x + (to.x - from.x) * t;
        return x >= flight->entry.min.x - 0.001f &&
               x <= flight->entry.max.x + 0.001f;
    }
    if (fabsf(step.x) < 0.0001f) return false;
    float line = center.x;
    if ((from.x - line) * (to.x - line) > 0.0f) return false;
    float t = (line - from.x) / (to.x - from.x);
    if (t < -0.001f || t > 1.001f) return false;
    float y = from.y + (to.y - from.y) * t;
    return y >= flight->entry.min.y - 0.001f &&
           y <= flight->entry.max.y + 0.001f;
}

int level_stair_flight_hit(const Level* level, int floor, bool mid, Vec2 from,
                           Vec2 to) {
    for (int i = level->stair_flight_count - 1; i >= 0; i--) {
        const StairFlight* f = &level->stair_flights[i];
        if (f->from_floor != floor || f->from_mid != mid) continue;
        if (!level_stair_flight_crossed(f, from, to)) continue;
        return i;
    }
    return -1;
}

bool level_stair_flight_entry_at(const Level* level, Vec2 p) {
    for (int i = 0; i < level->stair_flight_count; i++) {
        if (rect_contains(level->stair_flights[i].entry, p)) return true;
    }
    return false;
}

/* ---- 3D stairwells --------------------------------------------------- */

static bool stairwell_rect_ok(Rect r) {
    return isfinite(r.min.x) && isfinite(r.min.y) && isfinite(r.max.x) &&
           isfinite(r.max.y) && r.max.x >= r.min.x && r.max.y >= r.min.y;
}

static float rect_width(Rect r) {
    return r.max.x - r.min.x;
}

static float rect_height(Rect r) {
    return r.max.y - r.min.y;
}

Vec2 stairwell_flight_dir_vec(StairClimbDir dir) {
    switch (dir) {
        case STAIR_CLIMB_NORTH: return v2(0.0f, -1.0f);
        case STAIR_CLIMB_EAST: return v2(1.0f, 0.0f);
        case STAIR_CLIMB_SOUTH: return v2(0.0f, 1.0f);
        case STAIR_CLIMB_WEST:
        default: return v2(-1.0f, 0.0f);
    }
}

bool stairwell_flight_is_horizontal(StairClimbDir dir) {
    return dir == STAIR_CLIMB_EAST || dir == STAIR_CLIMB_WEST;
}

Vec3 stairwell_flight_low_center(const StairwellFlight* fl) {
    Rect r = fl->rect;
    if (stairwell_flight_is_horizontal(fl->dir)) {
        float y = (r.min.y + r.max.y) * 0.5f;
        float x = fl->dir == STAIR_CLIMB_EAST ? r.min.x : r.max.x;
        return v3(x, y, fl->z_low);
    }
    float x = (r.min.x + r.max.x) * 0.5f;
    float y = fl->dir == STAIR_CLIMB_NORTH ? r.max.y : r.min.y;
    return v3(x, y, fl->z_low);
}

Vec3 stairwell_flight_high_center(const StairwellFlight* fl) {
    Rect r = fl->rect;
    if (stairwell_flight_is_horizontal(fl->dir)) {
        float y = (r.min.y + r.max.y) * 0.5f;
        float x = fl->dir == STAIR_CLIMB_EAST ? r.max.x : r.min.x;
        return v3(x, y, fl->z_high);
    }
    float x = (r.min.x + r.max.x) * 0.5f;
    float y = fl->dir == STAIR_CLIMB_NORTH ? r.min.y : r.max.y;
    return v3(x, y, fl->z_high);
}

float stairwell_flight_elevation(const StairwellFlight* fl, Vec2 p,
                                 float* out_u) {
    Rect r = fl->rect;
    float u = 0.0f;
    if (stairwell_flight_is_horizontal(fl->dir)) {
        float run = r.max.x - r.min.x;
        if (run > 1e-5f) {
            u = fl->dir == STAIR_CLIMB_EAST ? (p.x - r.min.x) / run
                                           : (r.max.x - p.x) / run;
        }
    } else {
        float run = r.max.y - r.min.y;
        if (run > 1e-5f) {
            u = fl->dir == STAIR_CLIMB_NORTH ? (r.max.y - p.y) / run
                                            : (p.y - r.min.y) / run;
        }
    }
    u = clampf(u, 0.0f, 1.0f);
    if (out_u) *out_u = u;
    return fl->z_low + u * (fl->z_high - fl->z_low);
}

Vec3 stairwell_mouth_point(const Stairwell* sw, bool high_end, float outset) {
    if (!sw || sw->flight_count <= 0) return v3(0.0f, 0.0f, 0.0f);
    const StairwellFlight* fl =
        high_end ? &sw->flights[sw->flight_count - 1] : &sw->flights[0];
    Vec3 center = high_end ? stairwell_flight_high_center(fl)
                           : stairwell_flight_low_center(fl);
    Vec2 dir = stairwell_flight_dir_vec(fl->dir);
    float sign = high_end ? 1.0f : -1.0f;
    center.x += dir.x * outset * sign;
    center.y += dir.y * outset * sign;
    return center;
}

bool level_stairwell_valid(const Stairwell* sw) {
    if (!sw) return false;
    if (sw->low_floor < 0 || sw->low_floor >= LEVEL_MAX_FLOORS) return false;
    if (sw->high_floor < 0 || sw->high_floor >= LEVEL_MAX_FLOORS) return false;
    if (sw->low_floor >= sw->high_floor) return false;
    if (sw->flight_count < 1 || sw->flight_count > STAIRWELL_MAX_FLIGHTS) {
        return false;
    }
    if (sw->landing_count != sw->flight_count - 1) return false;
    if (sw->landing_count < 0 || sw->landing_count > STAIRWELL_MAX_LANDINGS) {
        return false;
    }
    if (sw->preset < STAIRWELL_STRAIGHT || sw->preset > STAIRWELL_CUSTOM) {
        return false;
    }
    if (sw->fade < 0 || sw->fade >= STAIR_FADE_COUNT) return false;
    if (!isfinite(sw->min_alpha) || !isfinite(sw->max_alpha) ||
        sw->min_alpha < 0.0f || sw->min_alpha > 1.0f ||
        sw->max_alpha < 0.0f || sw->max_alpha > 1.0f ||
        sw->min_alpha > sw->max_alpha) {
        return false;
    }
    for (int k = 0; k < sw->flight_count; k++) {
        const StairwellFlight* fl = &sw->flights[k];
        if (!stairwell_rect_ok(fl->rect)) return false;
        if (fl->dir < STAIR_CLIMB_NORTH || fl->dir > STAIR_CLIMB_WEST) {
            return false;
        }
        if (fl->steps < STAIR_MIN_STEPS || fl->steps > STAIR_MAX_STEPS) {
            return false;
        }
        bool horizontal = stairwell_flight_is_horizontal(fl->dir);
        float cross = horizontal ? rect_height(fl->rect) : rect_width(fl->rect);
        float run = horizontal ? rect_width(fl->rect) : rect_height(fl->rect);
        if (cross < STAIRWELL_MIN_WIDTH - 1e-3f) return false;
        if (run < STAIRWELL_MIN_RUN - 1e-3f) return false;
        if (!isfinite(fl->z_low) || !isfinite(fl->z_high)) return false;
        if (!(fl->z_low < fl->z_high)) return false;
    }
    for (int k = 0; k < sw->landing_count; k++) {
        const StairwellLanding* ld = &sw->landings[k];
        if (!stairwell_rect_ok(ld->rect)) return false;
        if (rect_width(ld->rect) < STAIRWELL_MIN_WIDTH - 1e-3f) return false;
        if (rect_height(ld->rect) < STAIRWELL_MIN_WIDTH - 1e-3f) return false;
        if (!isfinite(ld->z)) return false;
        if (fabsf(sw->flights[k].z_high - ld->z) >= 0.001f) return false;
        if (fabsf(sw->flights[k + 1].z_low - ld->z) >= 0.001f) return false;
    }
    if (fabsf(sw->flights[0].z_low - (float)sw->low_floor) >= 0.001f) {
        return false;
    }
    if (fabsf(sw->flights[sw->flight_count - 1].z_high -
              (float)sw->high_floor) >= 0.001f) {
        return false;
    }
    /* The connected chain must climb monotonically even when a custom record
       was dragged into an odd shape. */
    float prev = sw->flights[0].z_high;
    for (int k = 1; k < sw->flight_count; k++) {
        if (!(sw->flights[k].z_low < sw->flights[k].z_high)) return false;
        if (fabsf(sw->flights[k].z_low - prev) >= 0.001f) return false;
        prev = sw->flights[k].z_high;
    }
    return true;
}

int level_add_stairwell(Level* level, const Stairwell* sw) {
    if (!level || level->stairwell_count >= LEVEL_MAX_STAIRWELLS) return -1;
    if (!level_stairwell_valid(sw)) return -1;
    int idx = level->stairwell_count++;
    level->stairwells[idx] = *sw;
    level->stairwells[idx].locked = false;
    return idx;
}

bool level_set_stairwell(Level* level, int index, const Stairwell* sw) {
    if (!level || index < 0 || index >= level->stairwell_count) return false;
    if (!level_stairwell_valid(sw)) return false;
    bool locked = level->stairwells[index].locked;
    level->stairwells[index] = *sw;
    level->stairwells[index].locked = locked;
    return true;
}

bool level_move_stairwell(Level* level, int index, Vec2 delta) {
    if (!level || index < 0 || index >= level->stairwell_count) return false;
    if (!isfinite(delta.x) || !isfinite(delta.y)) return false;
    Stairwell next = level->stairwells[index];
    for (int k = 0; k < next.flight_count; k++) {
        next.flights[k].rect.min = v2_add(next.flights[k].rect.min, delta);
        next.flights[k].rect.max = v2_add(next.flights[k].rect.max, delta);
    }
    for (int k = 0; k < next.landing_count; k++) {
        next.landings[k].rect.min = v2_add(next.landings[k].rect.min, delta);
        next.landings[k].rect.max = v2_add(next.landings[k].rect.max, delta);
    }
    if (!level_stairwell_valid(&next)) return false;
    level->stairwells[index] = next;
    return true;
}

bool level_delete_stairwell(Level* level, int index) {
    if (!level || index < 0 || index >= level->stairwell_count) return false;
    memmove(&level->stairwells[index], &level->stairwells[index + 1],
            (size_t)(level->stairwell_count - index - 1) * sizeof(Stairwell));
    level->stairwell_count--;
    return true;
}

/* Map local (u along the climb, v along the right-hand cross axis) to a world
   rect. u grows from the low boundary to the high boundary. */
static Rect stairwell_local_rect(Rect b, StairClimbDir dir, float u0, float u1,
                                 float v0, float v1) {
    Rect r;
    switch (dir) {
        case STAIR_CLIMB_NORTH:
            r = (Rect){ { b.min.x + v0, b.max.y - u1 },
                        { b.min.x + v1, b.max.y - u0 } };
            break;
        case STAIR_CLIMB_SOUTH:
            r = (Rect){ { b.max.x - v1, b.min.y + u0 },
                        { b.max.x - v0, b.min.y + u1 } };
            break;
        case STAIR_CLIMB_EAST:
            r = (Rect){ { b.min.x + u0, b.min.y + v0 },
                        { b.min.x + u1, b.min.y + v1 } };
            break;
        case STAIR_CLIMB_WEST:
        default:
            r = (Rect){ { b.max.x - u1, b.max.y - v1 },
                        { b.max.x - u0, b.max.y - v0 } };
            break;
    }
    if (r.min.x > r.max.x) {
        float t = r.min.x;
        r.min.x = r.max.x;
        r.max.x = t;
    }
    if (r.min.y > r.max.y) {
        float t = r.min.y;
        r.min.y = r.max.y;
        r.max.y = t;
    }
    return r;
}

static int stairwell_steps(int steps) {
    return clamp_steps(steps);
}

static void stairwell_fill_meta(Stairwell* out, StairwellPreset preset,
                                int low_floor, int high_floor, StairFade fade,
                                float min_alpha, float max_alpha) {
    memset(out, 0, sizeof *out);
    out->preset = preset;
    out->low_floor = low_floor;
    out->high_floor = high_floor;
    out->fade = fade;
    out->min_alpha = clampf(min_alpha, 0.0f, 1.0f);
    out->max_alpha = clampf(max_alpha, 0.0f, 1.0f);
    if (out->min_alpha > out->max_alpha) {
        float t = out->min_alpha;
        out->min_alpha = out->max_alpha;
        out->max_alpha = t;
    }
    out->locked = false;
}

bool stairwell_build_preset(StairwellPreset preset, Rect bounds,
                            StairClimbDir dir, bool turn_right,
                            int low_floor, int high_floor,
                            int steps_per_flight, float landing_depth,
                            StairFade fade, float min_alpha, float max_alpha,
                            Stairwell* out) {
    if (!out || !stairwell_rect_ok(bounds)) return false;
    if (low_floor < 0 || high_floor >= LEVEL_MAX_FLOORS ||
        low_floor >= high_floor) {
        return false;
    }
    if (dir < STAIR_CLIMB_NORTH || dir > STAIR_CLIMB_WEST) return false;
    if (!isfinite(landing_depth)) return false;
    stairwell_fill_meta(out, preset, low_floor, high_floor, fade, min_alpha,
                        max_alpha);
    int steps = stairwell_steps(steps_per_flight);
    bool horizontal = stairwell_flight_is_horizontal(dir);
    float L = horizontal ? rect_width(bounds) : rect_height(bounds);
    float W = horizontal ? rect_height(bounds) : rect_width(bounds);
    if (L < STAIRWELL_MIN_RUN || W < STAIRWELL_MIN_WIDTH) return false;

    if (preset == STAIRWELL_STRAIGHT) {
        out->flight_count = 1;
        out->landing_count = 0;
        out->flights[0] = (StairwellFlight){ bounds, dir, steps,
                                             (float)low_floor,
                                             (float)high_floor };
        return level_stairwell_valid(out);
    }

    if (preset == STAIRWELL_L_TURN) {
        /* Both flights run along one axis of the box, so the corner width
           must leave a legal run on each side. */
        float max_w = fminf(L - STAIRWELL_MIN_RUN, W - STAIRWELL_MIN_RUN);
        if (max_w < STAIRWELL_MIN_WIDTH) return false;
        float w = clampf(landing_depth, STAIRWELL_MIN_WIDTH, max_w);
        float mid = 0.5f * ((float)low_floor + (float)high_floor);
        StairClimbDir turned = turn_right ? (StairClimbDir)((dir + 1) % 4)
                                          : (StairClimbDir)((dir + 3) % 4);
        out->flight_count = 2;
        out->landing_count = 1;
        if (turn_right) {
            out->flights[0] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - w, 0.0f, w), dir,
                steps, (float)low_floor, mid };
            out->landings[0] =
                (StairwellLanding){ stairwell_local_rect(bounds, dir, L - w, L,
                                                         0.0f, w),
                                    mid };
            out->flights[1] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, L - w, L, w, W), turned,
                steps, mid, (float)high_floor };
        } else {
            out->flights[0] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - w, W - w, W), dir,
                steps, (float)low_floor, mid };
            out->landings[0] =
                (StairwellLanding){ stairwell_local_rect(bounds, dir, L - w, L,
                                                         W - w, W),
                                    mid };
            out->flights[1] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, L - w, L, 0.0f, W - w),
                turned, steps, mid, (float)high_floor };
        }
        return level_stairwell_valid(out);
    }

    if (preset == STAIRWELL_U_TURN) {
        float ld = fminf(landing_depth, L * 0.45f);
        if (ld < STAIRWELL_MIN_WIDTH) ld = STAIRWELL_MIN_WIDTH;
        if (ld > L - STAIRWELL_MIN_RUN) ld = L - STAIRWELL_MIN_RUN;
        if (ld < STAIRWELL_MIN_WIDTH) return false;
        float half = W * 0.5f;
        if (half < STAIRWELL_MIN_WIDTH) return false;
        float mid = 0.5f * ((float)low_floor + (float)high_floor);
        StairClimbDir back = (StairClimbDir)((dir + 2) % 4);
        out->flight_count = 2;
        out->landing_count = 1;
        if (turn_right) {
            out->flights[0] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - ld, 0.0f, half),
                dir, steps, (float)low_floor, mid };
            out->landings[0] = (StairwellLanding){
                stairwell_local_rect(bounds, dir, L - ld, L, 0.0f, W), mid };
            out->flights[1] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - ld, half, W),
                back, steps, mid, (float)high_floor };
        } else {
            out->flights[0] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - ld, half, W),
                dir, steps, (float)low_floor, mid };
            out->landings[0] = (StairwellLanding){
                stairwell_local_rect(bounds, dir, L - ld, L, 0.0f, W), mid };
            out->flights[1] = (StairwellFlight){
                stairwell_local_rect(bounds, dir, 0.0f, L - ld, 0.0f, half),
                back, steps, mid, (float)high_floor };
        }
        return level_stairwell_valid(out);
    }

    return false;
}

static void stairwell_flight_exit_edge(const StairwellFlight* fl, Vec2* a,
                                       Vec2* b) {
    Rect r = fl->rect;
    if (stairwell_flight_is_horizontal(fl->dir)) {
        float x = fl->dir == STAIR_CLIMB_EAST ? r.max.x : r.min.x;
        *a = v2(x, r.min.y);
        *b = v2(x, r.max.y);
    } else {
        float y = fl->dir == STAIR_CLIMB_NORTH ? r.min.y : r.max.y;
        *a = v2(r.min.x, y);
        *b = v2(r.max.x, y);
    }
}

static void stairwell_flight_entry_edge(const StairwellFlight* fl, Vec2* a,
                                        Vec2* b) {
    Rect r = fl->rect;
    if (stairwell_flight_is_horizontal(fl->dir)) {
        float x = fl->dir == STAIR_CLIMB_EAST ? r.min.x : r.max.x;
        *a = v2(x, r.min.y);
        *b = v2(x, r.max.y);
    } else {
        float y = fl->dir == STAIR_CLIMB_NORTH ? r.max.y : r.min.y;
        *a = v2(r.min.x, y);
        *b = v2(r.max.x, y);
    }
}

bool stairwell_build_chain(const Rect* flight_rects,
                           const StairClimbDir* flight_dirs,
                           const int* flight_steps, int flight_count,
                           int low_floor, int high_floor, StairFade fade,
                           float min_alpha, float max_alpha, Stairwell* out) {
    if (!out || !flight_rects || !flight_dirs || !flight_steps) return false;
    if (flight_count < 1 || flight_count > STAIRWELL_MAX_FLIGHTS) return false;
    if (low_floor < 0 || high_floor >= LEVEL_MAX_FLOORS ||
        low_floor >= high_floor) {
        return false;
    }
    stairwell_fill_meta(out, STAIRWELL_CUSTOM, low_floor, high_floor, fade,
                        min_alpha, max_alpha);
    out->flight_count = flight_count;
    out->landing_count = flight_count - 1;
    for (int k = 0; k < flight_count; k++) {
        if (!stairwell_rect_ok(flight_rects[k])) return false;
        if (flight_dirs[k] < STAIR_CLIMB_NORTH ||
            flight_dirs[k] > STAIR_CLIMB_WEST) {
            return false;
        }
        float z0 = (float)low_floor +
                   ((float)high_floor - (float)low_floor) *
                       ((float)k / (float)flight_count);
        float z1 = (float)low_floor +
                   ((float)high_floor - (float)low_floor) *
                       ((float)(k + 1) / (float)flight_count);
        out->flights[k] = (StairwellFlight){ flight_rects[k], flight_dirs[k],
                                             stairwell_steps(flight_steps[k]),
                                             z0, z1 };
    }
    for (int k = 0; k + 1 < flight_count; k++) {
        Vec2 ea, eb, na, nb;
        stairwell_flight_exit_edge(&out->flights[k], &ea, &eb);
        stairwell_flight_entry_edge(&out->flights[k + 1], &na, &nb);
        Rect r = rect_from_points(ea, eb);
        Rect rn = rect_from_points(na, nb);
        r.min.x = fminf(r.min.x, rn.min.x);
        r.min.y = fminf(r.min.y, rn.min.y);
        r.max.x = fmaxf(r.max.x, rn.max.x);
        r.max.y = fmaxf(r.max.y, rn.max.y);
        bool horizontal_exit = stairwell_flight_is_horizontal(
            out->flights[k].dir);
        /* Collinear edges (a split straight flight or a parallel
           U-switchback) leave a zero-depth sliver. Push it outward along the
           climb direction so the turn has somewhere to happen. */
        float pad = 16.0f;
        if (horizontal_exit) {
            if (rect_width(r) < STAIRWELL_MIN_WIDTH) {
                if (out->flights[k].dir == STAIR_CLIMB_EAST) {
                    r.max.x += pad;
                } else {
                    r.min.x -= pad;
                }
            }
        } else {
            if (rect_height(r) < STAIRWELL_MIN_WIDTH) {
                if (out->flights[k].dir == STAIR_CLIMB_NORTH) {
                    r.min.y -= pad;
                } else {
                    r.max.y += pad;
                }
            }
        }
        if (rect_width(r) < STAIRWELL_MIN_WIDTH) {
            float c = 0.5f * (r.min.x + r.max.x);
            r.min.x = c - STAIRWELL_MIN_WIDTH * 0.5f;
            r.max.x = c + STAIRWELL_MIN_WIDTH * 0.5f;
        }
        if (rect_height(r) < STAIRWELL_MIN_WIDTH) {
            float c = 0.5f * (r.min.y + r.max.y);
            r.min.y = c - STAIRWELL_MIN_WIDTH * 0.5f;
            r.max.y = c + STAIRWELL_MIN_WIDTH * 0.5f;
        }
        out->landings[k] = (StairwellLanding){ r, out->flights[k + 1].z_low };
    }
    return level_stairwell_valid(out);
}

void stairwell_flip_direction(Stairwell* sw) {
    if (!sw || sw->flight_count < 1) return;
    int n = sw->flight_count;
    StairwellFlight flights[STAIRWELL_MAX_FLIGHTS];
    StairwellLanding landings[STAIRWELL_MAX_LANDINGS];
    float sum = (float)sw->low_floor + (float)sw->high_floor;
    for (int k = 0; k < n; k++) {
        StairwellFlight f = sw->flights[n - 1 - k];
        f.dir = (StairClimbDir)((f.dir + 2) % 4);
        float lo = sum - f.z_high;
        float hi = sum - f.z_low;
        f.z_low = lo;
        f.z_high = hi;
        flights[k] = f;
    }
    for (int k = 0; k < sw->landing_count; k++) {
        StairwellLanding ld = sw->landings[sw->landing_count - 1 - k];
        ld.z = sum - ld.z;
        landings[k] = ld;
    }
    memcpy(sw->flights, flights, sizeof flights);
    memcpy(sw->landings, landings, sizeof landings);
}

void stairwell_mirror_turn(Stairwell* sw) {
    if (!sw || sw->flight_count < 1) return;
    bool main_horizontal = stairwell_flight_is_horizontal(sw->flights[0].dir);
    Rect b = sw->flights[0].rect;
    for (int k = 1; k < sw->flight_count; k++) {
        b.min.x = fminf(b.min.x, sw->flights[k].rect.min.x);
        b.min.y = fminf(b.min.y, sw->flights[k].rect.min.y);
        b.max.x = fmaxf(b.max.x, sw->flights[k].rect.max.x);
        b.max.y = fmaxf(b.max.y, sw->flights[k].rect.max.y);
    }
    for (int k = 0; k < sw->landing_count; k++) {
        b.min.x = fminf(b.min.x, sw->landings[k].rect.min.x);
        b.min.y = fminf(b.min.y, sw->landings[k].rect.min.y);
        b.max.x = fmaxf(b.max.x, sw->landings[k].rect.max.x);
        b.max.y = fmaxf(b.max.y, sw->landings[k].rect.max.y);
    }
    float cx = 0.5f * (b.min.x + b.max.x);
    float cy = 0.5f * (b.min.y + b.max.y);
    for (int k = 0; k < sw->flight_count; k++) {
        StairwellFlight* fl = &sw->flights[k];
        Rect* r = &fl->rect;
        if (main_horizontal) {
            float lo = 2.0f * cy - r->max.y;
            float hi = 2.0f * cy - r->min.y;
            r->min.y = lo;
            r->max.y = hi;
            if (fl->dir == STAIR_CLIMB_NORTH) {
                fl->dir = STAIR_CLIMB_SOUTH;
            } else if (fl->dir == STAIR_CLIMB_SOUTH) {
                fl->dir = STAIR_CLIMB_NORTH;
            }
        } else {
            float lo = 2.0f * cx - r->max.x;
            float hi = 2.0f * cx - r->min.x;
            r->min.x = lo;
            r->max.x = hi;
            if (fl->dir == STAIR_CLIMB_EAST) {
                fl->dir = STAIR_CLIMB_WEST;
            } else if (fl->dir == STAIR_CLIMB_WEST) {
                fl->dir = STAIR_CLIMB_EAST;
            }
        }
    }
    for (int k = 0; k < sw->landing_count; k++) {
        Rect* r = &sw->landings[k].rect;
        if (main_horizontal) {
            float lo = 2.0f * cy - r->max.y;
            float hi = 2.0f * cy - r->min.y;
            r->min.y = lo;
            r->max.y = hi;
        } else {
            float lo = 2.0f * cx - r->max.x;
            float hi = 2.0f * cx - r->min.x;
            r->min.x = lo;
            r->max.x = hi;
        }
    }
}

/* ---- 3D centerline ---------------------------------------------------- */

static void cl_append(Vec3* pts, int* count, int max, Vec3 p) {
    if (*count > 0) {
        Vec3 last = pts[*count - 1];
        if (v3_dist_2d(last, p) < 0.01f) return;
    }
    if (*count >= max) return;
    pts[(*count)++] = p;
}

static Rect landing_inset(Rect r, float radius) {
    float w = rect_width(r);
    float h = rect_height(r);
    float dx = fminf(radius, w * 0.5f);
    float dy = fminf(radius, h * 0.5f);
    return (Rect){ { r.min.x + dx, r.min.y + dy },
                   { r.max.x - dx, r.max.y - dy } };
}

static Vec3 clamp_into_rect_3d(Rect r, Vec3 p) {
    p.x = clampf(p.x, r.min.x, r.max.x);
    p.y = clampf(p.y, r.min.y, r.max.y);
    return p;
}

/* Quadratic Bezier corner rounding inside a landing. */
static void cl_round_corner(Vec3 a, Vec3 c, Vec3 b, Rect inset, Vec3* pts,
                            int* count, int max) {
    float len_in = v3_dist_2d(a, c);
    float len_out = v3_dist_2d(c, b);
    if (len_in < 0.02f || len_out < 0.02f) {
        cl_append(pts, count, max, c);
        return;
    }
    float radius = fminf(8.0f, 0.45f * fminf(len_in, len_out));
    if (radius < 0.05f) {
        cl_append(pts, count, max, c);
        return;
    }
    Vec3 p0 = v3_lerp(c, a, radius / len_in);
    Vec3 p2 = v3_lerp(c, b, radius / len_out);
    Vec3 ctrl = c;
    for (int i = 0; i <= 6; i++) {
        float t = (float)i / 6.0f;
        float it = 1.0f - t;
        Vec3 q;
        q.x = it * it * p0.x + 2.0f * it * t * ctrl.x + t * t * p2.x;
        q.y = it * it * p0.y + 2.0f * it * t * ctrl.y + t * t * p2.y;
        q.z = c.z;
        q = clamp_into_rect_3d(inset, q);
        cl_append(pts, count, max, q);
    }
}

int stairwell_centerline_3d(const Stairwell* sw, Vec3* out_pts, int max) {
    if (!sw || !out_pts || max <= 0 || sw->flight_count < 1) return 0;
    Vec3 raw[STAIRWELL_CENTERLINE_MAX];
    int tag[STAIRWELL_CENTERLINE_MAX];
    int n = 0;
    Vec3 start = stairwell_flight_low_center(&sw->flights[0]);
    cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, start);
    if (n > 0) tag[0] = -1;

    for (int k = 0; k < sw->flight_count; k++) {
        int before = n;
        Vec3 high = stairwell_flight_high_center(&sw->flights[k]);
        cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, high);
        for (int i = before; i < n; i++) tag[i] = -1;
        if (k >= sw->landing_count) continue;
        const StairwellLanding* ld = &sw->landings[k];
        Rect inset = landing_inset(ld->rect, STAIRWELL_PLAYER_RADIUS);
        Vec3 exit = stairwell_flight_high_center(&sw->flights[k]);
        Vec3 entry = stairwell_flight_low_center(&sw->flights[k + 1]);
        bool exit_h = stairwell_flight_is_horizontal(sw->flights[k].dir);
        bool entry_h =
            stairwell_flight_is_horizontal(sw->flights[k + 1].dir);
        int turn_delta =
            (sw->flights[k].dir - sw->flights[k + 1].dir + 4) % 4;
        bool opposite = turn_delta == 2;
        int added_start = n;
        if (opposite) {
            if (exit_h) {
                float mid_x = clampf(0.5f * (ld->rect.min.x + ld->rect.max.x),
                                     inset.min.x, inset.max.x);
                Vec3 p1 = v3(mid_x, exit.y, ld->z);
                Vec3 p2 = v3(mid_x, entry.y, ld->z);
                cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, p1);
                cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, p2);
            } else {
                float mid_y = clampf(0.5f * (ld->rect.min.y + ld->rect.max.y),
                                     inset.min.y, inset.max.y);
                Vec3 p1 = v3(exit.x, mid_y, ld->z);
                Vec3 p2 = v3(entry.x, mid_y, ld->z);
                cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, p1);
                cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, p2);
            }
        } else if (!exit_h && entry_h) {
            Vec3 corner = v3(exit.x, entry.y, ld->z);
            corner = clamp_into_rect_3d(inset, corner);
            cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, corner);
        } else if (exit_h && !entry_h) {
            Vec3 corner = v3(entry.x, exit.y, ld->z);
            corner = clamp_into_rect_3d(inset, corner);
            cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, corner);
        } else {
            Vec3 corner = v3(entry.x, entry.y, ld->z);
            corner = clamp_into_rect_3d(inset, corner);
            cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, corner);
        }
        for (int i = added_start; i < n; i++) tag[i] = k;
        if (k + 1 < sw->flight_count) {
            int before_entry = n;
            cl_append(raw, &n, STAIRWELL_CENTERLINE_MAX, entry);
            for (int i = before_entry; i < n; i++) tag[i] = -1;
        }
    }

    if (n <= 0) return 0;
    int out = 0;
    for (int i = 0; i < n; i++) {
        if (i > 0 && i + 1 < n && tag[i] >= 0) {
            Rect inset = landing_inset(sw->landings[tag[i]].rect,
                                       STAIRWELL_PLAYER_RADIUS);
            cl_round_corner(raw[i - 1], raw[i], raw[i + 1], inset, out_pts,
                            &out, max);
        } else {
            cl_append(out_pts, &out, max, raw[i]);
        }
    }
    return out;
}

/* Cumulative 2D arc length of a centerline. Returns the total length. */
static float centerline_lengths(const Vec3* pts, int count, float* cum,
                                int max) {
    float total = 0.0f;
    if (count <= 0) return 0.0f;
    if (cum && max > 0) cum[0] = 0.0f;
    for (int i = 1; i < count; i++) {
        total += v3_dist_2d(pts[i - 1], pts[i]);
        if (cum && i < max) cum[i] = total;
    }
    return total;
}

static Vec3 centerline_point_at(const Vec3* pts, const float* cum, int count,
                                float total, float s) {
    if (count <= 0) return v3(0.0f, 0.0f, 0.0f);
    if (count == 1 || total <= 1e-5f) return pts[0];
    s = clampf(s, 0.0f, 1.0f);
    float target = s * total;
    for (int i = 1; i < count; i++) {
        if (cum[i] >= target) {
            float seg = cum[i] - cum[i - 1];
            float t = seg > 1e-5f ? (target - cum[i - 1]) / seg : 0.0f;
            return v3_lerp(pts[i - 1], pts[i], clampf(t, 0.0f, 1.0f));
        }
    }
    return pts[count - 1];
}

bool stairwell_query_point(const Stairwell* sw, Vec2 p, float ref_z,
                           float z_tol, Vec3* out_pos, float* out_s,
                           int* out_elem_kind, int* out_elem_idx) {
    if (!sw) return false;
    float best_diff = FLT_MAX;
    float best_z = 0.0f;
    int best_kind = -1;
    int best_idx = -1;
    for (int k = 0; k < sw->flight_count; k++) {
        Rect r = sw->flights[k].rect;
        r.min.x -= 0.5f;
        r.min.y -= 0.5f;
        r.max.x += 0.5f;
        r.max.y += 0.5f;
        if (!rect_contains(r, p)) continue;
        float z = stairwell_flight_elevation(&sw->flights[k], p, NULL);
        float diff = fabsf(z - ref_z);
        if (diff <= z_tol && diff < best_diff) {
            best_diff = diff;
            best_z = z;
            best_kind = 0;
            best_idx = k;
        }
    }
    for (int k = 0; k < sw->landing_count; k++) {
        Rect r = sw->landings[k].rect;
        r.min.x -= 0.5f;
        r.min.y -= 0.5f;
        r.max.x += 0.5f;
        r.max.y += 0.5f;
        if (!rect_contains(r, p)) continue;
        float diff = fabsf(sw->landings[k].z - ref_z);
        if (diff <= z_tol && diff < best_diff) {
            best_diff = diff;
            best_z = sw->landings[k].z;
            best_kind = 1;
            best_idx = k;
        }
    }
    if (best_kind < 0) return false;

    Vec3 cl[STAIRWELL_CENTERLINE_MAX];
    int cn = stairwell_centerline_3d(sw, cl, STAIRWELL_CENTERLINE_MAX);
    float s = 0.0f;
    if (cn >= 2) {
        float cum[STAIRWELL_CENTERLINE_MAX];
        float total =
            centerline_lengths(cl, cn, cum, STAIRWELL_CENTERLINE_MAX);
        if (total > 1e-5f) {
            Vec3 target = v3(p.x, p.y, best_z);
            float best_dist = FLT_MAX;
            for (int i = 1; i < cn; i++) {
                float seg = v3_dist_2d(cl[i - 1], cl[i]);
                float t = point_segment_t(p, v3_xy(cl[i - 1]),
                                          v3_xy(cl[i]));
                Vec3 on = v3_lerp(cl[i - 1], cl[i], t);
                float d = v3_dist_scaled(target, on, STAIRWELL_STORY_HEIGHT);
                if (d < best_dist) {
                    best_dist = d;
                    s = (cum[i - 1] + t * seg) / total;
                }
            }
        }
    }
    if (out_pos) *out_pos = v3(p.x, p.y, best_z);
    if (out_s) *out_s = clampf(s, 0.0f, 1.0f);
    if (out_elem_kind) *out_elem_kind = best_kind;
    if (out_elem_idx) *out_elem_idx = best_idx;
    return true;
}

int stairwell_sample_range_3d(const Stairwell* sw, float s0, float s1,
                              Vec3* out_pts, int max) {
    if (!sw || !out_pts || max <= 0) return 0;
    Vec3 cl[STAIRWELL_CENTERLINE_MAX];
    int cn = stairwell_centerline_3d(sw, cl, STAIRWELL_CENTERLINE_MAX);
    if (cn <= 0) return 0;
    float cum[STAIRWELL_CENTERLINE_MAX];
    float total = centerline_lengths(cl, cn, cum, STAIRWELL_CENTERLINE_MAX);
    if (cn == 1 || total <= 1e-5f) {
        out_pts[0] = cl[0];
        return 1;
    }
    s0 = clampf(s0, 0.0f, 1.0f);
    s1 = clampf(s1, 0.0f, 1.0f);
    float k[STAIRWELL_CENTERLINE_MAX + 4];
    int kn = 0;
    k[kn++] = s0;
    bool up = s1 >= s0;
    if (up) {
        for (int i = 0; i < cn; i++) {
            float s = cum[i] / total;
            if (s > s0 + 1e-4f && s < s1 - 1e-4f) k[kn++] = s;
        }
    } else {
        for (int i = cn - 1; i >= 0; i--) {
            float s = cum[i] / total;
            if (s < s0 - 1e-4f && s > s1 + 1e-4f) k[kn++] = s;
        }
    }
    if (fabsf(s1 - s0) > 1e-4f) k[kn++] = s1;
    int n = 0;
    for (int i = 0; i < kn && n < max; i++) {
        Vec3 p = centerline_point_at(cl, cum, cn, total, k[i]);
        if (n > 0 && v3_dist_2d(out_pts[n - 1], p) < 0.01f) continue;
        out_pts[n++] = p;
    }
    return n;
}

bool level_place_player(Level* level, Vec2 pos, float heading) {
    if (!level || !isfinite(pos.x) || !isfinite(pos.y) ||
        !isfinite(heading)) {
        return false;
    }
    level->player_present = true;
    level->player_pos = pos;
    level->player_heading = heading;
    return true;
}

bool level_remove_player(Level* level) {
    if (!level || !level->player_present) return false;
    level->player_present = false;
    level->player_pos = v2(0.0f, 0.0f);
    level->player_heading = 0.0f;
    return true;
}

Rect level_stairs_rect(const Stairs* stairs) {
    return (Rect){
        stairs->pos,
        { stairs->pos.x + stairs->width, stairs->pos.y + stairs->length },
    };
}

float wall_length(const Wall* wall) {
    return v2_dist(wall->a, wall->b);
}

int level_add_room(Level* level, const char* name, RoomColor color,
                   const Rect* rects, int rect_count) {
    if (!level || rect_count <= 0) return -1;
    if (level->room_count >= LEVEL_MAX_ROOMS) return -1;
    RoomRegion* room = &level->rooms[level->room_count];
    memset(room, 0, sizeof *room);
    sanitize_label(room->name, sizeof room->name, name ? name : "Room");
    room->color = (color >= 0 && color < ROOM_COLOR_COUNT) ? color
                                                           : ROOM_COLOR_NONE;
    if (rect_count > ROOM_MAX_RECTS) rect_count = ROOM_MAX_RECTS;
    for (int i = 0; i < rect_count; i++) {
        if (rects[i].max.x <= rects[i].min.x ||
            rects[i].max.y <= rects[i].min.y) {
            continue;
        }
        room->rects[room->rect_count++] = rects[i];
    }
    if (room->rect_count == 0) return -1;
    return level->room_count++;
}

int level_room_at(const Level* level, Vec2 p) {
    if (!level) return -1;
    for (int i = 0; i < level->room_count; i++) {
        const RoomRegion* room = &level->rooms[i];
        for (int k = 0; k < room->rect_count; k++) {
            if (rect_contains(room->rects[k], p)) return i;
        }
    }
    return -1;
}

bool level_set_room_color(Level* level, int room_index, RoomColor color) {
    if (!level || room_index < 0 || room_index >= level->room_count) {
        return false;
    }
    if (color < 0 || color >= ROOM_COLOR_COUNT) return false;
    level->rooms[room_index].color = color;
    return true;
}

bool level_set_door_color(Level* level, int door_index, DoorColor color) {
    if (!level || door_index < 0 || door_index >= level->door_count) {
        return false;
    }
    if (color < 0 || color >= DOOR_COLOR_COUNT) return false;
    level->doors[door_index].color = color;
    return true;
}

int level_add_ladder(Level* level, int low_floor, int high_floor, Vec2 pos,
                     Vec2 entry_low, Vec2 entry_high, bool horizontal) {
    if (!level || low_floor < 0 || high_floor >= LEVEL_MAX_FLOORS ||
        low_floor >= high_floor) {
        return -1;
    }
    if (level->ladder_count >= LEVEL_MAX_LADDERS) return -1;
    level->ladders[level->ladder_count] =
        (Ladder){ low_floor, high_floor, pos, entry_low, entry_high,
                  horizontal };
    return level->ladder_count++;
}

bool ladder_visible_on(const Ladder* ladder, int floor) {
    return ladder && (floor == ladder->low_floor || floor == ladder->high_floor);
}

bool level_vis_init_bounds(Level* level, Rect bounds, float cell) {
    if (!level || cell < 1.0f) return false;
    memset(&level->vis, 0, sizeof level->vis);
    float margin = cell * 2.0f;
    float x0 = floorf((bounds.min.x - margin) / cell) * cell;
    float y0 = floorf((bounds.min.y - margin) / cell) * cell;
    float x1 = ceilf((bounds.max.x + margin) / cell) * cell;
    float y1 = ceilf((bounds.max.y + margin) / cell) * cell;
    int cols = (int)ceilf((x1 - x0) / cell);
    int rows = (int)ceilf((y1 - y0) / cell);
    if (cols <= 0 || rows <= 0 || cols * rows > VIS_MAX_CELLS) return false;
    level->vis.initialized = true;
    level->vis.origin = v2(x0, y0);
    level->vis.cols = cols;
    level->vis.rows = rows;
    level->vis.cell = cell;
    memset(level->vis.visible, 1, (size_t)cols * (size_t)rows);
    return true;
}

bool level_vis_is_visible(const Level* level, Vec2 world) {
    if (!level || !level->vis.initialized) return true;
    const VisGrid* vis = &level->vis;
    int col = (int)floorf((world.x - vis->origin.x) / vis->cell);
    int row = (int)floorf((world.y - vis->origin.y) / vis->cell);
    if (col < 0 || row < 0 || col >= vis->cols || row >= vis->rows) return true;
    return vis->visible[row * vis->cols + col] != 0;
}

bool level_vis_set_cell(Level* level, int col, int row, bool visible) {
    if (!level || !level->vis.initialized) return false;
    VisGrid* vis = &level->vis;
    if (col < 0 || row < 0 || col >= vis->cols || row >= vis->rows) return false;
    uint8_t value = visible ? 1 : 0;
    int idx = row * vis->cols + col;
    if (vis->visible[idx] == value) return false;
    vis->visible[idx] = value;
    return true;
}

int level_vis_set_rect(Level* level, Rect world_rect, bool visible) {
    if (!level || !level->vis.initialized) return 0;
    VisGrid* vis = &level->vis;
    int c0 = (int)floorf((world_rect.min.x - vis->origin.x) / vis->cell);
    int r0 = (int)floorf((world_rect.min.y - vis->origin.y) / vis->cell);
    int c1 = (int)ceilf((world_rect.max.x - vis->origin.x) / vis->cell);
    int r1 = (int)ceilf((world_rect.max.y - vis->origin.y) / vis->cell);
    int changed = 0;
    for (int r = r0; r < r1; r++) {
        for (int c = c0; c < c1; c++) {
            if (c < 0 || r < 0 || c >= vis->cols || r >= vis->rows) continue;
            Vec2 center = v2(vis->origin.x + (c + 0.5f) * vis->cell,
                             vis->origin.y + (r + 0.5f) * vis->cell);
            if (!rect_contains(world_rect, center)) continue;
            if (level_vis_set_cell(level, c, r, visible)) changed++;
        }
    }
    return changed;
}

int level_vis_set_room(Level* level, int room_index, bool visible) {
    if (!level || room_index < 0 || room_index >= level->room_count) return 0;
    int changed = 0;
    const RoomRegion* room = &level->rooms[room_index];
    for (int i = 0; i < room->rect_count; i++) {
        changed += level_vis_set_rect(level, room->rects[i], visible);
    }
    return changed;
}

int level_vis_set_all(Level* level, bool visible) {
    if (!level || !level->vis.initialized) return 0;
    int total = level->vis.cols * level->vis.rows;
    int changed = 0;
    for (int i = 0; i < total; i++) {
        uint8_t value = visible ? 1 : 0;
        if (level->vis.visible[i] != value) {
            level->vis.visible[i] = value;
            changed++;
        }
    }
    return changed;
}

void level_vis_counts(const Level* level, int* out_visible, int* out_total) {
    int visible = 0;
    int total = 0;
    if (level && level->vis.initialized) {
        total = level->vis.cols * level->vis.rows;
        for (int i = 0; i < total; i++) visible += level->vis.visible[i] != 0;
    }
    if (out_visible) *out_visible = visible;
    if (out_total) *out_total = total;
}

bool level_save(const Level* level, const char* path, LevelError* err) {
    if (err) err->message[0] = '\0';
    if (!level || !path) {
        set_error(err, "invalid argument");
        return false;
    }

    char tmp[4096];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof tmp) {
        set_error(err, "path too long");
        return false;
    }

    FILE* f = fopen(tmp, "wb");
    if (!f) {
        set_error(err, "cannot open %s: %s", tmp, strerror(errno));
        return false;
    }

    bool ok = fprintf(f, "ink-level 5\n") >= 0;

    for (int i = 0; ok && i < level->shape_count; i++) {
        const Shape* shape = &level->shapes[i];
        ok = fprintf(f, "shape %" PRIu32 " %d 0\n", shape->id,
                     shape->closed ? 1 : 0) >= 0;
    }
    for (int i = 0; ok && i < level->wall_count; i++) {
        const Wall* w = &level->walls[i];
        if (w->detail) {
            ok = fprintf(f,
                         "wall %" PRIu32 " %" PRIu32 " %.3f %.3f %.3f %.3f 1\n",
                         w->id, w->shape, w->a.x, w->a.y, w->b.x, w->b.y) >= 0;
        } else {
            ok = fprintf(f, "wall %" PRIu32 " %" PRIu32 " %.3f %.3f %.3f %.3f\n",
                         w->id, w->shape, w->a.x, w->a.y, w->b.x, w->b.y) >= 0;
        }
    }
    for (int i = 0; ok && i < level->door_count; i++) {
        const Door* d = &level->doors[i];
        ok = fprintf(f, "door %d %" PRIu32 " %.3f %.3f %d\n",
                     (int)d->color, d->wall, d->t, d->width,
                     d->hidden ? 1 : 0) >= 0;
    }
    for (int i = 0; ok && i < level->label_count; i++) {
        const Label* label = &level->labels[i];
        char text[LEVEL_LABEL_LEN];
        sanitize_label(text, sizeof text, label->text);
        ok = fprintf(f, "label %.3f %.3f %.3f %s\n",
                     label->pos.x, label->pos.y, label->size, text) >= 0;
    }
    for (int i = 0; ok && i < level->stairs_count; i++) {
        const Stairs* s = &level->stairs[i];
        ok = fprintf(f, "stairs %.3f %.3f %d %d %.3f %.3f %d %d %.3f %.3f\n",
                     s->pos.x, s->pos.y, (int)s->dir, s->steps,
                     s->width, s->length, s->bottom ? 1 : 0, (int)s->fade,
                     s->min_alpha, s->max_alpha) >= 0;
    }
    for (int i = 0; ok && i < level->teleport_count; i++) {
        const Teleport* t = &level->teleports[i];
        ok = fprintf(f, "teleport %d %d %.3f %.3f %.3f %.3f\n",
                     t->link, t->green ? 1 : 0, t->rect.min.x, t->rect.min.y,
                     t->rect.max.x, t->rect.max.y) >= 0;
    }
    for (int i = 0; ok && i < level->stair_flight_count; i++) {
        const StairFlight* s = &level->stair_flights[i];
        ok = fprintf(f,
                     "stair_flight %d %d %d %d %d %.3f %.3f %.3f %.3f %.3f %.3f\n",
                     s->from_floor, s->from_mid ? 1 : 0, s->to_floor,
                     s->to_mid ? 1 : 0, (int)s->dir, s->entry.min.x,
                     s->entry.min.y, s->entry.max.x, s->entry.max.y, s->exit.x,
                     s->exit.y) >= 0;
    }
    for (int i = 0; ok && i < level->stairwell_count; i++) {
        const Stairwell* sw = &level->stairwells[i];
        ok = fprintf(f, "stairwell %d %d %d %d %.3f %.3f %d", sw->low_floor,
                     sw->high_floor, (int)sw->preset, (int)sw->fade,
                     sw->min_alpha, sw->max_alpha, sw->flight_count) >= 0;
        for (int k = 0; ok && k < sw->flight_count; k++) {
            const StairwellFlight* fl = &sw->flights[k];
            ok = fprintf(f, " %.3f %.3f %.3f %.3f %d %d %.3f %.3f",
                         fl->rect.min.x, fl->rect.min.y, fl->rect.max.x,
                         fl->rect.max.y, (int)fl->dir, fl->steps, fl->z_low,
                         fl->z_high) >= 0;
        }
        for (int k = 0; ok && k < sw->landing_count; k++) {
            const StairwellLanding* ld = &sw->landings[k];
            ok = fprintf(f, " %.3f %.3f %.3f %.3f %.3f", ld->rect.min.x,
                         ld->rect.min.y, ld->rect.max.x, ld->rect.max.y,
                         ld->z) >= 0;
        }
        if (ok) ok = fprintf(f, "\n") >= 0;
    }
    for (int i = 0; ok && i < level->room_count; i++) {
        const RoomRegion* room = &level->rooms[i];
        char name[LEVEL_LABEL_LEN];
        sanitize_label(name, sizeof name, room->name);
        ok = fprintf(f, "room_region %d %d", (int)room->color,
                     room->rect_count) >= 0;
        for (int k = 0; ok && k < room->rect_count; k++) {
            ok = fprintf(f, " %.3f %.3f %.3f %.3f", room->rects[k].min.x,
                         room->rects[k].min.y, room->rects[k].max.x,
                         room->rects[k].max.y) >= 0;
        }
        if (ok) ok = fprintf(f, " | %s\n", name) >= 0;
    }
    for (int i = 0; ok && i < level->ladder_count; i++) {
        const Ladder* ld = &level->ladders[i];
        ok = fprintf(f,
                     "ladder %d %d %.3f %.3f %.3f %.3f %.3f %.3f %d\n",
                     ld->low_floor, ld->high_floor, ld->pos.x, ld->pos.y,
                     ld->entry_low.x, ld->entry_low.y, ld->entry_high.x,
                     ld->entry_high.y, ld->horizontal ? 1 : 0) >= 0;
    }
    if (ok && level->nav_seed_present) {
        ok = fprintf(f, "nav_seed %.3f %.3f\n", level->nav_seed.x,
                     level->nav_seed.y) >= 0;
    }
    if (ok && level->vis.initialized) {
        const VisGrid* vis = &level->vis;
        int total = vis->cols * vis->rows;
        int pairs = 0;
        for (int i = 0; i < total;) {
            uint8_t v = vis->visible[i];
            while (i < total && vis->visible[i] == v) i++;
            pairs++;
        }
        ok = fprintf(f, "visgrid %.3f %.3f %d %d %.3f %d", vis->origin.x,
                     vis->origin.y, vis->cols, vis->rows, vis->cell,
                     pairs) >= 0;
        for (int i = 0; ok && i < total;) {
            uint8_t v = vis->visible[i];
            int start = i;
            while (i < total && vis->visible[i] == v) i++;
            ok = fprintf(f, " %d:%d", (int)v, i - start) >= 0;
        }
        if (ok) ok = fprintf(f, "\n") >= 0;
    }
    if (ok && level->player_present) {
        if (level->player_z_set &&
            fabsf(level->player_z - roundf(level->player_z)) > 0.001f) {
            ok = fprintf(f, "player %.3f %.3f %.4f %.4f\n",
                         level->player_pos.x, level->player_pos.y,
                         level->player_heading, level->player_z) >= 0;
        } else {
            ok = fprintf(f, "player %.3f %.3f %.4f\n", level->player_pos.x,
                         level->player_pos.y, level->player_heading) >= 0;
        }
    }
    if (ok && level->onion.image_present && level->onion.image_path[0]) {
        const OnionSkin* o = &level->onion;
        ok = fprintf(f,
                     "onion_image %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %s\n",
                     o->image_show ? 1 : 0, o->image_alpha, o->image_scale,
                     o->image_offset.x, o->image_offset.y, o->image_fit.min.x,
                     o->image_fit.min.y, o->image_fit.max.x, o->image_fit.max.y,
                     o->image_path) >= 0;
    }
    if (ok && level->onion.image_present && level->onion.image_pivot_set) {
        ok = fprintf(f, "onion_pivot %.3f %.3f\n",
                     level->onion.image_pivot.x,
                     level->onion.image_pivot.y) >= 0;
    }
    if (ok && level->onion.floor_index >= 0) {
        ok = fprintf(f, "onion_floor %d %.4f\n", level->onion.floor_index,
                     level->onion.floor_alpha) >= 0;
    }

    int write_errno = 0;
    if (ok && fflush(f) != 0) {
        ok = false;
        write_errno = errno;
    }
    if (ok && ferror(f)) {
        ok = false;
        write_errno = errno;
    }
    if (fclose(f) != 0) {
        ok = false;
        if (write_errno == 0) write_errno = errno;
    }

    if (!ok) {
        remove(tmp);
        if (write_errno == 0) write_errno = EIO;
        set_error(err, "cannot write %s: %s", path, strerror(write_errno));
        return false;
    }
    if (rename(tmp, path) != 0) {
        int rename_errno = errno;
        remove(tmp);
        set_error(err, "cannot replace %s: %s", path, strerror(rename_errno));
        return false;
    }
    return true;
}

bool level_load(Level* level, const char* path, LevelError* err) {
    if (err) err->message[0] = '\0';
    if (!level || !path) {
        set_error(err, "invalid argument");
        return false;
    }

    FILE* f = fopen(path, "rb");
    if (!f) {
        set_error(err, "line 1: cannot open %s: %s", path, strerror(errno));
        return false;
    }

    Level tmp;
    level_init(&tmp);
    int door_lines[LEVEL_MAX_DOORS];
    int wall_lines[LEVEL_MAX_WALLS];
    int shape_lines[LEVEL_MAX_SHAPES];
    int version = 0;
    char buf[LOAD_LINE_MAX];
    int line_no = 0;
    bool saw_header = false;
    bool ok = true;

    while (ok && fgets(buf, sizeof buf, f)) {
        line_no++;
        size_t len = strlen(buf);
        if (len == sizeof buf - 1 && buf[len - 1] != '\n' && !feof(f)) {
            ok = fail_line(err, line_no, "line too long");
            break;
        }

        char* p = buf;
        while (*p == ' ' || *p == '\t' || *p == '\r') p++;
        if (*p == '\0' || *p == '\n' || *p == '#') continue;

        char* save = NULL;
        char* tag = strtok_r(p, " \t\r\n", &save);
        if (!tag) continue;

        if (!saw_header) {
            char* version_text = next_token(&save);
            char* extra = next_token(&save);
            if (strcmp(tag, "ink-level") != 0 || !version_text || extra ||
                (strcmp(version_text, "1") != 0 &&
                 strcmp(version_text, "2") != 0 &&
                 strcmp(version_text, "3") != 0 &&
                 strcmp(version_text, "4") != 0 &&
                 strcmp(version_text, "5") != 0)) {
                ok = fail_line(err, line_no,
                               "expected ink-level 1, 2, 3, 4, or 5");
                break;
            }
            version = version_text[0] - '0';
            saw_header = true;
            continue;
        }

        if (strcmp(tag, "shape") == 0) {
            uint32_t id;
            int closed, fill;
            if (version < 2) {
                ok = fail_line(err, line_no,
                               "shape record requires ink-level 2 or later");
                break;
            }
            if (!read_uint(&save, &id) || !read_int(&save, &closed) ||
                !read_int(&save, &fill) || next_token(&save)) {
                ok = fail_line(err, line_no, "malformed shape record");
                break;
            }
            if (id == 0) {
                ok = fail_line(err, line_no, "shape id must be non-zero");
                break;
            }
            if (closed != 0 && closed != 1) {
                ok = fail_line(err, line_no, "bad shape closed flag");
                break;
            }
            /* The fill column is a legacy paint choice. The empty look
               ignores it, so an old level loads with its outlines intact. */
            (void)fill;
            if (tmp.shape_count >= LEVEL_MAX_SHAPES) {
                ok = fail_line(err, line_no, "too many shapes");
                break;
            }
            if (shape_index_by_id(&tmp, id) >= 0) {
                ok = fail_line(err, line_no, "duplicate shape id");
                break;
            }
            shape_lines[tmp.shape_count] = line_no;
            tmp.shapes[tmp.shape_count++] = (Shape){ id, closed != 0 };
        } else if (strcmp(tag, "wall") == 0) {
            uint32_t id, shape = 0;
            float x1, y1, x2, y2;
            if (!read_uint(&save, &id)) {
                ok = fail_line(err, line_no, "malformed wall record");
                break;
            }
            if (version >= 2 && !read_uint(&save, &shape)) {
                ok = fail_line(err, line_no, "malformed wall record");
                break;
            }
            if (!read_float(&save, &x1) || !read_float(&save, &y1) ||
                !read_float(&save, &x2) || !read_float(&save, &y2)) {
                ok = fail_line(err, line_no, "malformed wall record");
                break;
            }
            Vec2 a = v2(x1, y1);
            Vec2 b = v2(x2, y2);
            if (id == 0) {
                ok = fail_line(err, line_no, "wall id must be non-zero");
                break;
            }
            if (tmp.wall_count >= LEVEL_MAX_WALLS) {
                ok = fail_line(err, line_no, "too many walls");
                break;
            }
            if (level_find_wall_index(&tmp, id) >= 0) {
                ok = fail_line(err, line_no, "duplicate wall id");
                break;
            }
            int detail = 0;
            char* extra = next_token(&save);
            int detail_flag = 0;
            if (extra && parse_int(extra, &detail_flag)) detail = detail_flag;
            bool zero = fabsf(b.x - a.x) <= ORTHO_EPS &&
                        fabsf(b.y - a.y) <= ORTHO_EPS;
            if (zero || (!detail && !wall_ok(a, b))) {
                ok = fail_line(err, line_no,
                               zero ? "zero-length wall" : "non-orthogonal wall");
                break;
            }
            wall_lines[tmp.wall_count] = line_no;
            tmp.walls[tmp.wall_count++] = (Wall){ id, shape, a, b, false,
                                                  detail != 0 };
        } else if (strcmp(tag, "room") == 0) {
            /* Standalone room polygons were painted areas with a colour.
               They have no place in the empty look, so the record is read
               and ignored. */
            continue;
        } else if (strcmp(tag, "door") == 0) {
            int color;
            uint32_t wall;
            float t, width;
            int hidden = 0;
            if (!read_int(&save, &color) || !read_uint(&save, &wall) ||
                !read_float(&save, &t) || !read_float(&save, &width)) {
                ok = fail_line(err, line_no, "malformed door record");
                break;
            }
            char* extra = next_token(&save);
            int hidden_flag = 0;
            if (extra && parse_int(extra, &hidden_flag)) hidden = hidden_flag;
            if (color < 0 || color >= DOOR_COLOR_COUNT) {
                ok = fail_line(err, line_no, "bad door color");
                break;
            }
            if (tmp.door_count >= LEVEL_MAX_DOORS) {
                ok = fail_line(err, line_no, "too many doors");
                break;
            }
            door_lines[tmp.door_count] = line_no;
            tmp.doors[tmp.door_count++] =
                (Door){ wall, t, width, (DoorColor)color, false, hidden != 0 };
        } else if (strcmp(tag, "label") == 0) {
            float x, y, size;
            if (!read_float(&save, &x) || !read_float(&save, &y) ||
                !read_float(&save, &size)) {
                ok = fail_line(err, line_no, "malformed label record");
                break;
            }
            char* text = save;
            while (*text == ' ' || *text == '\t') text++;
            size_t text_len = strlen(text);
            while (text_len > 0 &&
                   (text[text_len - 1] == '\n' || text[text_len - 1] == '\r')) {
                text[--text_len] = '\0';
            }
            if (tmp.label_count >= LEVEL_MAX_LABELS) {
                ok = fail_line(err, line_no, "too many labels");
                break;
            }
            Label* label = &tmp.labels[tmp.label_count++];
            label->pos = v2(x, y);
            label->size = isfinite(size) && size >= 6.0f ? size : 6.0f;
            copy_label_text(label->text, text);
        } else if (strcmp(tag, "stairs") == 0) {
            float x = 0, y = 0, width = 0, length = 0;
            int dir, steps;
            if (!read_float(&save, &x) || !read_float(&save, &y) ||
                !read_int(&save, &dir) || !read_int(&save, &steps) ||
                (version >= 3 && (!read_float(&save, &width) ||
                                  !read_float(&save, &length)))) {
                ok = fail_line(err, line_no, "malformed stairs record");
                break;
            }
            /* Prototype builds append which end of the run is the bottom.
               Later records add the fade shape and its two opacities. Old
               files omit any of them, so each tail field is optional. */
            int bottom = 0;
            int fade = STAIR_FADE_LINEAR;
            float min_alpha = STAIR_ALPHA_MIN;
            float max_alpha = STAIR_ALPHA_MAX;
            char* extra = next_token(&save);
            if (extra) {
                if (!parse_int(extra, &bottom)) {
                    ok = fail_line(err, line_no, "malformed stairs record");
                    break;
                }
                extra = next_token(&save);
                if (extra) {
                    if (!parse_int(extra, &fade)) {
                        ok = fail_line(err, line_no, "malformed stairs record");
                        break;
                    }
                    char* tok_min = next_token(&save);
                    if (tok_min) {
                        char* tok_max = next_token(&save);
                        if (!tok_max || !parse_float(tok_min, &min_alpha) ||
                            !parse_float(tok_max, &max_alpha) ||
                            next_token(&save)) {
                            ok = fail_line(err, line_no, "malformed stairs record");
                            break;
                        }
                    }
                }
            }
            if (fade < 0 || fade >= STAIR_FADE_COUNT) {
                ok = fail_line(err, line_no, "bad stairs falloff");
                break;
            }
            min_alpha = clampf(min_alpha, 0.0f, 1.0f);
            max_alpha = clampf(max_alpha, 0.0f, 1.0f);
            if (min_alpha > max_alpha) {
                float swap = min_alpha;
                min_alpha = max_alpha;
                max_alpha = swap;
            }
            if (dir != STAIRS_H && dir != STAIRS_V) {
                ok = fail_line(err, line_no, "bad stairs direction");
                break;
            }
            if (tmp.stairs_count >= LEVEL_MAX_STAIRS) {
                ok = fail_line(err, line_no, "too many stairs");
                break;
            }
            int kept_steps = clamp_steps(steps);
            if (version < 3) {
                /* Version 1 and 2 stored the centre and derived the size from
                   the step count. Convert to the explicit min-corner box. */
                float run = (float)kept_steps * STAIR_STEP_DEPTH;
                width = dir == STAIRS_V ? STAIR_WIDTH : run;
                length = dir == STAIRS_V ? run : STAIR_WIDTH;
                x -= width * 0.5f;
                y -= length * 0.5f;
            }
            Rect box = { { x, y }, { x + width, y + length } };
            if (!stairs_footprint_ok(box)) {
                ok = fail_line(err, line_no, "bad stairs footprint");
                break;
            }
            tmp.stairs[tmp.stairs_count++] =
                (Stairs){ box.min, width, length, kept_steps, (StairsDir)dir,
                          bottom != 0, (StairFade)fade, min_alpha, max_alpha,
                          false };
        } else if (strcmp(tag, "teleport") == 0) {
            int link = 0, green = 0;
            float x0, y0, x1, y1;
            if (!read_int(&save, &link) || !read_int(&save, &green) ||
                !read_float(&save, &x0) || !read_float(&save, &y0) ||
                !read_float(&save, &x1) || !read_float(&save, &y1) ||
                next_token(&save)) {
                ok = fail_line(err, line_no, "malformed teleport record");
                break;
            }
            Rect rect = { { x0, y0 }, { x1, y1 } };
            if (link <= 0 || (green != 0 && green != 1) ||
                !teleport_rect_ok(rect)) {
                ok = fail_line(err, line_no, "bad teleport record");
                break;
            }
            if (tmp.teleport_count >= LEVEL_MAX_TELEPORTS) {
                ok = fail_line(err, line_no, "too many teleports");
                break;
            }
            tmp.teleports[tmp.teleport_count++] =
                (Teleport){ rect, link, green != 0, false };
        } else if (strcmp(tag, "stair_flight") == 0) {
            int from_floor = 0, from_mid = 0, to_floor = 0, to_mid = 0;
            int dir = 0;
            float x0, y0, x1, y1, ex, ey;
            if (version < 4) {
                ok = fail_line(err, line_no,
                               "stair_flight requires ink-level 4 or later");
                break;
            }
            if (!read_int(&save, &from_floor) || !read_int(&save, &from_mid) ||
                !read_int(&save, &to_floor) || !read_int(&save, &to_mid) ||
                !read_int(&save, &dir) || !read_float(&save, &x0) ||
                !read_float(&save, &y0) || !read_float(&save, &x1) ||
                !read_float(&save, &y1) || !read_float(&save, &ex) ||
                !read_float(&save, &ey) || next_token(&save)) {
                ok = fail_line(err, line_no, "malformed stair_flight record");
                break;
            }
            Rect entry = { { x0, y0 }, { x1, y1 } };
            if ((from_mid != 0 && from_mid != 1) ||
                (to_mid != 0 && to_mid != 1) ||
                !stair_flight_ok(from_floor, from_mid != 0, to_floor,
                                 to_mid != 0, (StairFlightDir)dir, entry,
                                 v2(ex, ey))) {
                ok = fail_line(err, line_no, "bad stair_flight record");
                break;
            }
            if (tmp.stair_flight_count >= LEVEL_MAX_STAIR_FLIGHTS) {
                ok = fail_line(err, line_no, "too many stair flights");
                break;
            }
            tmp.stair_flights[tmp.stair_flight_count++] =
                (StairFlight){ from_floor, to_floor, from_mid != 0,
                               to_mid != 0, (StairFlightDir)dir, entry,
                               v2(ex, ey) };
        } else if (strcmp(tag, "stair_connector") == 0) {
            /* Legacy bidirectional connectors were replaced by procedural 3D
               stairwells. Old files still load; the record is ignored. */
            continue;
        } else if (strcmp(tag, "stairwell") == 0) {
            int low_floor = 0, high_floor = 0, preset = 0, fade = 0;
            int flight_count = 0;
            float min_alpha = 0.0f, max_alpha = 1.0f;
            if (version < 4) {
                ok = fail_line(err, line_no,
                               "stairwell requires ink-level 4 or later");
                break;
            }
            if (!read_int(&save, &low_floor) || !read_int(&save, &high_floor) ||
                !read_int(&save, &preset) || !read_int(&save, &fade) ||
                !read_float(&save, &min_alpha) ||
                !read_float(&save, &max_alpha) ||
                !read_int(&save, &flight_count) || flight_count < 1 ||
                flight_count > STAIRWELL_MAX_FLIGHTS) {
                ok = fail_line(err, line_no, "malformed stairwell record");
                break;
            }
            Stairwell sw;
            memset(&sw, 0, sizeof sw);
            sw.low_floor = low_floor;
            sw.high_floor = high_floor;
            sw.preset = (StairwellPreset)preset;
            sw.fade = (StairFade)fade;
            sw.min_alpha = min_alpha;
            sw.max_alpha = max_alpha;
            sw.flight_count = flight_count;
            sw.landing_count = flight_count - 1;
            bool fields_ok = true;
            for (int k = 0; k < flight_count && fields_ok; k++) {
                float x0, y0, x1, y1, z0, z1;
                int dir = 0, steps = 0;
                if (!read_float(&save, &x0) || !read_float(&save, &y0) ||
                    !read_float(&save, &x1) || !read_float(&save, &y1) ||
                    !read_int(&save, &dir) || !read_int(&save, &steps) ||
                    !read_float(&save, &z0) || !read_float(&save, &z1)) {
                    fields_ok = false;
                    break;
                }
                sw.flights[k] = (StairwellFlight){
                    (Rect){ { x0, y0 }, { x1, y1 } }, (StairClimbDir)dir,
                    steps, z0, z1 };
            }
            for (int k = 0; k < sw.landing_count && fields_ok; k++) {
                float x0, y0, x1, y1, z;
                if (!read_float(&save, &x0) || !read_float(&save, &y0) ||
                    !read_float(&save, &x1) || !read_float(&save, &y1) ||
                    !read_float(&save, &z)) {
                    fields_ok = false;
                    break;
                }
                sw.landings[k] = (StairwellLanding){
                    (Rect){ { x0, y0 }, { x1, y1 } }, z };
            }
            if (!fields_ok || next_token(&save)) {
                ok = fail_line(err, line_no, "malformed stairwell record");
                break;
            }
            if (!level_stairwell_valid(&sw)) {
                ok = fail_line(err, line_no, "bad stairwell record");
                break;
            }
            if (level_add_stairwell(&tmp, &sw) < 0) {
                ok = fail_line(err, line_no, "too many stairwells");
                break;
            }
        } else if (strcmp(tag, "player") == 0) {
            float x = 0, y = 0, heading = 0;
            float z = 0.0f;
            bool z_set = false;
            if (!read_float(&save, &x) || !read_float(&save, &y) ||
                !read_float(&save, &heading)) {
                ok = fail_line(err, line_no, "malformed player record");
                break;
            }
            char* extra = next_token(&save);
            if (extra) {
                if (!parse_float(extra, &z)) {
                    ok = fail_line(err, line_no, "malformed player record");
                    break;
                }
                z_set = true;
                if (next_token(&save)) {
                    ok = fail_line(err, line_no, "malformed player record");
                    break;
                }
            }
            if (!isfinite(x) || !isfinite(y) || !isfinite(heading) ||
                !isfinite(z)) {
                ok = fail_line(err, line_no, "malformed player record");
                break;
            }
            tmp.player_present = true;
            tmp.player_pos = v2(x, y);
            tmp.player_heading = heading;
            tmp.player_z = z_set ? z : 0.0f;
            tmp.player_z_set = z_set;
        } else if (strcmp(tag, "onion_image") == 0) {
            int show = 0;
            float alpha = 0, scale = 1;
            float ox = 0, oy = 0;
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            if (!read_int(&save, &show) || !read_float(&save, &alpha) ||
                !read_float(&save, &scale) || !read_float(&save, &ox) ||
                !read_float(&save, &oy) || !read_float(&save, &x0) ||
                !read_float(&save, &y0) || !read_float(&save, &x1) ||
                !read_float(&save, &y1) ||
                !isfinite(alpha) || !isfinite(scale) || !isfinite(ox) ||
                !isfinite(oy) || !isfinite(x0) || !isfinite(y0) ||
                !isfinite(x1) || !isfinite(y1) || scale <= 0.0f) {
                ok = fail_line(err, line_no, "malformed onion_image record");
                break;
            }
            char* raw = save;
            if (!raw) {
                ok = fail_line(err, line_no, "malformed onion_image record");
                break;
            }
            while (*raw == ' ' || *raw == '\t' || *raw == '\r') raw++;
            size_t path_len = strlen(raw);
            while (path_len > 0 &&
                   (raw[path_len - 1] == '\n' || raw[path_len - 1] == '\r')) {
                raw[--path_len] = '\0';
            }
            if (path_len == 0 || path_len >= LEVEL_ONION_PATH_LEN) {
                ok = fail_line(err, line_no, "bad onion_image path");
                break;
            }
            tmp.onion.image_present = true;
            tmp.onion.image_show = show != 0;
            tmp.onion.image_alpha = clampf(alpha, 0.0f, 1.0f);
            tmp.onion.image_scale = scale;
            tmp.onion.image_offset = v2(ox, oy);
            tmp.onion.image_fit = (Rect){ { x0, y0 }, { x1, y1 } };
            snprintf(tmp.onion.image_path, sizeof tmp.onion.image_path, "%s",
                     raw);
        } else if (strcmp(tag, "onion_pivot") == 0) {
            float x = 0, y = 0;
            if (!read_float(&save, &x) || !read_float(&save, &y) ||
                next_token(&save) || !isfinite(x) || !isfinite(y)) {
                ok = fail_line(err, line_no, "malformed onion_pivot record");
                break;
            }
            tmp.onion.image_pivot = v2(x, y);
            tmp.onion.image_pivot_set = true;
        } else if (strcmp(tag, "onion_floor") == 0) {
            int index = -1;
            float alpha = 0.25f;
            if (!read_int(&save, &index) || !read_float(&save, &alpha) ||
                next_token(&save) || !isfinite(alpha)) {
                ok = fail_line(err, line_no, "malformed onion_floor record");
                break;
            }
            tmp.onion.floor_index = index;
            tmp.onion.floor_alpha = clampf(alpha, 0.0f, 1.0f);
        } else if (strcmp(tag, "room_region") == 0) {
            int color, count;
            if (version < 5 || !read_int(&save, &color) ||
                !read_int(&save, &count) || count <= 0 ||
                count > ROOM_MAX_RECTS || color < 0 ||
                color >= ROOM_COLOR_COUNT) {
                ok = fail_line(err, line_no, "malformed room_region record");
                break;
            }
            Rect rects[ROOM_MAX_RECTS];
            bool bad = false;
            for (int k = 0; k < count; k++) {
                if (!read_float(&save, &rects[k].min.x) ||
                    !read_float(&save, &rects[k].min.y) ||
                    !read_float(&save, &rects[k].max.x) ||
                    !read_float(&save, &rects[k].max.y)) {
                    bad = true;
                    break;
                }
            }
            if (bad) {
                ok = fail_line(err, line_no, "malformed room_region rects");
                break;
            }
            char* pipe = strchr(save, '|');
            char* name = pipe ? pipe + 1 : save;
            while (*name == ' ' || *name == '\t') name++;
            size_t name_len = strlen(name);
            while (name_len > 0 &&
                   (name[name_len - 1] == '\n' || name[name_len - 1] == '\r')) {
                name[--name_len] = '\0';
            }
            if (level_add_room(&tmp, name, (RoomColor)color, rects, count) < 0) {
                ok = fail_line(err, line_no, "too many or empty rooms");
                break;
            }
        } else if (strcmp(tag, "ladder") == 0) {
            int low, high, horizontal;
            float px, py, elx, ely, ehx, ehy;
            if (version < 5 || !read_int(&save, &low) ||
                !read_int(&save, &high) || !read_float(&save, &px) ||
                !read_float(&save, &py) || !read_float(&save, &elx) ||
                !read_float(&save, &ely) || !read_float(&save, &ehx) ||
                !read_float(&save, &ehy) || !read_int(&save, &horizontal)) {
                ok = fail_line(err, line_no, "malformed ladder record");
                break;
            }
            if (level_add_ladder(&tmp, low, high, v2(px, py), v2(elx, ely),
                                 v2(ehx, ehy), horizontal != 0) < 0) {
                ok = fail_line(err, line_no, "invalid or too many ladders");
                break;
            }
        } else if (strcmp(tag, "nav_seed") == 0) {
            float x, y;
            if (version < 5 || !read_float(&save, &x) ||
                !read_float(&save, &y)) {
                ok = fail_line(err, line_no, "malformed nav_seed record");
                break;
            }
            tmp.nav_seed_present = true;
            tmp.nav_seed = v2(x, y);
        } else if (strcmp(tag, "visgrid") == 0) {
            float ox, oy, cell;
            int cols, rows, pairs;
            if (version < 5 || !read_float(&save, &ox) ||
                !read_float(&save, &oy) || !read_int(&save, &cols) ||
                !read_int(&save, &rows) || !read_float(&save, &cell) ||
                !read_int(&save, &pairs) || cols <= 0 || rows <= 0 ||
                cell < 1.0f || cols * rows > VIS_MAX_CELLS) {
                ok = fail_line(err, line_no, "malformed visgrid record");
                break;
            }
            tmp.vis.initialized = true;
            tmp.vis.origin = v2(ox, oy);
            tmp.vis.cols = cols;
            tmp.vis.rows = rows;
            tmp.vis.cell = cell;
            memset(tmp.vis.visible, 1, (size_t)cols * (size_t)rows);
            int at = 0;
            bool vis_bad = false;
            for (int p = 0; p < pairs; p++) {
                char* pair = next_token(&save);
                int value = 1;
                int len = 0;
                char* colon = pair ? strchr(pair, ':') : NULL;
                if (!colon) {
                    vis_bad = true;
                    break;
                }
                *colon = '\0';
                if (!parse_int(pair, &value) ||
                    !parse_int(colon + 1, &len) || len < 0 ||
                    at + len > cols * rows) {
                    vis_bad = true;
                    break;
                }
                for (int k = 0; k < len; k++) {
                    tmp.vis.visible[at++] = value ? 1 : 0;
                }
            }
            if (vis_bad || at != cols * rows) {
                ok = fail_line(err, line_no, "malformed visgrid RLE");
                break;
            }
        } else {
            ok = fail_line(err, line_no, "unknown record '%s'", tag);
        }
    }

    if (ok && ferror(f)) ok = fail_line(err, line_no + 1, "read error");
    fclose(f);
    if (!ok) return false;

    if (!saw_header) {
        return fail_line(err, line_no + 1, "expected ink-level 1, 2, 3, 4, or 5");
    }

    if (version == 1) {
        for (int i = 0; i < tmp.wall_count; i++) {
            ShapeId shape = level_add_shape(&tmp);
            if (shape == 0) {
                return fail_line(err, 1, "too many shapes");
            }
            tmp.walls[i].shape = shape;
        }
    } else {
        for (int i = 0; i < tmp.wall_count; i++) {
            if (!level_shape_by_id_const(&tmp, tmp.walls[i].shape)) {
                return fail_line(err, wall_lines[i],
                                 "wall references unknown shape %" PRIu32,
                                 tmp.walls[i].shape);
            }
        }
        for (int i = 0; i < tmp.shape_count; i++) {
            if (!tmp.shapes[i].closed) continue;
            int walls = 0;
            for (int j = 0; j < tmp.wall_count; j++) {
                if (tmp.walls[j].shape == tmp.shapes[i].id) walls++;
            }
            if (walls < 3) {
                return fail_line(err, shape_lines[i],
                                 "closed shape needs at least three walls");
            }
        }
        /* A saved line chain whose walls form one loop is a room even if the
           chain was never explicitly closed. Normalize it on load so hover,
           rectangle union, and navigation all agree. */
        for (int i = 0; i < tmp.shape_count; i++) {
            if (tmp.shapes[i].closed) continue;
            if (shape_loop(&tmp, tmp.shapes[i].id, NULL, 0) >= 3) {
                tmp.shapes[i].closed = true;
            }
        }
    }

    for (int i = 0; i < tmp.door_count; i++) {
        if (!level_wall_by_id_const(&tmp, tmp.doors[i].wall)) {
            return fail_line(err, door_lines[i],
                             "door references unknown wall %" PRIu32,
                             tmp.doors[i].wall);
        }
        level_set_door_span(&tmp, i, tmp.doors[i].t, tmp.doors[i].width);
    }

    tmp.next_wall_id = 1;
    for (int i = 0; i < tmp.wall_count; i++) {
        if (tmp.walls[i].id >= tmp.next_wall_id) {
            tmp.next_wall_id = tmp.walls[i].id + 1;
        }
    }
    tmp.next_shape_id = 1;
    for (int i = 0; i < tmp.shape_count; i++) {
        if (tmp.shapes[i].id >= tmp.next_shape_id) {
            tmp.next_shape_id = tmp.shapes[i].id + 1;
        }
    }

    *level = tmp;
    return true;
}

bool history_init(History* history) {
    history->snapshots = malloc((size_t)HISTORY_MAX * sizeof(Level));
    if (!history->snapshots) {
        history->count = 0;
        history->cursor = 0;
        history->capacity = 0;
        return false;
    }
    history->count = 0;
    history->cursor = 0;
    history->capacity = HISTORY_MAX;
    return true;
}

void history_shutdown(History* history) {
    free(history->snapshots);
    history->snapshots = NULL;
    history->count = 0;
    history->cursor = 0;
    history->capacity = 0;
}

void history_reset(History* history, const Level* level) {
    if (!history->snapshots || history->capacity <= 0) return;
    history->snapshots[0] = *level;
    history->count = 1;
    history->cursor = 0;
}

void history_commit(History* history, const Level* level) {
    if (!history->snapshots || history->capacity <= 0) return;
    if (history->count <= 0) {
        history->snapshots[0] = *level;
        history->count = 1;
        history->cursor = 0;
        return;
    }

    int live = history->cursor + 1;
    if (live >= history->capacity) {
        memmove(&history->snapshots[0], &history->snapshots[1],
                (size_t)(history->capacity - 1) * sizeof(Level));
        live = history->capacity - 1;
    }
    history->snapshots[live] = *level;
    history->count = live + 1;
    history->cursor = live;
}

bool history_current_copy(const History* history, Level* out) {
    if (!history || !out || !history->snapshots || history->count <= 0) {
        return false;
    }
    if (history->cursor < 0 || history->cursor >= history->count) return false;
    *out = history->snapshots[history->cursor];
    return true;
}

bool history_undo(History* history, Level* level) {
    if (!history->snapshots || history->cursor <= 0) return false;
    history->cursor--;
    *level = history->snapshots[history->cursor];
    return true;
}

bool history_redo(History* history, Level* level) {
    if (!history->snapshots || history->cursor + 1 >= history->count) return false;
    history->cursor++;
    *level = history->snapshots[history->cursor];
    return true;
}

bool history_restore_current(History* history, Level* level) {
    if (!history || !history->snapshots || history->cursor < 0 ||
        history->cursor >= history->count) {
        return false;
    }
    *level = history->snapshots[history->cursor];
    return true;
}

bool history_can_undo(const History* history) {
    return history->snapshots && history->count > 0 && history->cursor > 0;
}

bool history_can_redo(const History* history) {
    return history->snapshots && history->count > 0 &&
           history->cursor + 1 < history->count;
}
