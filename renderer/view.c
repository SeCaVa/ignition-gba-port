#include <stddef.h>
#include "clock.h"
#include "controls.h"
#include "ground.h"
#include "parameters.h"
#include "grip.h"

enum { WIDTH = 160, HEIGHT = 106 };
enum detail { FULL, HALF, MEDIUM };
#include "reciprocal.h"
#ifdef CD_AUDIO
#include "inv16.h"
static inline int inverse(unsigned n) { return n<17 ? small_inv[n]:large_inv[n]; }
#else
static inline int inverse(unsigned n) { return inv[n]; }
#endif
static enum detail reduced;
// Frequently accessed camera state lives beside the ARM code in IWRAM.
#define FAST __attribute__((section(".iwram")))
#define ROM_FN __attribute__((section(".romcode"),long_call,noinline,optimize("Os")))
// Small helpers that every race frame calls from ROM code.
#define ARM_FN __attribute__((long_call,noinline,optimize("Os")))
// The dashboard writes OAM and OBJ VRAM through these bases. With triple
// buffering they point at copies that the VBlank interrupt transfers.
static volatile uintptr_t oam_base = 0x07000000, obj_base = 0x06014000;
#ifdef CD_AUDIO
// The three-page display stages OBJ graphics until the next VBlank.
enum { COPY_RIVALS=1, COPY_DIAL=2, COPY_CAR=4, COPY_WINDOW=8 };
static volatile unsigned obj_dirty;
#endif
static int pressure;
static FAST int cols, rows;
static FAST const int *lookup_scale;
// Keep the same field of view. Hardware scales only the Mode 4 background.
static const struct { int cols,rows,pa,pd; } modes[] __attribute__((section(".tracks"))) = {
    [FULL]   = { WIDTH, HEIGHT, 171, 170 },
    [MEDIUM] = { 144, 96, 154, 154 },
    [HALF]   = { 120, 80, 128, 128 }
};
struct vertex { int16_t x,y,z; };
struct corner { uint16_t index,u,v; };
struct triangle { struct corner p[3]; uint8_t page, transparent; };
_Static_assert(sizeof(struct triangle)==20,"Scene packing");

#include "stages.h"
#include "trial.h"
struct stage {
    const uint16_t *palette;
    const uint8_t *texture, *shade;
    const struct ground *track;
    const struct triangle *world;
    const struct vertex *vertices;
    const struct box *bounds, *blocks;
    const uint32_t *offsets;
    const uint16_t *indices;
    const struct course *course;
    const uint8_t *chart;
    const struct wall_grid *walls;
    const struct driving_line *line;
    int x,y,z,grid_x,grid_z,heading;
};
extern const struct stage stages[STAGE_COUNT];
static FAST struct stage active;
static const struct stage *const level = &active;
static FAST struct model current_car;
static unsigned circuit;
// Modo Espejo: la pista se ve reflejada y la dirección se invierte.
// La física y los rivales usan el trazado original.
static int mirror;
// El PC no tiene minimapa. En la GBA se puede ocultar con Select en la pausa.
static int hide_map;
#ifdef CD_AUDIO
static int manual_box;
static int no_obstacles,no_weather,auto_acc,chosen_track,cd_off;
enum { CD_RANDOM=7 };
static unsigned sfx_level=10;
#endif
// Cuenta atrás del PC: 200 unidades de 1/36 s (5,6 s) con el semáforo, y
// unos 3,3 s con el puesto en pantalla antes de los resultados.
enum { COUNTDOWN=400, FINISH_WAIT=240 };
static int countdown, finish_ticks, after_finish;
#define RESULTS_DUE() (FINISHED && finish_ticks>=FINISH_WAIT)
extern const uint8_t cars[11][CAR_ANGLES][4096];
static FAST volatile uint16_t *back;
static FAST int camera_x, camera_y, camera_z, distance = 760;
static FAST int pitch_c=205,pitch_s=154;
#ifdef CD_AUDIO
static int pitch_margin;
#endif
#ifdef CD_AUDIO
extern const uint16_t camera_tracks[];
#include "finish_views.h"
static unsigned finish_cam;
static int tv_driver,tv_delay,tv_yaw;
static struct tv_motion { int heading,tilt,rise,pull,pitch,reset_pitch; } tv;
#define TV_ACTIVE (finish_cam==3 && tv_driver)
// The other cars drive on in view until the results, and on the TV camera.
#define FIELD_LIVE (!RESULTS_DUE() || TV_ACTIVE)
static struct chase_state { int tilt, rise, pull, phase, fraction, rear, nose; } chase_cam;
#endif
static FAST struct body player;
static FAST int height;
static FAST int yaw, rotation_x, rotation_z, screen_x, screen_y;
static FAST int airborne, lift;
static uint16_t chain[12288];
enum { UNIT=3012 };


static int direction(void) {
    // Q20 radians times Q32 turns/radian to 1024 directions.
    return ((int64_t)player.heading*683565276 + (1LL<<41)) >> 42;
}

static int sin_turn(unsigned angle) {
    unsigned i = angle & 255;
    int value = sine[angle & 256 ? 256-i : i];
    return angle & 512 ? -value : value;
}

#include "championship.h"
#ifdef CD_AUDIO
static struct impact {
    unsigned until,immune,hits;
    int kind,x,z,h;
} impacts[6];
// Airborne states 1 and 2 belong to road jumps and falls.
enum { WEATHER_AIR=1, GAP_AIR=2, REJOIN=3, RESPAWN=4, HOP=5 };
enum { LOFTED=3, BOLT_FRAMES=24, FLIP_FRAMES=BOLT_FRAMES+15, BOLT=301, TWISTER=302 };
static struct flight {
    int up, y, spin;       // vertical speed and altitude in tenths, yaw in Q20
    unsigned start,takeoff,landed;
    struct body body;
    int mode,origin,deck,duration,end,peak;
    int speed50,bounce,down10;
    unsigned crush_until;
    int pending_piece;
} flights[6];
static unsigned flying_cpu;
// The player left the road over a crest or a ledge, not at a marked ramp.
static inline int hopping(void) { return airborne==LOFTED && flights[0].mode==HOP; }
static ROM_FN int folded(int id) {
    return (impacts[id].kind==303 && race.ticks<impacts[id].until) ||
           race.ticks<flights[id].crush_until;
}
// PC contact.c car_effect: 80 effect updates at 36 Hz.
enum { WRECK_TICKS=160 };
static ROM_FN int tumble_frame(int id) {
    const struct impact *m=impacts+id;
    unsigned t=race.ticks+WRECK_TICKS-m->until;
    return m->kind==304 && t<60 ? 1+(t>>1):0;
}
static ROM_FN void tumble_move(int id,int frame);
static ROM_FN int flip_pose(int id) {
    if (impacts[id].kind==304) {
        int f=tumble_frame(id);
        if (f) return BOLT_FRAMES+1+((f-1)>>1);
    }
    unsigned age=race.ticks-flights[id].start;
    return impacts[id].kind==BOLT && age<80 ? 1+(age*BOLT_FRAMES)/80:0;
}
static struct weather_state {
    unsigned seed,flash,until,skid_head,blast_until,brake_until;
    int amount,bolt_x,bolt_z,bolt_h,mix,boom,clatter,surface;
    unsigned vortex, touchdown, halo_until;
    unsigned skid,skid_start,front_skid,last_trace[2],front_tick;
    unsigned plume_head,plume_until,plume_seed;
    unsigned rival_until,rival_seen,rival_seed,rival_head;
    unsigned tyre_until,tyre_seed,tyre_head[2];
    unsigned fire_seed,fire_head,soot_head;
    unsigned jet_head[6],jet_seed,jet_until;
    unsigned scrape_until,spark_head,spark_seed;
    int front_x,front_z;
    unsigned crunch,parts_until;
    int part_x,part_z,part_h,part_dx,part_dz;
    unsigned impact_gain,land_gain,fall_gain,fall_cue,spring,rumble,notice,notice_at,reel;
    int tilt;
} storm;
static ARM_FN int wrecked_at(int id,unsigned tick) {
    const struct impact *m=impacts+id;
    return tick<m->until && (m->kind==300 || m->kind==304 || m->kind==131 || m->kind==110);
}
static inline int wrecked(int id) { return wrecked_at(id,race.ticks); }
static ROM_FN int return_kind(int kind) {
    return kind==300 || kind==304 || kind==110 || kind==131;
}
static inline __attribute__((always_inline)) int return_due(int id) {
    const struct impact *m=impacts+id;
    return race.ticks==m->until && return_kind(m->kind);
}
// This NOLOAD area starts after the ARM test mailbox at 0x02007ffc.
#define SCENE_RAM __attribute__((section(".scene")))
enum { ACTOR_SLOTS=720 };
static int16_t actor_y[ACTOR_SLOTS] SCENE_RAM;
#endif
#ifdef CD_AUDIO
struct opponent;
static ROM_FN void fly_cpu(int id,struct opponent *car);
static ROM_FN void takeoff(int id,struct opponent *car,int mode);
static ROM_FN void steer_back(int id,struct opponent *car,const struct opponent *prev);
static ROM_FN void land_body(int id,int down10);
static ROM_FN void flatten_car(int id);
static ROM_FN void return_cpu(int id,struct opponent *car);
static ROM_FN int ramp_descent(int drop,int ticks);
static ROM_FN int ramp_peak(int ticks);
#endif
#include "rival.h"
#ifdef SIX_CARS
#ifdef CD_AUDIO
#include "chassis.h"
#endif
#include "grid_game.h"
#ifdef CD_AUDIO
#include "ghost.h"
#include "records.h"
#endif
#endif
#include "hud.h"
#include "audio.h"
#ifdef CD_AUDIO
#include "roadside.h"
#endif

