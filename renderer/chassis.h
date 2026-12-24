// SPDX-License-Identifier: GPL-3.0-only
// IGN_WIN 0x424570 / 0x423f70 / 0x435350. Heights in Q8 world units,
// terrain angles in Q20 radians and suspension angles in Q10 degrees.
#pragma once
#include "grade.h"
extern const int8_t car_boxes[11][4];

struct chassis {
    struct patch cache[4];
    int y8[4], material[4], narrow, supported;
    int pitch,roll;
    int dx,dz,side,dive;
    int shown_side,shown_dive;
    unsigned stamp,scrape_end,corner;
    int shear,stretch;
    unsigned lip_tick;
    int lip_mean,lip_delta,lip_mask;
    unsigned ride;
    int ride_sum,ride_narrow,ride_run,ride_pitch,ride_roll,ride_y[4];
};
static struct chassis chassis[1];

// PC contact.c stores successive means at car+128 and car+120.
// Sum Q8 wheel heights for a Q10 mean. At a lip use only the wheels
// still on the road. Never compare two different contact footprints.
static ROM_FN void sample_lip(const int *y) {
    int mask=chassis->supported, mean=0;
    if (mask==15) mean=y[0]+y[1]+y[2]+y[3];
    else if (mask) {
        int count=0;
        for (int i=0;i<4;i++) if (mask&(1<<i)) { mean+=y[i]; count++; }
        mean=mean*4/count;
    }
    int same=mask==(chassis->lip_mask&15) && chassis->lip_tick && race.ticks==chassis->lip_tick+1;
    chassis->lip_delta=same ? mean-chassis->lip_mean:0;
    chassis->lip_mean=mean;
    chassis->lip_tick=race.ticks;
    chassis->lip_mask=mask | (same ? 16:0);
}

static ROM_FN int wheel_impulse(int speed,int d) {
    // race_car_fall uses positive down. Here up is positive, in tenths.
    if ((speed<Q20(50.0/3.6) && (d>4096 || d< -4096)) ||
        -(int64_t)d*51200>(int64_t)speed*9) return 0;
    return (10*d+(d<0 ? -512:512))/1024;
}
static ROM_FN int lip_velocity(int speed) {
    if (!chassis->supported || race.ticks!=chassis->lip_tick || speed<=0) return 0;
    return wheel_impulse(speed,chassis->lip_delta);
}
static unsigned verge_steps;
// 424570 checks the original footprint, before the narrow retry.
static ROM_FN unsigned outside_steps(const int *m,unsigned previous) {
    if (m[0]<0 && m[1]<0 && m[2]<0 && m[3]<0) return 6;
    return m[0]>40 && m[1]>40 && m[2]>40 && m[3]>40 ? previous+1:0;
}
// At half width only a missing mesh counts. Do not count walls twice.
static inline void check_narrow(const struct chassis *b) {
    // The sign bit survives only when all four road probes failed.
    const int *m=b->material;
    if (b->narrow && (m[0]&m[1]&m[2]&m[3])<0) verge_steps=6;
}
// 424570 / 423f70 only overwrite these when all four indices are in
// the tyre table. A verge or wall can still supply height and pitch.
static struct tyre_state {
    int surface,traction,grip;
} last_tyres;

static ROM_FN void previous_tyres(struct controls *input) {
    check_narrow(chassis);
    // cars.c initializes the coefficients before the first road sample.
    input->surface=last_tyres.surface ? last_tyres.surface:Q20(.4);
    input->traction_accel=last_tyres.surface ? last_tyres.traction:Q20(4.2*9.81);
    input->grip_accel=last_tyres.surface ? last_tyres.grip:Q20(4.2*9.81);
    input->slope=input->surface>Q20(.4) ? 1:4;
}

static inline int bounded(int v,int limit) {
    return v < -limit ? -limit : v>limit ? limit:v;
}

static inline int surface_angle(int diff,int width,int scale) {
    // diff is the difference of two sums in Q8. Average the axle pair
    // and divide by its spacing to get a Q10 sine before the asin.
    int n=(int)(((int64_t)diff*span_recip[width]*scale)>>19);
    n=bounded(n,973);
    return n<0 ? -angle_q20[-n]:angle_q20[n];
}

