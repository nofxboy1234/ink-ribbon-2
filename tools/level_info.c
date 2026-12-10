#include <stdio.h>

#include "level.h"

static const char* FLOOR_NAME(int f) {
    static const char* names[] = { "1F", "2F", "3F" };
    return f >= 0 && f < 3 ? names[f] : "?";
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: level_info LEVEL.lvl\n");
        return 2;
    }
    Level level;
    LevelError err;
    if (!level_load(&level, argv[1], &err)) {
        fprintf(stderr, "%s: %s\n", argv[1], err.message);
        return 1;
    }
    Rect b = level_bounds(&level);
    printf("walls %d shapes %d doors %d labels %d stairs %d teleports %d "
           "stair_flights %d stairwells %d\n",
           level.wall_count, level.shape_count, level.door_count,
           level.label_count, level.stairs_count, level.teleport_count,
           level.stair_flight_count, level.stairwell_count);
    printf("bounds %.1f %.1f %.1f %.1f\n", b.min.x, b.min.y, b.max.x, b.max.y);
    for (int i = 0; i < level.shape_count; i++) {
        const Shape* shape = &level.shapes[i];
        printf("shape %u closed %d\n", shape->id, shape->closed ? 1 : 0);
    }
    for (int i = 0; i < level.door_count; i++) {
        printf("door %d wall %u width %.1f\n", i, level.doors[i].wall,
               level.doors[i].width);
    }
    for (int i = 0; i < level.teleport_count; i++) {
        const Teleport* t = &level.teleports[i];
        printf("teleport %d link %d %s %.1f %.1f %.1f %.1f\n", i, t->link,
               t->green ? "green" : "purple", t->rect.min.x, t->rect.min.y,
               t->rect.max.x, t->rect.max.y);
    }
    for (int i = 0; i < level.stairwell_count; i++) {
        const Stairwell* sw = &level.stairwells[i];
        printf("stairwell %d %s -> %s preset %d flights %d landings %d\n", i,
               FLOOR_NAME(sw->low_floor), FLOOR_NAME(sw->high_floor),
               (int)sw->preset, sw->flight_count, sw->landing_count);
        for (int k = 0; k < sw->flight_count; k++) {
            const StairwellFlight* f = &sw->flights[k];
            printf("  flight %d dir %d steps %d z %.2f -> %.2f rect %.1f %.1f "
                   "%.1f %.1f\n", k, (int)f->dir, f->steps, f->z_low,
                   f->z_high, f->rect.min.x, f->rect.min.y, f->rect.max.x,
                   f->rect.max.y);
        }
        for (int k = 0; k < sw->landing_count; k++) {
            const StairwellLanding* ld = &sw->landings[k];
            printf("  landing %d z %.2f rect %.1f %.1f %.1f %.1f\n", k, ld->z,
                   ld->rect.min.x, ld->rect.min.y, ld->rect.max.x,
                   ld->rect.max.y);
        }
    }
    for (int i = 0; i < level.stair_flight_count; i++) {
        const StairFlight* f = &level.stair_flights[i];
        printf("stair_flight %d %s%s -> %s%s dir %d entry %.1f %.1f %.1f %.1f "
               "exit %.1f %.1f\n", i, FLOOR_NAME(f->from_floor),
               f->from_mid ? "m" : "", FLOOR_NAME(f->to_floor),
               f->to_mid ? "m" : "", (int)f->dir,
               f->entry.min.x, f->entry.min.y, f->entry.max.x, f->entry.max.y,
               f->exit.x, f->exit.y);
    }
    return 0;
}