static ROM_FN void reset(void) {
#ifdef CD_AUDIO
    cd_reset();
    prepare_volume();
    recorded=0;
    storm=(struct weather_state){.seed=0x94b25fb3};
    __builtin_memset(impacts,0,sizeof(impacts));
    __builtin_memset(flights,0,sizeof(flights));
    __builtin_memset(chassis,0,sizeof(chassis));
    verge_steps=0;
    last_tyres=(struct tyre_state){0};
    __builtin_memset(rival_chassis,0,sizeof(rival_chassis));
    wall_hit=0;
#endif
    scored=0;
    airborne = lift = 0;
    active = stages[circuit];
#ifdef CD_AUDIO
    reset_props();
#endif
    current_car = models[selected];
#ifdef CD_AUDIO
    field_class=season.league ? season.league-1 : mirror ? 3 : duel==2 ? 2 :
                (free_class>2 ? 2 : free_class);
    difficulty=field_class==3 ? 2 : field_class;
    select_field();
#else
    difficulty=season.league ? (season.league>3 ? 2 : season.league-1) : duel==2 ? 2 : 0;
#endif
    reduced = FULL;
    pressure = 0;
    title_ticks = 120;
    countdown = COUNTDOWN;
    finish_ticks = 0;
    after_finish = 0;
#ifdef CD_AUDIO
    finish_cam=0;
    tv_driver=tv_delay=0;
#endif
    start_trial(level->course->count);
    player = (struct body){.x=level->grid_x*UNIT,.z=level->grid_z*UNIT,.heading=level->heading};
    height = level->y;
    ground_at(level->track,level->x+level->grid_x,height+50,level->z+level->grid_z,&height);
    yaw = (direction()+256)&1023;
    distance = 760;
#ifdef CD_AUDIO
    chase_cam=(struct chase_state){0};
    ghost_start();
#endif
    drive = (struct drivetrain){.gear=1,.charge=10000};
#ifdef SIX_CARS
    if (duel) start_grid();
    if (duel) drive.rank_force=1000;
#else
    if (duel) start_rival();
#endif
}

static ROM_FN const struct waypoint *current_waypoint(void) {
#ifdef CD_AUDIO
    if (side_id) return side_points+(side_id-SIDE_FIRST);
#endif
    return level->course->points+race.segment;
}

// Recover to the last road piece, preserving the clock and boost budget.
static ROM_FN void recover(void) {
    if (!race.running || FINISHED) return;
#ifdef CD_AUDIO
    storm.halo_until=race.ticks+64;
    storm.plume_head=storm.plume_until=0;
    storm.spark_head=storm.jet_head[0]=0;
    storm.tyre_until=storm.tyre_head[0]=storm.tyre_head[1]=0;
    storm.front_skid=storm.front_tick=storm.skid=storm.brake_until=0;
    chassis[0]=(struct chassis){0};
    verge_steps=0;
    last_tyres=(struct tyre_state){0};
    flights[0].speed50=flights[0].bounce=0;
    if (impacts[0].kind==BOLT || impacts[0].kind==TWISTER) {
        impacts[0].until=0;
        impacts[0].kind=0;
    }
#endif
    airborne = lift = 0;
    const struct waypoint *point = current_waypoint();
    player = (struct body){.x=point->x*UNIT,.z=point->z*UNIT,.heading=point->heading};
    height = point->height;
#ifdef CD_AUDIO
    storm.surface=material_at(level->track,level->x+point->x,height+50,level->z+point->z);
#endif
    yaw = (direction()+256)&1023;
    drive = (struct drivetrain){.gear=1,.charge=drive.charge
#ifdef SIX_CARS
        ,.rank_force=drive.rank_force
#endif
    };
    race.wrong_way = race.backwards = 0;
#ifdef CD_AUDIO
    race.revs=0;
    chase_cam=(struct chase_state){0};
#endif
    race.hint = 0;
}

#ifdef CD_AUDIO
#include "respawn.h"
#endif
#include "jump.h"
#include "walls.h"
#ifdef CD_AUDIO
// PC expands the raw mesh bounds by 1.1 * (1 + abs(km/h)/220).
// Q20 longitudinal speed, Q15 scale, Q12 rotation, Q8 corner position.
static inline __attribute__((always_inline)) int wall_scale(int velocity) {
    unsigned speed=velocity<0 ? 0u-(unsigned)velocity : (unsigned)velocity;
    return 36044+(speed*9+20800)/16000;
}

static inline __attribute__((always_inline)) struct wheel wall_corner(const int8_t *box,int i,int x,int y,int z,
                                       int c,int s,int scale) {
    // wall_crossings walks 2,0,1,3 around the perimeter.
    int a=box[i&1],b=box[2+(i<2)];
    int u=((a*c-b*s)*(int64_t)scale+(1<<18))>>19;
    int v=((a*s+b*c)*(int64_t)scale+(1<<18))>>19;
    int dx=(u+128)>>8,dz=(v+128)>>8;
    return (struct wheel){x+dx,y,z+dz,u-256*dx,v-256*dz};
}

#include "hazards.h"
#endif

// Cuenta atrás de salida (los coches esperan parados y el reloj empieza con
// el verde) y pausa con el puesto tras la meta. Fuera de IWRAM.
#ifdef SIX_CARS
// PC 0x442670 samples the human driver's position on the 36 Hz race
// clock, including the starting lights. Keep the fractional torque in N.
static ROM_FN void sample_rank(unsigned now) {
    if (!duel) drive.rank_force=0;
    else if (now-race.rank_sample>182) {
        drive.rank_force=(grid_rank-1)*1500;
        race.rank_sample=now;
    }
}
#endif

// PC boost_lamp (car +0x540). Both blink rates share one counter.
// Clock it with 36 Hz simulation updates, independent of display rate.
static ROM_FN void lamp_tick(void) {
    if (drive.active || drive.charge<2000) race.lamp=race.lamp ? 0:1;
    else if (drive.charge>=10000 && ++race.lamp>14) race.lamp=0;
}

static ROM_FN void direction_tick(void) {
    lamp_tick();
    // route.py already stores forward headings in the body's Q20 axes.
    int diff=current_waypoint()->heading-player.heading;
    if (diff<0) diff=-diff;
    if (diff>Q20(2.09439510239) && diff<Q20(4.18879020479)) {
        if (race.wrong_way<120) ++race.wrong_way;
    } else if (race.wrong_way) --race.wrong_way;
#ifdef SIX_CARS
    sample_rank(COUNTDOWN/2+((race.ticks+1)>>1));
#endif
}

static ROM_FN void hold_tick(void) {
    if ((FINISHED ? after_finish:countdown)&1) lamp_tick();
    if (FINISHED) {
        if (finish_ticks<FINISH_WAIT) ++finish_ticks;
        if (after_finish<30000) ++after_finish;
#ifdef CD_AUDIO
        if (duel && after_finish<30000) run_finishers();
#endif
#ifdef SIX_CARS
        // Vítores del PC cuando el laurel termina de crecer.
        if (finish_ticks==50 && PURSUIT && grid_rank==1) play_cue(CHEER);
#endif
        return;
    }
    int elapsed=COUNTDOWN-countdown+1;
#ifdef SIX_CARS
    if (!(elapsed&1)) sample_rank(elapsed>>1);
#endif
    if (elapsed==200 || elapsed==300) play_cue(RED_BEEP);
    if (!--countdown) {
        race.running=1;
        play_cue(GREEN_BEEP);
    }
}

static ROM_FN void wall_wheels(struct wheel *wheel,int x,int z,int c,int s) {
#ifdef CD_AUDIO
    // PC step_car passes the full speed-scaled box to phys_walls even
    // when the suspension has retried with half-width ground probes.
    const int8_t *box=wall_box[selected];
    int scale=wall_scale(player.speed);
    for (int i=0;i<4;i++)
        wheel[i]=wall_corner(box,i,x,height+50,z,c>>8,s>>8,scale);
#else
    const struct model *model=&current_car;
    for (int i=0;i<4;i++) {
        int a = model->wheel[i][0];
        int b = model->wheel[i][1];
        // The PC corner queries start 50 units above the car. A probe at
        // axle height can select a wall below the deck on an uphill seam.
        wheel[i] = (struct wheel){x+((a*c-b*s)>>20),height+50,z+((a*s+b*c)>>20)};
    }
#endif
}

#ifdef CD_AUDIO
// The narrow footprint is on the road but a full-size corner touched a
// wall. PC resolves it after moving, with the whole box.
static ROM_FN void rub_wall(void) {
    int angle=direction();
    struct wheel w[4];
    wall_wheels(w,level->x+player.x/UNIT,level->z+player.z/UNIT,
                sin_turn(angle+256),sin_turn(angle));
    collide_wall(w,1);
}
#endif