// 424570 flags a wall from the full footprint, even when the narrow
// retry finds road under all four corners. Low rails count as for rivals.
static unsigned wall_touch;
static inline int upper_deck(void);
static ROM_FN void touch_wall(const struct chassis *b,int h) {
    int wall=0,deck=0;
    for (int k=0;k<4;k++) {
        int t=b->material[k],low=b->y8[k]>(h-20)*256;
        if ((unsigned)(t-10)<10) deck=1;
        if (t==80 || t==90 || t==91 || ((t==81 || t==92 || t==93) && low)) wall|=1;
        if (t==110 || t==120 || t==121 || t==130 || t==131 ||
            t==140 || t==141 || (t==111 && low)) wall|=2;
    }
    if (wall&(deck || upper_deck() ? 1:3)) wall_touch=race.ticks+1;
}

static ROM_FN void check_scrape(struct chassis *b,int speed) {
    // 424570 preserves the first wall readings across the narrow pass.
    // 432f20 uses the last matching corner for six 36 Hz steps.
    if (speed>100 || (speed==100 && b==chassis &&
        (player.speed>Q20(100.0/3.6) || player.speed< -Q20(100.0/3.6)))) {
        for (int j=3;j>=0;j--) if (b->material[j]==90) {
            b->corner=j;
            b->scrape_end=race.ticks+12;
            storm.scrape_until=race.ticks+42;
            break;
        }
    }
}

// PC 424570 samples the full footprint at body altitude before narrowing.
// Weather flight has no wheel cache. The shadow may be on another deck.
static ROM_FN int line_hit(int model,int x,int z,int h,int angle,int speed) {
    int last=level->course->count-1,previous=last;
    int c=sin_turn(angle+256)>>8,s=sin_turn(angle)>>8;
    int scale=1024+(kmh(speed)*1024+110)/220;
    const int8_t *box=car_boxes[model];
    for (int k=0;k<4;k++) {
        int a=box[k>>1],d=box[k==0 || k==3 ? 2:3],raw=-1;
        int u=level->x+x+(((a*c-d*s)*scale)>>22);
        int v=level->z+z+(((a*s+d*c)*scale)>>22);
        road_at(level->track,u,h+50,v,0,&raw);
        if ((unsigned)raw>=65535) continue;
        if (!(raw&2047) && previous==last) return 1;
        previous=raw&2047;
    }
    return 0;
}

static ROM_FN void air_line(const struct body *b,int h,int angle) {
    if (race.quarter==3 && race.segment==level->course->count-1 &&
        race.running && !FINISHED &&
        line_hit(selected,b->x/UNIT,b->z/UNIT,h,angle,b->speed))
        record_lap();
}

// IGN_WIN 424570 checks the timing line on the original footprint
// before narrowing. A corner may cross while the centre is still on
// the last piece. Keep the centre for navigation and clear the quarter
// immediately so that it cannot trigger a second split.
static ROM_FN void finish_corners(int x,int z,int c,int s) {
    if (race.segment!=level->course->count-1 || !race.running || FINISHED) return;
    int last=level->course->count-1,previous=last;
    for (int k=0;k<4;k++) {
        // The first pass identifies the full-size footprint. A
        // narrow retry overwrites the probes, so resample those corners.
        const struct span *face=chassis->cache[k].face;
        int raw=-1;
        if (!chassis->narrow) {
            if (!face) continue;
            raw=face->segment;
        }
        else {
            int scale=1024+(kmh(player.speed)*1024+110)/220;
            const int8_t *box=car_boxes[selected];
            int a=box[k>>1],d=box[k==0 || k==3 ? 2:3];
            int u=x+(((a*(c>>8)-d*(s>>8))*scale)>>22);
            int v=z+(((a*(s>>8)+d*(c>>8))*scale)>>22);
            road_at(level->track,u,height+50,v,0,&raw);
        }
        if ((unsigned)raw>=65535) continue;
        int piece=raw&2047;
        if (!piece && previous==last) { record_lap(); return; }
        previous=piece;
    }
}

