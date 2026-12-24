#pragma once
#include <stdint.h>

struct waypoint {
    int32_t heading;
    int16_t x, height, z;
    uint8_t map_x, map_z;  // map_z bit 7 marks the start of an upper-deck gap.
};
struct course {
    int count, center_x, center_z, scale;
    uint8_t map[30][40];
    struct waypoint points[];
};
_Static_assert(sizeof(struct waypoint)==12, "Invalid course layout");

// En Persecución el final lo decide la última eliminación, no el reloj
// de la tercera vuelta. Los otros modos conservan el cierre de tres vueltas.
#ifdef CD_AUDIO
static unsigned duel FAST;
#define PURSUIT (duel==3)
#define FINISHED (PURSUIT ? race.decided : race.completed==3)
#else
#define PURSUIT 0
#define FINISHED (race.completed==3)
#endif
struct trial {
    unsigned ticks, lap_start, split, best, sign_ticks;
    unsigned times[5];
    int decided;
    int running, completed, quarter, segment, wrong_way, split_ticks, hint;
    int backwards;
    unsigned rank_sample;
    int lamp;
#ifdef CD_AUDIO
    int revs, tach, lever;
#endif
};
static struct trial race;
#ifdef CD_AUDIO
// The low eleven bits of a surface contain either a main waypoint
// (0..255) or an alternate waypoint (256..2046). The high bits are PLC signs.
enum { SIDE_FIRST=256 };
extern const struct waypoint side_points[];
static int side_id;
static inline int lap_segment(int key) {
    return key<SIDE_FIRST ? key:side_points[key-SIDE_FIRST].map_x;
}
#else
static inline int lap_segment(int key) { return key; }
#endif

static void start_trial(int count) {
    race = (struct trial){.segment=count-1};
#ifdef CD_AUDIO
    side_id=0;
#endif
}

static void trial_tick(int accelerating) {
    if (FINISHED) return;
    if (accelerating) race.running = 1;
    if (race.running) ++race.ticks;
    if (race.split_ticks) --race.split_ticks;
    // Original HUD flashes every four updates at 36 Hz. Tie it to
    // simulation time so slow frames don't postpone the warning.
    if (!race.hint) race.sign_ticks = 0;
    else if (race.sign_ticks<48) ++race.sign_ticks;
}

#ifdef CD_AUDIO
static ROM_FN void check_records(void);
#endif
static ROM_FN void record_lap(void) {
    race.split = race.ticks-race.lap_start;
#ifdef CD_AUDIO
    check_records();
#endif
    if (race.completed<5) race.times[race.completed] = race.split;
    ++race.completed;
    race.lap_start = race.ticks;
    if (!race.best || race.split<race.best) race.best = race.split;
    race.split_ticks = 144;
    race.quarter = 0;
}

// Segment 0 is the line. The final-to-first transition only counts
// after reaching all three quarters in order, as in race/contact.c.
static ROM_FN void cross_piece(int piece, int count) {
    // The PLC warning occupies the top five bits of the placement ID.
    // Ignore the no-road sentinel before decoding either field.
    if (!race.running || FINISHED || (unsigned)piece>=UINT16_MAX) return;
    int key=piece&2047;
    int segment=lap_segment(key);
    if (segment>=count) return;
#ifdef CD_AUDIO
    side_id=key<SIDE_FIRST ? 0:key;
#endif
    race.hint = piece>>11;
    if (segment==race.segment) return;
    int previous = race.segment;
    int delta = segment-previous;
    if (delta > count/2) delta -= count;
    if (delta < -count/2) delta += count;
    race.segment = segment;
    race.backwards = delta < 0;
    if (race.backwards) return;
    int quarter = segment/(count/4);
    if (quarter==race.quarter+1 && quarter<=3) race.quarter = quarter;
    if (race.quarter==3 && !segment && previous==count-1) record_lap();
}