#ifdef CD_AUDIO
// PC control.c, coasting. The car keeps its controls past the line for 0.4 s
// per car behind it, then brakes to a stop. The race clock stays frozen.
static ROM_FN int roll_out(unsigned *keys) {
    int hop=hopping();
    if (!FINISHED || (airborne && !hop) || (PURSUIT && (!hop || grid_rank!=1)) || (!player.speed && !hop) || wrecked(0) || (duel && RESULTS_DUE())) return 0;
    if (after_finish>(duel ? (DRIVERS-grid_rank)*29:0)) *keys=(*keys&~65u)|2;
    if (hop || player.speed>Q20(1)) return 1;
    player.vx=player.vz=player.speed=0;
    return 0;
}
#endif

// Avoid duplicating the control path in the inner 72 Hz loop in IWRAM.
static __attribute__((optimize("Os"))) void move(unsigned keys) {
    if (FINISHED || countdown) {
        hold_tick();
#ifdef CD_AUDIO
        if (roll_out(&keys)) goto drive;
#endif
        return;
    }
    trial_tick(keys&3);
    if (race.ticks&1) direction_tick();
#ifdef SIX_CARS
    if (duel && race.running) advance_field(&cup_table);
#ifdef CD_AUDIO
    if (hazard_input(&keys) || fly(keys)) return;
#endif
#else
    if (duel && race.running) drive_rival();
#endif
#ifndef CD_AUDIO
    if (airborne) {
        advance_jump(keys);
        return;
    }
#endif
#ifdef CD_AUDIO
drive:;
#endif
    int x = level->x + player.x/UNIT;
    int z = level->z + player.z/UNIT;
    int angle = direction();
    int c = sin_turn(angle+256), s = sin_turn(angle);
    const struct model *model = &current_car;
    struct wheel wheel[4];
#ifndef CD_AUDIO
    wall_wheels(wheel,x,z,c,s);
#endif
    struct controls control = {
        .mass_over_inertia = model->mass*Q20(1)/8000,
        .inverse_wheelbase = model->inverse_length,
        .slope = 1
    };
#ifdef CD_AUDIO
    int road = player_contact(x,z,c,s,&control);
    if (verge_steps>=6 && race.running && !FINISHED) {
        verge_wreck();
        return;
    }
    crest(&control);
#else
    int road = road_contact(level->track,wheel,grip_table,model->traction,grip_by_class[difficulty],&control);
    if (!road) {
        control.surface = Q20(4.5);
        control.traction_accel = Q20(6);
        control.grip_accel = Q20(8);
    }
#endif
    if (!drive.half_tick)
        control_tick(&player, race.running ? keys : keys&~64u, model, control.surface, race.ticks<=18);
    drive.half_tick ^= 1;
    control.steer = drive.steer;
    control.brake = drive.brake;
    control.drive_accel = drive.acceleration;
#ifndef CD_AUDIO
    if (!road) control.drive_accel -= player.speed;
#endif
    struct body next = player;
#ifdef CD_AUDIO
    // A stationary car with the accelerator released stays parked, including
    // after a standing lightning strike and during the approach to green.
    if (!(player.vx|player.vz|drive.acceleration)) control.slope=0;
#endif
    step_fixed(&next,&control);
#ifdef CD_AUDIO
    sway(chassis,next.x-player.x,next.z-player.z,c,s,1);
#endif
    if (next.heading > Q20(3.14159265)) next.heading -= Q20(6.28318531);
    if (next.heading < Q20(-3.14159265)) next.heading += Q20(6.28318531);
    int h = height;
    int segment = -1;
    int surface = road_at(level->track,level->x+next.x/UNIT,height+50,
                          level->z+next.z/UNIT,&h,&segment);
    // At a rising join in Carib a lower wall can win before the full
    // drop threshold. Only retry early when that hit would block us.
    if (height-h>96 || (surface>=80 && height-h>48))
        surface=upper_road(&next,surface,&h,&segment);
#ifdef CD_AUDIO
    if (!road || (unsigned)surface>=80) wall_wheels(wheel,x,z,c,s);
#endif
    if (surface < 0 || surface >= 80) {
        if (begin_jump(&next,surface)) return;
#ifdef CD_AUDIO
        // At a standstill the old velocity cannot generate a wall impulse.
        // Keep this tick's steering and approach velocity, but never commit
        // the proposed centre inside a wall.
        if (!player.speed && (surface==80 || surface==90 || surface==91) &&
            (unsigned)(player.vx+Q20(2))<Q20(4) && (unsigned)(player.vz+Q20(2))<Q20(4)) {
            next.x=player.x;
            next.z=player.z;
            player=next;
            if (collide_wall(wheel,1) || slide_edge(0)) return;
        } else
#endif
        if (collide_wall(wheel,surface)) return;
        player.vx = -player.vx/4;
        player.vz = -player.vz/4;
        player.speed = 0;
    } else {
        if (!road && collide_wall(wheel,0)) return;
#ifdef CD_AUDIO
        storm.surface=surface;
#endif
        if (surface<30) cross_piece(segment,level->course->count);
        player = next;
#ifdef CD_AUDIO
        if (road && chassis[0].supported==15) {
            const int *y=chassis[0].y8;
            height=(y[0]+y[1]+y[2]+y[3]+512)>>10;
        } else
#endif
        height += (h-height)/4;
#ifdef CD_AUDIO
        if (road && wall_touch==race.ticks+1) rub_wall();
#endif
    }
}

#ifdef CD_AUDIO
static inline void chase_turn(int target_yaw) {
    // PC 43c910 retains the fractional heading. Round only for the sine LUT.
    int delta=(((target_yaw-yaw)*256-chase_cam.fraction+131072)&262143)-131072;
    int sub=chase_cam.fraction+((delta+4)>>3);
    int whole=(sub+128)>>8;
    chase_cam.fraction=sub-whole*256;
    yaw=(yaw+whole)&1023;
}
// PC 0x43c910. Offsets in eighths of a world unit, updated at 36 Hz.
// The view only follows the pitch downwards. Project the height and half the boom
// change onto its depth axis so cars and scenery keep one perspective.
static ROM_FN int chase_depth(int ticks,int speed,int target_yaw) {
    int key=side_id ? 7*256+side_id-SIDE_FIRST : circuit*256+race.segment;
    unsigned link=camera_tracks[key];
    int slope=link>>10;
    int tilt=(slope>10 ? slope-10 : -slope)*200;
    int step=(speed*8+1)/3; // PC car+0x118 is already in km/h. Q3.
    struct chase_state *c=&chase_cam;
    c->phase+=ticks;
    while (c->phase>=2) {
        c->phase-=2;
        chase_turn(target_yaw);
        int wave=sin_turn(2*(yaw-256-(int)(link&1023))+256);
        int swing=FINISHED ? 0 : ((Q20(1)-wave)*800)>>20;
        if (c->tilt<tilt) c->tilt+=step;
        if (c->tilt>tilt) c->tilt-=step;
        // PC camera +0x48, pitch in 1/16 of a tenth of a degree.
        int delta=3*swing+c->rise-c->nose;
        c->nose+=countdown ? delta/25 : delta/10;
        delta=swing-c->tilt-c->rise;
        c->rise+=countdown ? delta/25 : delta/10;
        c->pull+=(swing-c->pull)/10;
    }
    return (205*c->rise-77*c->pull)/2048;
}
#endif

static int approach(int current, int target) {
    int delta = target-current;
    return current + (delta > -4 && delta < 4 ? delta : delta/4);
}

#ifdef CD_AUDIO
// PC fx_explode writes camera +0x38 for 20 steps at 36 Hz. Sample by
// simulation time so skipped frames never advance the gameplay RNG.
static ROM_FN void wreck_camera(void) {
    panel_shift=dial_shift=0;
    if (RESULTS_DUE() && !TV_ACTIVE) return;
    unsigned now=race.ticks+after_finish;
    int id=TV_ACTIVE ? tv_driver:0;
    const struct impact *m=impacts+id;
    unsigned age;
    if (PURSUIT && chase.out==id) age=now-chase.stamp;
    else if (m->hits && (m->kind==300 || m->kind==110))
        age=now+WRECK_TICKS-m->until;
    else return;
    if (age>=40) return;
    unsigned r=(now-age)*2654435761u+(age>>1)*2246822519u+0x715ba39du;
    r=(r^(r>>16))*3266489917u;
    int lift=((r>>16)*(20-(age>>1))*25)>>16;
    // Limit vertical travel to keep the blast inside the short GBA view.
    camera_y-=(lift+2)>>2;
    if (!id) {
        int pixels=(lift*3+50)/100;
        panel_shift=(r&1) ? pixels:-pixels;
        dial_shift=(r&2) ? pixels:-pixels;
    }
}
#endif

#ifdef CD_AUDIO
// Lower the camera around the same point, in 1/1024 turns. Scale the
// guard band to the tilt instead of using the low-camera maximum.
static ROM_FN void tilt_view(int angle) {
    pitch_c=(205* sin_turn(angle+256)+154*sin_turn(angle)+524288)>>20;
    pitch_s=(154* sin_turn(angle+256)-205*sin_turn(angle)+524288)>>20;
    int diff=pitch_c>205 ? pitch_c-205 : 205-pitch_c;
    // Keep the full margin in Brazil (pixel differences in TV).
    pitch_margin=circuit==3 && diff ? 25 : (diff>25 ? 25 : diff);
}
#endif