// Corner order on PC: minX/minZ, minX/maxZ, maxX/maxZ, maxX/minZ.
// Independent X/Z offsets use the unrotated extents of the PC chassis.
static __attribute__((noinline,long_call,optimize("Os"))) int contact_plane(struct chassis *b,const int8_t *box,int x,int z,
                                int h,int speed,int c,int s,int piece,int dt) {
    int scale=1024+(speed*1024+110)/220;
    int rx[4],rz[4];
    int full=1;
    for (int k=0;k<4;k++) {
        int a=box[k>>1], d=box[k==0 || k==3 ? 2:3];
        rx[k]=((a*(c>>8)-d*(s>>8))*scale)>>10;
        rz[k]=((a*(s>>8)+d*(c>>8))*scale)>>10;
    }
    int narrow=0;
    for (;;) {
        int retry=0;
        full=1;
        for (int k=0;k<4;k++) {
            int u=x+(rx[k]>>(12+narrow)),v=z+(rz[k]>>(12+narrow));
            int y=h*256;
            int m=road_probe(level->track,u,h+50,v,&y,&b->cache[k]);
            b->material[k]=m;
            b->y8[k]=y;
            if (m>19) retry=1;
            if ((unsigned)m>=30) full=0;
        }
        if (!narrow && b==chassis)
            verge_steps=full ? 0:outside_steps(b->material,verge_steps);
        if (!retry || narrow) break;
        check_scrape(b,speed);
        if (b==chassis) touch_wall(b,h);
        narrow=1;
    }
    b->narrow=narrow;
    unsigned mask=0;
    int lim=(100+speed/2)*256;
    if (circuit==5 && (unsigned)(piece-194)<7) lim=5*256;
    for (int k=0;k<4;k++) {
        if ((unsigned)b->material[k]<80 && (unsigned)(b->y8[k]-h*256+lim)<=2*lim)
            mask|=1u<<k;
        else b->y8[k]=h*256;
    }
    b->supported=mask;
    // The longitudinal denominator grows with speed. The lateral one
    // deliberately doesn't (PC multiplies the clamped sine by -0.6).
    int length=((box[1]-box[0])*scale+512)>>10;
    if (length>384) length=384;
    int *y=b->y8;
    int roll=surface_angle(y[0]+y[1]-y[2]-y[3],length,1+narrow);
    int lateral=(int)(((int64_t)(y[0]+y[3]-y[1]-y[2])*span_recip[box[3]-box[2]]*(1+narrow))>>19);
    int pitch=angle_q20[(bounded(lateral,973)*3*(lateral<0 ? -1:1)+2)/5];
    if (lateral<0) pitch=-pitch;
    b->roll+=bounded(roll-b->roll,Q20(.1)*dt);
    b->pitch+=bounded(pitch-b->pitch,Q20(.1)*dt);
    return full;
}

static __attribute__((noinline,long_call,optimize("Os"))) int player_contact(int x,int z,int c,int s,struct controls *input) {
    struct chassis *b=chassis;
    int full=contact_plane(b,car_boxes[selected],x,z,height,kmh(player.speed),
                           c,s,race.segment,1);
    if (race.quarter==3) finish_corners(x,z,c,s);
    sample_lip(b->y8);
    input->pitch=b->pitch;
    input->roll=b->roll;
    if (!full) {
        previous_tyres(input);
        return 0;
    }
    int total=0;
    for (int i=0;i<4;i++) total+=grip_table[b->material[i]];
    input->surface=total/4;
    int factor=(int64_t)input->surface*current_car.traction>>20;
    input->traction_accel=(int64_t)factor*Q20(9.81)>>20;
    input->grip_accel=(int64_t)input->traction_accel*grip_by_class[difficulty]>>20;
    last_tyres=(struct tyre_state){input->surface,input->traction_accel,input->grip_accel};
    input->slope=input->surface>Q20(.4) ? 1:4;
    return 1;
}