#ifdef SIX_CARS
static ROM_FN void follow(unsigned keys, int ticks) {
#else
static void follow(unsigned keys, int ticks) {
#endif
    int speed = kmh(player.speed);
    int target = 740 + (speed > 160 ? 260 : speed*13/8);
    if (keys&256) target = 1120;
    if (keys&512) target = 640;
#ifdef SIX_CARS
    if (duel && !race.running) target=1130;
#endif
    // The original chase camera follows the car's angle by one eighth
    // per 36 Hz update. Integrate with the simulation, across the wrap.
    int target_yaw = direction()+256;
#ifdef CD_AUDIO
    if (duel && RESULTS_DUE() && !menu_demo_on) {
        if (TV_ACTIVE) {
            const struct opponent *o=cars_on_track+tv_driver-1;
            // PC back camera looks toward the driver from in front.
            yaw=tv_yaw;
            rotation_x=sin_turn(yaw+256)>>6;
            rotation_z=sin_turn(yaw)>>6;
            // Preserve the GBA framing at rest. Limit pitch travel to
            // keep the tracked car inside the viewport on steep grades.
            int angle=((tv.pitch+tv.reset_pitch)*29+4096)>>13;
            if (angle>32) angle=32;
            if (angle< -16) angle=-16;
            tilt_view(angle);
            distance=810+(205*tv.rise-77*tv.pull)/2048;
            int ahead=90+((angle*distance)>>10);
            camera_x=o->x+((rotation_z*ahead)>>14);
            camera_z=o->z-((rotation_x*ahead)>>14);
            camera_y=level->y-o->h;
            screen_x=WIDTH/2;
            screen_y=HEIGHT/2;
            return;
        }
        const struct finish_view *v=&views[circuit][finish_cam];
        yaw=v->yaw;
        rotation_x=sin_turn(yaw+256)>>6;
        rotation_z=sin_turn(yaw)>>6;
        pitch_c=v->c;
        pitch_s=v->s;
        pitch_margin=pitch_c==205 ? 0:25;
        // The rasterizer takes a point on the optical axis, not the eye.
        distance=1152;
        int ahead=distance*pitch_s>>8;
        int bob=sin_turn(((race.ticks+after_finish)*1043u)>>8)>>17;
        camera_x=v->x+((rotation_z*ahead)>>14);
        camera_z=v->z-((rotation_x*ahead)>>14);
        camera_y=v->y+(distance*pitch_c>>8)-bob;
        screen_x=WIDTH/2;
        screen_y=HEIGHT/2;
        return;
    }
    // Same 36 Hz phase as the boom. Consume complete PC updates even if
    // one GBA display frame spans an odd number of physics ticks.
    int updates=(chase_cam.phase+ticks)>>1;
    if ((cheats&SPIN) && !menu_demo_on && race.running && !FINISHED)
        target_yaw=(target_yaw+race.ticks*4)&1023;
#else
    for (int i=0;i<ticks;i++) {
        int delta = ((target_yaw-yaw+512)&1023)-512;
        yaw = (yaw+(delta>0 ? (delta+15)/16 : (delta-15)/16))&1023;
    }
#endif
#ifdef CD_AUDIO
    // PC 0x43c910 filters both headings by 1/8 with targets half a
    // turn apart. Keep the fractional accumulator on the forward heading.
    yaw^=chase_cam.rear;
    int offset=chase_depth(ticks,speed,target_yaw);
    chase_cam.rear=((keys&128) && race.running && !FINISHED && !menu_demo_on) ? 512:0;
    yaw^=chase_cam.rear;
    if (!(keys&768) && !countdown && !FINISHED) {
        // Reserve part of the old speed zoom for slope and corner motion.
        // Otherwise both effects widen the visible mesh at top speed.
        target+=offset-((speed>160 ? 160 : speed)*3>>3);
        if (target<640) target=640;
        if (target>1120) target=1120;
    }
    int low=(cheats&LOW_CAM) && !menu_demo_on && !countdown && (!duel || race.ticks>=54);
    pitch_c=low ? 176 : 205;
    pitch_s=low ? 186 : 154;
    pitch_margin=low ? 25:0;
    if (low) {
        target=target*7/8;
        if (target<620) target=620;
    }
    // PC 0x43c910: 15 more degrees while wrecked, sunk or fallen.
    for (int i=0;i<updates;i++) {
        if (wrecked(0)) storm.tilt+=(2400-storm.tilt)/30;
        else storm.tilt-=(storm.tilt+49)/50;
    }
    int lean=low ? 0:(storm.tilt*29+4096)>>13;
    // PC rests at 42 degrees and this view at 53. Look further down only
    // where PC does so too, in corners and dips.
    int nose=(chase_cam.nose*73>>12)-32;
    if (!low && nose>lean) lean=nose;
    if (lean>32) lean=32;
    if (lean) tilt_view(lean);
    pose(chassis,direction()-yaw);
#endif
#ifdef CD_AUDIO
    for (int i=0;i<updates;i++) distance=approach(distance,target);
#else
    distance = approach(distance,target);
#endif
    rotation_x = sin_turn(yaw+256)>>6;
    rotation_z = sin_turn(yaw)>>6;
#ifdef CD_AUDIO
    // Keep the ground under the car on the same row through the tilt.
    int ahead=distance*(low ? 1184:1056-3*lean)>>13;
#else
    int ahead = distance*(pitch_c==205 ? 33 : 37)>>8;
#endif
#ifdef SIX_CARS
    if (duel && race.ticks<54) ahead+=(grid_offset-ahead)*(54-(int)race.ticks)/54;
#endif
    camera_x = player.x/UNIT + ((rotation_z*ahead)>>14);
    camera_z = player.z/UNIT - ((rotation_x*ahead)>>14);
    camera_y = level->y-height;
    screen_x = WIDTH/2;
    screen_y = HEIGHT/2 + 23;
#ifdef SIX_CARS
    if (duel && race.ticks<54) screen_y=53+ahead*163/(distance-((154*ahead)>>8));
#endif
}

// Two screen-space edges and a texture plane, as raster.s leaves them for
// the occlusion helpers. draw_strip paints one with a blend table.
struct strip {
    int left, right;
    uint32_t u,v;
    int left_step, right_step;
    uint32_t uy,ux,vx;
    const uint8_t *page;
    uint32_t vy;
    uintptr_t blend;
    volatile uint16_t *row;
    int extent;
    int clips,hx,hy,h0;
};
_Static_assert(offsetof(struct strip,ux)==28 && offsetof(struct strip,blend)==44 &&
               offsetof(struct strip,clips)==56 && sizeof(struct strip)==72,"Raster ABI");
extern void draw_strip(struct strip *s);
// On high crossings the distant sea is drawn first, on alternate rows.
// The normal pass then paints the roadway over the expanded background.
enum layer { NEAR_LAYER, FAR_LAYER, TRANSITION };
static FAST int mask_radius, mask_y;
#ifdef CD_AUDIO
#include "occlusion.h"
#endif

// Use the very same Q12 spans as the opaque rasterizer. Only touch the
// 4 bpp OBJ window if the face crosses the area occupied by the vehicle.
__attribute__((optimize("Os"))) void cover_vehicle(const struct strip *s, int first, int end) {
    const struct window_pos *pos = &window_pos[reduced];
    int x0 = pos->left, y0 = pos->top;
    int left = s->left, right = s->right;
    if (end<=mask_y-mask_radius || first>mask_y+mask_radius) return;
    int lo = (cols/2-mask_radius)*4096, hi = (cols/2+mask_radius)*4096;
    if (left > hi && left+(end-first)*s->left_step > hi) return;
    if (right < lo && right+(end-first)*s->right_step < lo) return;

    int min_y = mask_y-mask_radius;
    int max_y = mask_y+mask_radius+1;
    if (min_y<y0) min_y=y0;
    if (max_y>y0+64) max_y=y0+64;
    if (first < min_y) {
        left += (min_y-first)*s->left_step;
        right += (min_y-first)*s->right_step;
        first = min_y;
    }
    if (end>max_y) end=max_y;
    for (int y=first; y<end; y++,left+=s->left_step,right+=s->right_step) {
        int a = (left>>12)-x0;
        int b = (right>>12)-x0;
        if (a<0) a=0;
        if (b>64) b=64;
        if (a>=b) continue;
        if (!window_used) {
            __builtin_memset(window_tiles,0,sizeof(window_tiles));
            window_used=1;
        }
        int row = y-y0;
        uint32_t *p = window_tiles+(row>>3)*64+(row&7)+(a&~7);
        uint32_t bits = ~0u<<((a&7)*4);
        for (int x=(a&~7)+8;x<b;x+=8,p+=8) {
            *p |= bits;
            bits = ~0u;
        }
        *p |= bits & (~0u>>((-b&7)*4));
    }
}

struct box {
    int16_t x,z,front,back,side;
    int16_t limit;   // Number of triangles in a group, or minimum projected depth.
    int32_t value;  // First triangle of a group, or the triangle's depth offset.
};
_Static_assert(offsetof(struct box,limit)==10 && offsetof(struct box,value)==12 &&
               sizeof(struct box)==16,"Visibility record");
// Direct-mapped IWRAM cache. A collision just reprojects the evicted
// vertex. A stamp holds a 13-bit frame, 14-bit vertex ID, the overhead
// flag (bit 4) and four screen clip flags. Local Y grows downwards.
struct projection { unsigned stamp; int16_t x,y; };
#ifdef CD_AUDIO
static struct projection actor_cache[ACTOR_SLOTS] SCENE_RAM;
#endif
enum { CACHE = 256 };
static FAST struct projection cache[CACHE];
static FAST unsigned generation;

// The projection of successive vertices uses the same camera and table.
// Keep these inputs adjacent so the ARM code can use a single base address.
static FAST struct projection_inputs {
    int x,y,z,cosine,sine,distance,cols,rows;
    unsigned stamp;
    const int *scale;
    const struct vertex *vertices;
    int cosine_pitch,negative_sine_pitch;
} proj;
// project_vertex loads the camera in two blocks and returns the new
// stamp after storing it and both signed coordinates in one slot.
_Static_assert(offsetof(struct projection_inputs, cols)==24 &&
               offsetof(struct projection_inputs, stamp)==32 &&
               offsetof(struct projection_inputs, vertices)==40 &&
               offsetof(struct projection_inputs, cosine_pitch)==44 &&
               offsetof(struct projection, x)==4 && sizeof(struct projection)==8 &&
               sizeof(struct vertex)==6, "Projection ABI");
extern unsigned project_vertex(unsigned index, struct projection *q,
                               const struct projection_inputs *camera);

#ifdef CD_AUDIO
// PC 0x401f00: water, falls and lamps run through 64 x 64 texture cells.
// Page ids from 32 point at the current cell, relative to the baked UV.
extern const struct reel_slot { uint8_t first,count,home,pad; } reel_slots[7][8];
extern const uint32_t reel_keys[];
static const uint8_t *page_base[40] SCENE_RAM;
static ROM_FN void turn_pages(void) {
    // 36 Hz steps per cell (PC 0x498480), also in the countdown and after the finish.
    static const uint8_t pace[7] __attribute__((section(".tracks")))={12,4,6,2,9,12,20};
    unsigned step=(COUNTDOWN-countdown+race.ticks+after_finish)/(2u*pace[circuit]);
    unsigned key=((unsigned)circuit<<24)+step+1;
    if (key==storm.reel) return;
    storm.reel=key;
    for (int i=0;i<32;i++) page_base[i]=level->texture+(i<<16);
    for (int i=0;i<8;i++) {
        const struct reel_slot *s=&reel_slots[circuit][i];
        if (!s->count) break;
        const uint32_t *keys=reel_keys+s->first;
        page_base[32+i]=level->texture+keys[(s->home+step)%s->count]-(uint16_t)keys[s->home];
    }
}
#endif

// Everything draw_faces in raster.s needs for one frame. It projects and
// sorts the corners, sets up the texture plane and paints both halves.
struct painter {
    const uint16_t *links;          // links and faces are indexed by id+1
    unsigned stamp;
    struct projection *cache;
    const struct triangle *faces;
    const uint8_t *const *pages;
    int layer;                      // enum layer is one byte; raster.s reads a word
    const int16_t *roof;            // NULL without rivals to clip
    int bottom,top,limit;
    const uint8_t *shade;
    int rows,cols;
    volatile uint16_t *back;
    const struct projection_inputs *camera;
    const struct projection *actors;
};
_Static_assert(offsetof(struct painter,pages)==16 && offsetof(struct painter,bottom)==28 &&
               offsetof(struct painter,shade)==40 && offsetof(struct painter,actors)==60 &&
               sizeof(((struct painter *)0)->layer)==4 && NEAR_LAYER==0 && FAR_LAYER==1,"Painter ABI");
extern void draw_faces(int first,const struct painter *p);
extern const int small_inverse[17] __attribute__((alias("small_inv")));
extern const unsigned short large_inverse[1025] __attribute__((alias("large_inv")));

static __attribute__((optimize("Os"))) int crosses_near(const struct triangle *face, int origin) {
    for (int i=0;i<3;i++) {
        const struct vertex *v = level->vertices+(face->p[i].index&0x7fff);
        int dx = v->x-camera_x, dz = v->z-camera_z;
        int z = (dz*rotation_x-dx*rotation_z+8192)>>14;
        if (origin+(205-pitch_c)*camera_y+pitch_c*v->y-pitch_s*z < 160*256) return 1;
    }
    return 0;
}

// Shared with sort_visible in raster.s. Each head and link stores id+1,
// reserving zero for the end of a depth bucket or the backing list.
struct sort_inputs {
    int x,z,cosine,sine,front,rear,side,origin;
    const struct box *groups, *bounds;
    uint16_t *head, *links;
    int first,last,submitted,backing;
};
_Static_assert(offsetof(struct sort_inputs,origin)==28 &&
               offsetof(struct sort_inputs,groups)==32 &&
               offsetof(struct sort_inputs,head)==40 &&
               offsetof(struct sort_inputs,first)==48 &&
               offsetof(struct sort_inputs,backing)==60 &&
               sizeof(struct sort_inputs)==64 && BACKING_DEPTH==(1<<23),"Sort ABI");
extern void sort_visible(const uint16_t *start,const uint16_t *end,struct sort_inputs *s);

// Only inspect individual vertices when the depth bound crosses the near
// plane. Draw cliffs in the farthest bucket and drop hidden shadows.
ROM_FN int sort_near(int id,int key,int origin) {
    const struct triangle *face = level->world+id;
    if (crosses_near(face,origin)) return face->transparent==2 ? -1 : 511;
    return key;
}

#ifdef CD_AUDIO
#include "actors.h"
#endif
// Baked bounds use the standard tilt. Widen them for the other views,
// keeping the same depth buckets for static scenery and moving actors.
static ROM_FN void view_guard(struct sort_inputs *s) {
#ifdef CD_AUDIO
    int extra_pitch=distance*pitch_margin;
#else
    int extra_pitch=pitch_c==205 ? 0 : distance*25;
#endif
    int side=extra_pitch, rear=extra_pitch;
    // Looking down brings in ground behind the car. The sides need no guard.
    if (pitch_c>205) { side=0; rear+=distance*45; }
    int vertical=(distance+12)*69;
    s->front=(209*camera_y-vertical-extra_pitch)/164-1;
    s->rear=(99*camera_y+vertical+rear)/246+1;
    s->side=(distance+12)*103-82*camera_y+side;
}

static int render(unsigned cell) {
    window_used = 0;
#ifdef CD_AUDIO
    turn_pages();
    if (duel) project_grid();
    else if (ghost_match) ghost_project();
    begin_masks();
#endif
    mask_radius = (vehicle_radius[selected]*modes[reduced].pa+255)>>8;
    mask_y = (114*modes[reduced].pd)>>8;
    generation += 1u<<19;
    if (!generation) {
        for (int i=0;i<CACHE;i++) cache[i].stamp=0;
        generation=1u<<19;
    }
    proj = (struct projection_inputs){
        camera_x,camera_y,camera_z,rotation_x,rotation_z,distance,
        cols,rows,generation,lookup_scale,level->vertices,pitch_c,-pitch_s
    };
    uint16_t head[512] = {0};

    struct sort_inputs s = {
        camera_x,camera_z,rotation_x,rotation_z,
        0,0,0,distance*256-205*camera_y,
        level->blocks,level->bounds,head,chain,512,0,0,0
    };
    view_guard(&s);
    sort_visible(level->indices+level->offsets[cell],level->indices+level->offsets[cell+1],&s);
#ifdef CD_AUDIO
    animate_world(&s);
#ifndef RENDER_TOUR
    schedule_scenery(&s);
#endif
#endif
    int first=s.first, last=s.last, backing=s.backing, submitted=s.submitted;
    struct painter p = {
        .links=chain-1,.stamp=generation,.cache=cache,.faces=level->world-1,
        .pages=page_base,.layer=NEAR_LAYER,.shade=level->shade,
        .roof=face_top,.bottom=cover_bottom,.top=cover_top,.limit=cover_limit,
        .rows=rows,.cols=cols,.back=back,.camera=&proj,.actors=actor_cache-12288
    };
    if (backing) draw_faces(backing,&p);
    // The sea in Carib lies at local Y ~230. Only thin the distant
    // layer when well above it and already at 120x80. Keep the entire
    // level road in the near pass. At the top of the viewport it is
    // about 26% farther away than the car. Buckets are eight units deep.
    int margin = distance*67>>8;
    int split = (distance+(margin>256 ? margin : 256))>>3;
    if (reduced==HALF && circuit==CARIB_STAGE && camera_y < -120 &&
            submitted>145 && last>split) {
        for (int k=last;k>split;--k) {
#ifdef CD_AUDIO
            if (face_top && !(k&15)) cd_during_render();
#endif
            p.layer = k<=split+16 ? TRANSITION : FAR_LAYER;
            int n=head[k];
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
            if (n&0x8000) n=draw_scenery(n);
#endif
            if (n) draw_faces(n,&p);
        }
        p.layer = NEAR_LAYER;
        last = split;
        // Preserve the usual 240-byte pitch. Only copy the visible part.
        volatile uint32_t *dma = (volatile uint32_t *)0x040000d4;
        for (int y=0;y<rows;y+=2) {
            dma[0] = (uint32_t)(back+y*120);
            dma[1] = (uint32_t)(back+(y+1)*120);
            dma[2] = 0x84000000 | (cols>>2);
            __asm__ volatile ("nop; nop" ::: "memory");
        }
    }
    for (int k=last;k>=first;--k) {
#ifdef CD_AUDIO
        if (face_top && !(k&15)) cd_during_render();
#endif
        int n=head[k];
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
        if (n&0x8000) n=draw_scenery(n);
#endif
        if (n) draw_faces(n,&p);
    }
#ifdef CD_AUDIO
    REG16(0x02000238)=covered_cars;
    if (!duel && ghost_match && mask_count) draw_ghost();
#endif
    return submitted;
}

#if defined(PERF_PILOT) || (defined(CD_AUDIO) && defined(SIX_CARS))
// Para medir el rendimiento (IGNITION_CFLAGS=-DPERF_PILOT) y para la demo de
// los menús: el jugador
// sigue la línea de los rivales y decide en cada paso de física, así que la
// ruta es idéntica en cualquier versión y los FPS se pueden comparar.
#define PILOT_RIGHT 16
#ifdef CD_AUDIO
// The attract mode and instrumentation can enter a second road after
// a contact. Aim along that road until the merge, then reacquire the line.
static ROM_FN unsigned pilot_fork(unsigned keys) {
    const struct waypoint *p=current_waypoint();
    int px=player.x/UNIT,pz=player.z/UNIT;
    int x,z,main=0;
    for (int k=0;k<4;k++) {
        int exit=p->map_z&127;
        if (!main && exit) {
            p=level->course->points+p->map_x+exit;
            main=1;
        } else ++p;
        x=p->x-px; z=p->z-pz;
        if (x*x+z*z>170*170) break;
    }
    int angle=direction();
#if defined(CD_AUDIO) && defined(SIX_CARS)
    // Let go of the wheel before yaw momentum carries the demo past its target.
    if (menu_demo_on) angle+=(player.yaw_rate>>17);
#endif
    int side=(z*(sin_turn(angle+256)>>6)-x*(sin_turn(angle)>>6))>>14;
    int speed=kmh(player.speed);
    keys=(keys&~51u)|(speed<76 ? 1:speed>89 ? 2:0);
    if (side>11) keys|=PILOT_RIGHT;
    if (side< -11) keys|=48^PILOT_RIGHT;
    return keys;
}
#endif
static unsigned pilot_node;
static ROM_FN unsigned pilot(unsigned keys) {
    static unsigned pilot_last, pilot_since;
    // The title can restart mid-lap, without a countdown or FINISHED tick.
    if (!race.ticks) pilot_node=pilot_last=pilot_since=0;
    if (!race.running || FINISHED) { pilot_node=0; return keys; }
#ifdef CD_AUDIO
    if ((airborne>=2 && !hopping()) || wrecked(0)) {
        pilot_node=pilot_last=0;
        return keys;
    }
#ifdef SIX_CARS
    // Steering has no effect in flight. A missed ramp can put the car
    // back at takeoff, so reacquire the line on the first grounded tick.
    if (menu_demo_on && airborne && !hopping()) {
        pilot_node=pilot_last=0;
        return 1;
    }
#endif
    if (side_id) {
        static int previous;
        static unsigned since;
        if (pilot_node || previous!=side_id || since>race.ticks) { since=race.ticks; previous=side_id; }
        pilot_node=0;
        if (race.ticks-since>300 && !airborne) { recover(); since=race.ticks; }
        return pilot_fork(keys);
    }
#endif
    const struct driving_line *line=level->line;
    int px=player.x/UNIT, pz=player.z/UNIT;
#define PILOT_D(i) ({ const struct drive_node *q=line->node+(i); \
        int dx=q->x-px, dz=q->z-pz; dx*dx+dz*dz; })
    if (!pilot_node) {
        unsigned best=~0u;
        for (unsigned i=0;i<line->count;i++)
            if ((unsigned)PILOT_D(i)<best) { best=PILOT_D(i); pilot_node=i+1; }
    }
    for (int k=0;k<8;k++) {
        unsigned i=pilot_node-1, j=(i+1)%line->count;
        if ((unsigned)PILOT_D(j)<=(unsigned)PILOT_D(i)) pilot_node=j+1;
        else break;
    }
    // Si se atasca dos segundos, vuelve a la carretera como tras una caída.
    if (pilot_node!=pilot_last) { pilot_last=pilot_node; pilot_since=race.ticks; }
    else if (race.ticks-pilot_since>144) {
        recover();
        pilot_node=0;
        pilot_since=race.ticks;
        return keys&~49u;
    }
    const struct drive_node *q=line->node+(pilot_node-1+6)%line->count;
    int angle=direction();
#if defined(CD_AUDIO) && defined(SIX_CARS)
    // Let go of the wheel before yaw momentum carries the demo past its target.
    if (menu_demo_on) angle+=(player.yaw_rate>>17);
#endif
    int c=sin_turn(angle+256)>>6, s=sin_turn(angle)>>6;
    int dx=q->x-px, dz=q->z-pz;
#if defined(CD_AUDIO) && defined(SIX_CARS)
    const struct waypoint *lip=current_waypoint();
    // Give the demo one extra line node to straighten up before a jump.
    // Keep the normal six-node steering target on the rest of the road.
    if (menu_demo_on && !(lip->map_z&128) && race.segment+1<level->course->count &&
        ((lip+1)->map_z&128) && (q->piece==race.segment+1 ||
        line->node[(pilot_node+6)%line->count].piece==race.segment+1)) ++lip;
    if (menu_demo_on && (lip->map_z&128)) {
        // Aim down the landing straight before the wheels leave the lip.
        const struct waypoint *landing=lip+1;
        dx=landing->x-px;
        dz=landing->z-pz;
    }
#endif
    int side=(dz*c-dx*s)>>14;
    keys=(keys&~48u)|1;
#if defined(CD_AUDIO) && defined(SIX_CARS)
    // Follow the CPU bend profile with the normal pedals in the menu.
    // Keep PERF_PILOT on the historical full-throttle input sequence.
    if (menu_demo_on) {
        unsigned pace=driver_pace[field_class][selected][q->pace_code]&0x3fff;
        int target=(pace*3050u)>>16;
        if ((lip->map_z&128) && target>84) target=84;
        int speed=kmh(player.speed);
        keys=(keys&~3u)|(speed<target ? 1 : speed>target+12 ? 2 : 0);
    }