// Clip world acceleration before rotating, as in 0x423f70. The factor
// 3*1024/3012 converts changes of displacement into Q10 degrees.
static __attribute__((noinline,long_call,optimize("Os"))) void sway(struct chassis *b,int dx,int dz,int c,int s,int dt) {
    int ax=bounded(dx-b->dx,UNIT/2),az=bounded(dz-b->dz,UNIT/2);
    b->dx=dx; b->dz=dz;
    int side=b->side-(((az*(c>>6)-ax*(s>>6))* (int64_t)16711)>>28);
    int dive=b->dive-(((ax*(c>>6)+az*(s>>6))* (int64_t)16711)>>28);
    for (int t=0;t<dt;t++) {
        side=(side*31785)>>15;
        dive=(dive*31785)>>15;
    }
    b->side=bounded(side,35*1024);
    b->dive=bounded(dive,20*1024);
    // Display rotation follows the sum, never feeding body motion back
    // into the tyre forces. 1 radian = 58670.88 Q10 degrees.
    int px=(int)(((int64_t)b->pitch*58671)>>20)+b->side;
    int pz=(int)(((int64_t)b->roll*58671)>>20)+b->dive;
    for (int t=0;t<dt;t++) {
        b->shown_side+=(px-b->shown_side)/4;
        b->shown_dive+=(pz-b->shown_dive)/4;
    }
}

// Project the local height gradient into screen space. Only the body
// tilts. The shadow stays fixed on the road and flips use their own art.
static ROM_FN void pose(struct chassis *b,int angle) {
    int c=sin_turn(angle+256)>>7,s=sin_turn(angle)>>7;
    int a=bounded(b->shown_dive,30*1024),d=bounded(b->shown_side,30*1024);
    b->shear=bounded(((a*c-d*s)>>21),54);
    b->stretch=bounded(((a*s+d*c)>>21),64);
}

// PC contact.c: in the air the nose drops 0.01 radians per 72 Hz tick, up
// to 45 degrees. Display only, sway() brings the body back on landing.
static ROM_FN void nose_drop(struct chassis *b,int dt) {
    b->shown_dive+=587*dt;
    if (b->shown_dive>45*1024) b->shown_dive=45*1024;
}

// Rivals use the same four corners, but only sample visible cars. The
// sampled driving line supplies their translation. Spread the terrain
// queries over several frames, leaving all race decisions at 72 Hz.
static struct chassis rival_chassis[5];
static ROM_FN void lean_opponent(int i,struct opponent *car) {
    struct chassis *b=rival_chassis+i;
    if (race.running && car->lift && car->frame<CAR_ANGLES) {
        unsigned age=race.ticks-b->stamp;
        if (!b->stamp || age>12) {
            *b=(struct chassis){0};
            age=1;
        }
        nose_drop(b,age);
        pose(b,car->angle-yaw);
        b->stamp=race.ticks;
        return;
    }
    if (!race.running || !car->pace || car->frame>=CAR_ANGLES) {
        b->stamp=0;
        b->stretch=b->shear=0;
        return;
    }
    unsigned dt=race.ticks-b->stamp;
    if (!dt && b->stamp) return;
    int a=car->angle,c=sin_turn(a+256),s=sin_turn(a);
    int step=(car->pace*UNIT)>>8;
    int dx=(int)((int64_t)c*step>>20),dz=(int)((int64_t)s*step>>20);
    int fresh=!b->stamp || dt>12;
    if (fresh) {
        *b=(struct chassis){.dx=dx,.dz=dz};
        dt=1;
    }
    unsigned phase=race.ticks+2*i;
    if (fresh || (phase>>3)!=((phase-dt)>>3)) {
        contact_plane(b,car_boxes[grid_model(i+1)],level->x+car->x,level->z+car->z,
                      car->h,(car->pace*3050)>>16,c,s,car->piece,fresh ? 1:8);
    }
    sway(b,dx,dz,c,s,dt);
    pose(b,a-yaw);
    b->stamp=race.ticks;
}