#endif
    if (side>12) keys|=PILOT_RIGHT;
    else if (side< -12) keys|=48^PILOT_RIGHT;
    return keys;
}
#endif
#ifndef RENDER_TOUR
#ifdef CD_AUDIO
#include "race_fx.h"
#include "iris.h"
#endif
#include "start.h"
#include "demo.h"
#include "menu.h"
#include "opening.h"
#endif

#ifndef RENDER_TOUR
// Física adelantada: mientras se espera al VBlank, los pasos de 72 Hz que
// tocarían antes del siguiente fotograma se ejecutan en ese tiempo muerto
// en vez de al principio del fotograma. El reparto de pasos no cambia.
static int32_t tick_debt;
static uint32_t tick_last;
static unsigned tick_keys;
static int early_ticks;
// The detail level still counts the physics run during the wait.
static uint32_t early_cycles;
enum { TICK_CYCLES=233017, TICK_MARGIN=45 };
#ifdef PERF_PILOT
static ROM_FN unsigned pilot(unsigned keys);
#endif
#ifdef CD_AUDIO
// PC control.c, race_dials and race_hud. One percent = 10000 units.
// The engine hears raw revs. Only the needle eases by a quarter step.
static ROM_FN void rev_tick(unsigned keys) {
    int gear=drive.gear, target=gear*8;
    race.lever+=(target>race.lever)-(target<race.lever);
    int rpm=race.revs;
    int throttle=(keys&(gear || manual_box ? 1:2))!=0;
    int v=kmh(player.speed);
    int idx=difficulty ? v*100/gearing[difficulty]:v;
    if (idx>199) idx=199;
    if (gear && throttle && player.speed< -Q20(2.0/3.6)) idx=0;
    int anchor=shift_speed[selected][gear];
    if (2*idx<=3*anchor) {
        if (countdown || airborne || lift)
            rpm+=(throttle*1000000-rpm)/6;
        else rpm=idx*660000/anchor;
    }
    if (storm.skid && v<60) rpm+=(1000000-rpm)/6;
    if (FINISHED && (PURSUIT || RESULTS_DUE())) rpm-=rpm/6;
    race.revs=rpm;
    race.tach+=(rpm-race.tach)/4;
}
#endif

static ROM_FN void run_tick(void) {
    if (title_ticks) --title_ticks;
#ifdef PERF_PILOT
    // Decide on every physics step so the route is identical in every build.
    // Start each physics step with only the rear-view input. A frame
    // can contain several steps, so steering and brake from the previous
    // decision must never depend on when the pad was last sampled.
    tick_keys = pilot(tick_keys&128u);
#endif
#ifdef CD_AUDIO
    if (auto_acc && !(tick_keys&2)) tick_keys|=1;
    if (FINISHED ? !(after_finish&1) : countdown ? countdown&1 : !(race.ticks&1))
        rev_tick(tick_keys);
#endif
#ifdef CD_AUDIO
    // Demo and AI pass unmodified pad bits and always use the automatic box.
    flying_cpu=0;
    move(tick_keys | (manual_box<<10));
    if ((flying_cpu || airborne) && duel && !FINISHED) airborne_pairs();
    if (duel && race.running && ((race.ticks+after_finish)&1))
        rival_engines(race.ticks+after_finish);
#else
    move(tick_keys);
#endif
#ifdef CD_AUDIO
    throttle_held=tick_keys&1;
    if (!duel && ghost_on && race.running && !FINISHED &&
        !(race.ticks%G_STEP) && race.ticks/G_STEP<G_MAX) ghost_capture(race.ticks/G_STEP);
    if (race.running && !FINISHED) {
        if (PURSUIT) knockout_tick();
        if (!(race.ticks&1) && loose_count) props_tick();
        fx_tick();
    }
#endif
    tick_debt -= TICK_CYCLES;
}
static __attribute__((optimize("Os"))) void ticks_until_vblank(void) {
    for (;;) {
        unsigned line = REG16(0x04000006);
        if (line>=160) return;
        if (line>=160-TICK_MARGIN) continue;
        uint32_t now = cycles();
        if (tick_debt+(int32_t)(now-tick_last)+(int32_t)(160-line)*1232 < TICK_CYCLES) continue;
        tick_debt += now-tick_last;
        tick_last = now;
        run_tick();
        ++early_ticks;
        early_cycles += cycles()-now;
    }
}
#endif
static ROM_FN void display(unsigned page) {
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
    // The cold HUD upload can exceed a full VBlank with six cars. Keep
    // forced blank active until all objects are ready on the first frame.
    int cold = REG16(0x04000000)&128;
#endif
    // Allow extra time for the rival sprite when the dashboard also changes.
    unsigned deadline = !window_used && !status_changed && !showing_results && !FINISHED ? 204 : 192;
#ifdef SIX_CARS
    // Six cars: the overlay takes up to about 29 lines. Starting by line 192
    // still ends it before line 228, when the next refresh begins.
    if (duel) deadline=PURSUIT ? 184 : 192;
#else
    if (duel) deadline-=8;
#endif
    while (REG16(0x04000006)>=deadline) {}
#ifdef RENDER_TOUR
    while (REG16(0x04000006)<160) {}
#else
    ticks_until_vblank();
#endif
#ifndef RENDER_TOUR
    if (restore_palette) {
        transfer(level->palette,(void *)0x05000000,512);
        restore_palette=0;
    }
#endif
    overlay();
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
    weather_blend(storm.mix);
#endif
    REG16(0x04000020) = mirror ? -modes[reduced].pa : modes[reduced].pa;
    *(volatile int32_t *)0x04000028 = mirror ? (modes[reduced].cols<<8)-1 : 0;
    *(volatile int32_t *)0x0400002c = 0;
    REG16(0x04000026) = modes[reduced].pd;
    unsigned disp=0x1444 | (page<<4) | (window_used<<15);
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
    if (iris_next || iris_on) disp|=iris_show();
    else if (RESULTS_DUE()) disp|=chart_window;
    if (cold) while (REG16(0x04000006)<160) {}
#endif
    REG16(0x04000000)=disp;
}

#ifndef RENDER_TOUR
// Triple búfer en la resolución mínima (120x80). Cada página del modo 4
// tiene sitio para varias imágenes: S0 = página 0 arriba, S1 = página 1
// arriba, S2 = página 0 abajo. La página 1 abajo guarda una copia de la VRAM
// de objetos (16 KB) y de la OAM (1 KB). Al acabar un fotograma, el panel
// se prepara en esas copias y queda pendiente; la interrupción de VBlank lo
// copia todo con DMA0 y cambia el fondo a la vez, así que coches, máscara y
// fondo siguen cambiando juntos. Mientras tanto ya se dibuja el siguiente.
enum { TRI_OBJ = 0x0600eb00, TRI_OAM = TRI_OBJ+0x4000 };
static volatile int tri_pending;
static int tri_on, tri_shown, tri_next, tri_last, tri_prev;
static struct { int32_t x, y; int16_t pa, pd, light; uint16_t dispcnt; } tri_regs;
static inline volatile uint16_t *tri_slot(int s) {
    return (volatile uint16_t *)(s==1 ? 0x0600a000 : s==2 ? 0x06004b00 : 0x06000000);
}
static inline __attribute__((always_inline)) void send_tiles(unsigned start,unsigned end) {
    volatile uint32_t *dma0=(volatile uint32_t *)0x040000b0;
    dma0[0]=TRI_OBJ+start*32;
    dma0[1]=0x06014000+start*32;
    dma0[2]=0x84000000 | ((end-start)*8);
    __asm__ volatile ("nop; nop" ::: "memory");
}
static ROM_FN void vblank_irq(void) {
#ifdef CD_AUDIO
    if (scaled_playing) volume_wrap();
    if (iris_on) iris_dma(iris_on);
#endif
    if (tri_pending) {
        volatile uint32_t *dma0 = (volatile uint32_t *)0x040000b0;
#ifdef CD_AUDIO
        // Always transfer the timer, position, gear, warnings, map and
        // shadow, including the pursuit count that reuses the map.
        unsigned dirty=obj_dirty;
        send_tiles(0,dirty&COPY_RIVALS ? 128:48);
        if ((dirty&COPY_DIAL) && dial_from<dial_to) send_tiles(dial_from,dial_to);
        send_tiles(208,dirty&COPY_CAR ? 384:256);
        send_tiles(dirty&COPY_WINDOW ? 384:448,512);
#else
        send_tiles(0,512);
#endif
        dma0[0] = TRI_OAM;
        dma0[1] = 0x07000000;
        dma0[2] = 0x84000000 | 256;
        __asm__ volatile ("nop; nop" ::: "memory");
        REG16(0x04000020) = tri_regs.pa;
        REG16(0x04000026) = tri_regs.pd;
        *(volatile int32_t *)0x04000028 = tri_regs.x;
        *(volatile int32_t *)0x0400002c = tri_regs.y;
#ifdef CD_AUDIO
        weather_blend(tri_regs.light);
#endif
        REG16(0x04000000) = tri_regs.dispcnt;
        tri_shown = tri_next;
        tri_pending = 0;
    }
    REG16(0x04000202) = 1;
    REG16(0x03007ff8) |= 1;
}
static ROM_FN void start_irq(void) {
    *(volatile uint32_t *)0x03007ffc = (uint32_t)vblank_irq;
    REG16(0x04000004) |= 8;
    REG16(0x04000200) = 1;
    REG16(0x04000208) = 1;
}
static ROM_FN void vram_copy(uint32_t src, uint32_t dst, unsigned bytes) {
    transfer((const void *)src,(volatile void *)dst,bytes);
}
static ROM_FN void enter_triple(unsigned page) {
    vram_copy(0x06014000,TRI_OBJ,0x4000);
    vram_copy(0x07000000,TRI_OAM,0x400);
    oam_base = TRI_OAM;
    obj_base = TRI_OBJ;
    tri_shown = tri_last = page^1;
    tri_prev = 2;
    tri_pending = 0;
    tri_on = 1;
}
// Back to double buffering: wait for the last frame, then move the copies
// to the real OAM and VRAM and the image to page 1 during one VBlank.
static ROM_FN unsigned leave_triple(void) {
    while (tri_pending) {}
    tri_on = 0;
    while (REG16(0x04000006)<160) {}
    if (tri_shown!=1) {
        vram_copy((uint32_t)tri_slot(tri_shown),0x0600a000,240*80);
        REG16(0x04000000) = (REG16(0x04000000)&~16) | 16;
        *(volatile int32_t *)0x0400002c = 0;
    }
    vram_copy(TRI_OBJ,0x06014000,0x4000);
    vram_copy(TRI_OAM,0x07000000,0x400);
    oam_base = 0x07000000;
    obj_base = 0x06014000;
    return 0;
}
static ROM_FN int triple_wanted(void) {
#ifdef NO_TRIPLE
    return 0;
#endif
    return duel && race.running && !FINISHED && reduced==HALF && !restore_palette;
}
// Hand the finished frame in slot s to the VBlank interrupt.
static ROM_FN void commit_triple(int s) {
    while (tri_pending) {
        // Same use of the wait as ticks_until_vblank().
        unsigned line = REG16(0x04000006);
        if (line>=160-TICK_MARGIN) continue;
        uint32_t now = cycles();
        if (tick_debt+(int32_t)(now-tick_last)+(int32_t)(160-line)*1232 < TICK_CYCLES) continue;
        tick_debt += now-tick_last;
        tick_last = now;
        run_tick();
        ++early_ticks;
        early_cycles += cycles()-now;
    }
    overlay();
#ifdef CD_AUDIO
    tri_regs.light=storm.mix;
#endif
    tri_regs.pa = mirror ? -modes[reduced].pa : modes[reduced].pa;
    tri_regs.pd = modes[reduced].pd;
    tri_regs.x = mirror ? (modes[reduced].cols<<8)-1 : 0;
    tri_regs.y = s==2 ? 80<<8 : 0;
    tri_regs.dispcnt = 0x1444 | ((s==1)<<4) | (window_used<<15);
    tri_next = s;
    tri_prev = tri_last;
    tri_last = s;
    tri_pending = 1;
}
#endif
#ifdef RENDER_TOUR
#include "tour.h"
#else
// Medidas de rendimiento de la carrera (palabras 20-29 de 0x02000000): coste
// total, fotogramas, fotogramas en FULL/HALF/MEDIUM, peor coste en ciclos y
// reparto por fases. Las lee gba/pruebas/rendimiento/medir.py.
static ROM_FN void measure_frame(volatile int *stats,uint32_t start) {
    if (race.running && !FINISHED) {
        // 26: física y cámara, 27: borrado, 28: escena, 29: panel y resto.
        stats[26] += stats[17]-start;
        stats[27] += stats[18]-stats[17];
        stats[28] += stats[19]-stats[18];
        stats[29] += start+stats[0]-stats[19];
        stats[20] += stats[0];
        stats[21]++;
        stats[22+reduced]++;
        if (stats[0]>stats[25]) stats[25] = stats[0];
    } else if (!race.running) for (int i=20;i<30;i++) stats[i] = 0;
}

static ROM_FN void adjust_detail(int cost) {
    // On the grid there is no moving scenery to keep up with.
    if (!race.running) return;
    // A very slow first frame already missed three refreshes.
    // Avoid waiting for a second one before reducing background detail.
    if (cost>1000000 && reduced!=HALF) {
        reduced = HALF;
        pressure = 0;
        return;
    }
    // Two refreshes take 561792 cycles. Leave enough margin to update OBJ
    // during VBlank. Filter smaller fluctuations over multiple frames.
    enum detail target = reduced;
#ifdef CD_AUDIO
    // The mixer runs after display. Budget its time and the OBJ uploads
    // before comparing a frame with the two-refresh target.
    cost+=duel ? 65000 : 45000;
#endif
    if (reduced==FULL) {
        if (cost>845000) target=HALF;
        else if (cost>550000) target=MEDIUM;
    } else if (reduced==MEDIUM) {
        if (cost>582000) target=HALF;
        else if (cost<435000) target=FULL;
    } else if (cost<422000) target=MEDIUM;
    if (target==reduced) {
        pressure = 0;
        return;
    }
    // Count consecutive requests in the same direction. At MEDIUM a
    // cheap frame must not count towards a downgrade on the next frame.
    // A large overrun (over two refreshes plus 88k cycles) needs no repeat.
    int finer = target==FULL || reduced==HALF;
    if (finer) pressure = pressure<0 ? 1 : pressure+1;
    else pressure = pressure>0 ? -1 : pressure-1;
    if (pressure >= (target==FULL ? 5 : 2) || pressure<=-2 ||
        (pressure<0 && cost>650000)) {
        reduced = target;
        pressure = 0;
    }
}
#endif

// Keep the scanline loop and five drivers in IWRAM. The outer loop runs
// just once per submitted frame, even when several physics ticks are due.
extern void clear_rows(volatile void *first,uint32_t fill,int count);
static __attribute__((noinline,long_call,optimize("Os"))) void clear_view(const uint32_t *clear) {
    if (reduced==HALF) { clear_rows(back,*clear,rows); return; }
    volatile uint32_t *dma = (volatile uint32_t *)0x040000d4;
    dma[0] = (uint32_t)clear;
    for (int y=0;y<rows;y++) {
        dma[1] = (uint32_t)(back+y*120);
        dma[2] = 0x85000000 | (cols>>2);
        __asm__ volatile ("nop; nop" ::: "memory");
    }
}
#ifdef CD_AUDIO
int main(void) ROM_FN;
#else
int main(void) __attribute__((optimize("Os")));
#endif
int main(void) {
    REG16(0x04000000) = 128;
    for (int i=0;i<128;i++) REG16(0x07000000+i*8) = 512;
    start_clock();
#ifndef RENDER_TOUR
    audio_init();
#endif
    unsigned page = 0, previous = 0;
#if !defined(RENDER_TOUR) && !defined(REPLAY_STAGE)
    boot_sequences();
#ifdef SIX_CARS
    load_grid();
#ifdef CD_AUDIO
    load_records();
    ghost_load();
#endif
#else
    if (STAGE_COUNT==7) load_progress();
#endif
    page=browse(0,0);
    previous=~REG16(0x04000130)&1023;
    unsigned release=previous;
#else
    reset();
#endif
#ifdef RENDER_TOUR
    uint32_t last = cycles(), remainder = 0;
#else
    tick_last = cycles();
    tick_debt = 0;
    start_irq();
#endif
    volatile int *stats = (volatile int *)0x02000000;
    for (;;) {
        uint32_t start = cycles();
#ifdef RENDER_TOUR
        tour_pose();
#else
        unsigned keys = ~REG16(0x04000130)&1023;
#ifndef REPLAY_STAGE
        release&=keys;
        keys&=~release;
#endif
        unsigned pressed = keys & ~previous;
        previous = keys;
#ifndef REPLAY_STAGE
#ifdef CD_AUDIO
        if (pressed&780) camera_code(pressed,keys);
#endif
        if ((pressed&(1|2|4|8|128|768)) && tri_on) page = leave_triple();
        if (((pressed&(1|2|4|8|128|768)) || (RESULTS_DUE() && (pressed&64))) &&
            handle_menu(pressed,keys,&page)) {
            release=~REG16(0x04000130)&1023;
            previous=0;
            tick_last=cycles();
            continue;
        }
#endif
#ifdef CD_AUDIO
        if (manual_box) {
            // Reserve both shoulders together for recovery.
            if (race.running && !FINISHED && !(keys&8) && (keys&768)!=768) {
                if ((pressed&256) && drive.gear<2) ++drive.gear;
                if ((pressed&512) && drive.gear>0) --drive.gear;
            }
            keys&=~768u;
        }
#endif
        stats[6] = start-tick_last;
        tick_debt += start-tick_last;
        tick_last = start;
        tick_keys = mirror ? (keys&~48u)|((keys&16)<<1)|((keys&32)>>1) : keys;
        int ticks = early_ticks;
        early_ticks = 0;
        while (tick_debt >= TICK_CYCLES) {
            ++ticks;
            run_tick();
        }
        follow(keys,ticks);
#ifdef CD_AUDIO
        if (storm.blast_until>race.ticks || (PURSUIT && chase.out==0))
            wreck_camera();
        else panel_shift=dial_shift=0;
        // Reflect the entire world and its OBJ layers together, after input.
        int normal_mirror=mirror;
        if ((cheats&SPIN) && race.running && !FINISHED) mirror^=(race.ticks>>7)&1;
#endif
        stats[17] = cycles();
#endif
#ifndef RENDER_TOUR
        int tall = rows>80; // height of the frame on screen
#endif
        cols = modes[reduced].cols;
        rows = modes[reduced].rows;
        lookup_scale = scales[reduced];
        unsigned cell = ((camera_z>>9)+64)*128 + (camera_x>>9)+64;
#ifdef RENDER_TOUR
        back = (volatile uint16_t *)(0x06000000 + page*0xa000);
#else
        int want = triple_wanted();
        if (tri_on && !want) page = leave_triple();
        // The copies would show below row 80 of page 1. Wait for page 0.
        else if (!tri_on && want && (page || !tall)) enter_triple(page);
        int slot = tri_on ? 3-tri_last-tri_prev : page;
        back = tri_on ? tri_slot(slot) : (volatile uint16_t *)(0x06000000 + page*0xa000);
#endif
#ifdef RENDER_TOUR
        static uint32_t clear;
        clear = tour_clear();
#else
        static const uint32_t clear = 0x01010101;
#endif
        clear_view(&clear);
#ifndef RENDER_TOUR
        stats[18] = cycles();
#endif
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
        // Give projection and particle ages the same clock and ground
        // height as the followed car. Restore before records and audio.
        int elapsed=FIELD_LIVE ? after_finish:0,driver_height=height;
        if (elapsed) {
            race.ticks+=elapsed;
            after_finish=0;
            if (TV_ACTIVE) height=cars_on_track[tv_driver-1].h;
        }
#endif
        int submitted = render(cell);
#ifndef RENDER_TOUR
        stats[19] = cycles();
#endif
#if defined(CD_AUDIO) && !defined(RENDER_TOUR)
        if (countdown || iris_on || iris_next) iris_prepare();
        race_effects();
        if (elapsed) {
            height=driver_height;
            after_finish=elapsed;
            race.ticks-=elapsed;
        }
#endif
        start_art();
        instruments();
        stats[0] = cycles()-start;
        stats[1] = player.x/UNIT;
        stats[2] = player.z/UNIT;
        stats[3] = height;
        stats[4] = player.speed;
        stats[5] = submitted;
        stats[7] = selected;
        stats[8] = drive.gear;
        stats[9] = drive.charge;
        stats[10] = drive.steer;
        stats[11] = circuit;
        stats[12] = race.segment;
        stats[13] = race.quarter;
        stats[14] = race.completed;
        stats[15] = race.ticks;
        stats[16] = cols;
#ifdef CD_AUDIO
        stats[116]=field_class;
        stats[117]=difficulty;
#endif
#ifndef RENDER_TOUR
        measure_frame(stats,start);
#endif
#ifdef SIX_CARS
        if (duel) report_grid();
#else
        if (duel) report_rival();
#endif
        else stats[32]=0;
#ifdef RENDER_TOUR
        display(page);
#else
        if (tri_on) commit_triple(slot);
        else display(page);
#endif
#ifdef RENDER_TOUR
        tour_capture(stats);
#else
#ifdef CD_AUDIO
        mirror=normal_mirror;
#endif
        race_audio();
        adjust_detail(stats[0]+early_cycles);
        early_cycles = 0;
#endif
        page ^= 1;
        REG16(0x02007ffc) = 0x600d;
    }
}
