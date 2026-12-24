// SPDX-License-Identifier: GPL-3.0-only
// Experimental field. Include after the duel's line follower. Driver 0 is
// the player. Preserve driver IDs when the starting order changes.
#pragma once
#include "six_grid.h"

#ifdef CD_AUDIO
static struct opponent cars_on_track[DRIVERS-1] FAST;
static uint16_t blocked[DRIVERS] FAST;
static struct { unsigned tick,origin; int sign; } escape_state[DRIVERS];
#else
static struct opponent cars_on_track[DRIVERS-1];
#endif
static struct grid_origin { int x,z,h,angle,material; unsigned phase; } origins[DRIVERS];
static uint32_t finish_times[DRIVERS];
#ifdef CD_AUDIO
// The nose can cross before the driving line wraps. Keep the centre's
// lap for navigation and credit the crossing once for scoring.
static ROM_FN int scored_laps(int id) {
    return cars_on_track[id-1].completed+((nose_over>>id)&1);
}
static ROM_FN int rival_crossing(int id,struct opponent *o) {
    if (o->completed<0 || (nose_over&(1u<<id)) ||
        (!PURSUIT && o->completed!=2)) return 0;
    int h=flights[id].mode==WEATHER_AIR ? flights[id].y/10:o->h;
    if (!line_hit(grid_model(id),o->x,o->z,h,o->angle,o->pace*13554)) return 0;
    nose_over|=1u<<id;
    if (PURSUIT) return 0;
    o->completed=3;
    o->finish=race.ticks;
    o->place=2;
    return 1;
}

static ROM_FN int fly_to_line(int id,struct opponent *car) {
    fly_cpu(id,car);
    // The line follower pauses in flight. Its phase still describes
    // takeoff, so bound the search using the current world position.
    if (car->phase<(level->line->count<<12) || wrecked_at(id,race.ticks)) return 0;
    const struct drive_node *line=level->line->node;
    if ((unsigned)(car->x-line->x+512)>1024 ||
        (unsigned)(car->z-line->z+512)>1024) return 0;
    return rival_crossing(id,car);
}
#endif

static ROM_FN int setup_field(const struct standings *cup) {
#ifdef CD_AUDIO
    nose_over=0;
#endif
    int a=direction(), c=sin_turn(a+256), s=sin_turn(a);
    for (int i=0;i<DRIVERS;i++) {
        int slot=cup->slot[i], x,z,h=height;
        grid_position(slot,c,s,&x,&z);
        int mat=ground_at(level->track,level->x+x,height+50,level->z+z,&h);
        origins[i]=(struct grid_origin){x,z,h,a,mat,0};
        finish_times[i]=0;
#ifdef CD_AUDIO
        blocked[i]=0;
#endif
        if (!i) continue;
        start_rival();
        rival.phase-=(slot/2)*180*256;
        rival.x=x;
        rival.z=z;
        rival.h=h;
        rival.side=slot&1 ? -1 : 1;
        rival.offset=60*rival.side;
        if (rival.phase>=(level->line->count<<13)) return 0;
        cars_on_track[i-1]=rival;
        origins[i].phase=rival.phase;
#ifdef CD_AUDIO
        // Grid places with a clear view of the road launch with the turbo.
        boosts[i].ready=(boost_start[circuit][field_class]>>slot)&1 ? 0:105;
#endif
    }
    return 1;
}

// The common case is a clear stretch of road. Keep just this bounded
// phase scan in IWRAM and visit the passing logic only for nearby cars.
// The unsigned subtraction handles the two sides of the lap boundary.
enum { FREE_PACE=65535 };
static DECISION_FN int in_traffic(unsigned mask,const int *gaps);
static __attribute__((long_call,noinline,optimize("Os"))) int traffic(int i) {
    int gaps[DRIVERS-1];
    unsigned length=level->line->count<<13, mask=0, look_ahead=(avoid_range+90)*256;
    for (int j=0;j<DRIVERS-1;j++) {
        unsigned d=cars_on_track[j].phase-rival.phase+90*256-1;
        if (d>=length) d+=((int)d<0 ? length:-length);
        if (d<look_ahead && j!=i) {
            gaps[j]=(int)d-90*256+1;
            mask|=1u<<j;
        }
    }
    if (mask) return in_traffic(mask,gaps);
    rival.lane=0;
    return FREE_PACE;
}

#ifdef CD_AUDIO
static inline __attribute__((always_inline)) void cpu_pair(int id,struct opponent *car,int other,struct opponent *o) {
    struct bump hit;
    if ((unsigned)(car->x-o->x+174)<=348 && (unsigned)(car->z-o->z+174)<=348 &&
        !car->cooldown && !o->cooldown && !car->lift &&
        (unsigned)(o->h-car->h+55)<=110 &&
        hulls(car->x-o->x,car->z-o->z,field_models[id],field_models[other],
              car->angle,o->angle,&hit) &&
        body_contact(id,other,car->x-o->x,car->z-o->z)) {
        struct motion a,b;
        int speed=closing_speed(
            contact_speed(id,car,car->angle-(yaw_cpu[id].angle>>8),
                          hit.x,hit.z,hit.arm_a,&a)
           +contact_speed(other,o,o->angle-(yaw_cpu[other].angle>>8),
                          -hit.x,-hit.z,hit.arm_b,&b));
        if (speed<0) {
            crunch(id,car,other,o,(car->h+o->h)/2,&hit,-speed);
            int m=models[field_models[other]].mass;
            int dv=(-speed)*m/(m+models[field_models[id]].mass);
            deflect(id,car,a,hit.arm_a,dv);
            deflect(other,o,b,hit.arm_b,-speed-dv);
            int px=car->x-player.x/UNIT,pz=car->z-player.z/UNIT;
            if ((unsigned)(px+600)<1200 && (unsigned)(pz+600)<1200) car->contacts++;
        }
    }
}
#endif

#ifdef CD_AUDIO
// PC 4134e0 chooses the nearest centre before testing the front cone.
// Distance ties keep the lower driver ID. Reject a different deck and
// inactive vehicles. Only compare squares after bounding both axes.
static ROM_FN int closest_driver(void) {
    int range=avoid_range,best=range*range,who=-1;
    for (int id=0;id<DRIVERS;id++) {
        if (id==active_driver) continue;
        const struct opponent *o=id ? cars_on_track+id-1:0;
        int dx=(id ? o->x:player.x/UNIT)-rival.x;
        if ((unsigned)(dx+range-1)>=2u*range-1) continue;
        int dz=(id ? o->z:player.z/UNIT)-rival.z;
        if ((unsigned)(dz+range-1)>=2u*range-1) continue;
        int d=dx*dx+dz*dz;
        if (d>=best || (unsigned)((id ? o->h:height)-rival.h+55)>110) continue;
        if (id ? (o->finish || o->lift || flights[id].mode) : airborne) continue;
        if (wrecked(id)) continue;
        best=d; who=id;
    }
    return who;
}

static DECISION_FN void pass_nearest(void) {
    int id=closest_driver();
    if (id<=0) return;
    const struct opponent *o=cars_on_track+id-1;
    if (forks_cpu[active_driver].road!=forks_cpu[id].road) return;
    int dx=o->x-rival.x,dz=o->z-rival.z;
    int c=sin_turn(rival.angle+256)>>6,s=sin_turn(rival.angle)>>6;
    int along=(dx*c+dz*s)>>14,side=(dz*c-dx*s)>>14;
    if (along<=car_boxes[field_models[active_driver]][1]-car_boxes[field_models[id]][0]) return;
    const struct drive_node *road=road_node(id,o->phase>>13);
    int target=avoid_lane(along,o->offset,road->left,road->right,rival.lane,
                          field_models[id],o->angle,side);
    // At a standstill the obstacle will not clear our line before the
    // next planning slot. Finish moving to the safe side of its hull.
    if (!o->pace && along<=280 && target!=rival.lane) {
        int clear=o->offset+(target<o->offset ? -60:60);
        if (clear>=road->left && clear<=road->right) target=clear;
    }
    if (o->pace && target!=rival.lane) target=blend_pass(rival.lane,target);
    rival.lane=target;
}
#endif
// The speed cap follows the queue along the driving line, independently
// of the car chosen for steering. Keep pair contacts at 72 Hz.
// Returns a Q8 speed cap. Keep steering even when trapped in a queue.
// The PC cone ignores a car slightly to one side and the driver brushes
// past it. Here the queue would stop us behind it, so finish the move.
static DECISION_FN void pass_stopped(int id,const struct opponent *o,int across) {
    if (rival.lane || forks_cpu[active_driver].road!=forks_cpu[id].road) return;
    const struct drive_node *a=road_node(active_driver,o->phase>>13);
    int side=across<0 ? -60:60;
    if (o->offset+side<a->left || o->offset+side>a->right) side=-side;
    if (o->offset+side>=a->left && o->offset+side<=a->right) rival.lane=o->offset+side;
}

static DECISION_FN int in_traffic(unsigned mask,const int *gaps) {
    int nearest=-1, ahead=avoid_range*256, alongside=0;
    for (int j=0;mask;j++,mask>>=1) {
        if (!(mask&1)) continue;
        struct opponent *o=cars_on_track+j;
        if (o->finish) continue;
        int d=gaps[j];
#ifdef CD_AUDIO
        if (o->lift || flights[j+1].mode==REJOIN ||
            (race.ticks<impacts[j+1].until && wrecked(j+1))) continue;
        if (forks_cpu[active_driver].road!=forks_cpu[j+1].road) {
            int dx=o->x-rival.x,dz=o->z-rival.z;
            if ((unsigned)(o->h-rival.h+55)>110 || (unsigned)(dx+160)>320 ||
                (unsigned)(dz+160)>320 || dx*dx+dz*dz>160*160) continue;
            int c=sin_turn(rival.angle+256)>>6,s=sin_turn(rival.angle)>>6;
            if ((unsigned)(((dz*c-dx*s)>>14)+40)>80) continue;
            d=((dx*c+dz*s)>>14)*256;
        }
#endif
#ifdef CD_AUDIO
        int id=active_driver,other=j+1;
        // Both drivers see short gaps. Only the follower resolves a pair.
        if (d>0 || (!d && id<other)) cpu_pair(id,&rival,other,o);
#else
        int across=rival.offset-o->offset;
        if (d>-72*256 && d<72*256 && across>-40 && across<40 && !rival.cooldown) {
            rival.offset+=across>=0 ? 14 : -14;
            if (d>0) rival.pace=rival.pace>200 ? rival.pace-200 : 0;
            rival.cooldown=12;
            // The bump is heard only near the player, like a 3D sound.
            int px=rival.x-player.x/UNIT, pz=rival.z-player.z/UNIT;
            if (px>-600 && px<600 && pz>-600 && pz<600) rival.contacts++;
        }
#endif
        if (d<90*256) alongside=1;
        if (d>0 && d<ahead) { ahead=d; nearest=j; }
    }
    if (nearest<0) {
        // Back to the racing line once nobody is alongside.
        if (!alongside) rival.lane=0;
        return FREE_PACE;
    }
    const struct opponent *o=cars_on_track+nearest;
#ifdef CD_AUDIO
    // PC 422680 advances a single planning slot per 36 Hz step.
    // The other five drivers retain their steering between decisions.
    if (race.ticks%12==2u*active_driver) pass_nearest();
#endif
    int across=rival.offset-o->offset;
    if (across>=52 || across<=-52) return FREE_PACE;
#ifdef CD_AUDIO
    if (o->pace<540 && race.ticks%12==2u*active_driver) pass_stopped(nearest+1,o,across);
    // PC drivers never slow down for a moving car. They steer or bump.
    if (o->pace>=540) return FREE_PACE;
    int gap=car_boxes[field_models[active_driver]][1]-car_boxes[field_models[nearest+1]][0];
#else
    rival.lane=o->offset+(o->offset>0 ? -60 : 60);
#endif
    // Close one sixteenth of the remaining buffer per step. Never
    // drive through a stopped car, even when its stored pace is stale.
#ifdef CD_AUDIO
    // Keep four units clear between the actual bumpers, including buses.
    int free_gap=ahead-(gap+4)*256;
#else
    int free_gap=ahead-76*256;
#endif
    if (free_gap<=0) return 0;
    int cap=o->pace+(free_gap>>4);
    return cap<free_gap ? cap : free_gap;
}

#ifdef CD_AUDIO
// Only inspect the space behind a driver during the reverse manoeuvre.
static ROM_FN int rear_clear(int id) {
    int heading=rival.angle-(yaw_cpu[id].angle>>8);
    int c=sin_turn(heading+256)>>6,s=sin_turn(heading)>>6;
    for (int j=0;j<DRIVERS;j++) {
        if (j==id) continue;
        const struct opponent *o=j ? cars_on_track+j-1 : 0;
        if (o ? (o->finish || o->lift) : airborne) continue;
        if ((unsigned)((o ? o->h : height)-rival.h+55)>110) continue;
        int dx=(o ? o->x : player.x/UNIT)-rival.x;
        int dz=(o ? o->z : player.z/UNIT)-rival.z;
        if ((unsigned)(dx+110)>220 || (unsigned)(dz+110)>220) continue;
        int along=(dx*c+dz*s)>>14;
        if (along<=0 && along>=-86 && (unsigned)(((dz*c-dx*s)>>14)+46)<=92)
            return 0;
    }
    return 1;
}

// PC race/load.c s_tracks maps 1,4,5 to USA, Austria and Iceland.
// Only Austria tests the signed segment (the main route).
static ROM_FN int forced_escape(int id) {
    int piece=rival.piece;
    return (circuit==6 && piece>84 && piece<95 && rival.offset<0) ||
           (circuit==0 && piece>61 && piece<65 && !forks_cpu[id].road) ||
           (circuit==4 && piece>=146 && piece<=148);
}

static ROM_FN int slip_cpu(int id,int cap);
// IGN_WIN 4134e0. Convert the 36 Hz counter to 72 Hz.
static ROM_FN int escape_queue(int id,int cap) {
    unsigned now=race.ticks;
    // A flight or an impact in the middle ends the skid.
    if (slips[id].wide && now-escape_state[id].tick!=1) slips[id].kind=0;
    if (slips[id].kind) {
        escape_state[id].tick=now-1;
        escape_state[id].origin=rival.phase;
        int pace=slip_cpu(id,cap);
        if (pace>=0) {
            escape_state[id].tick=now;
            return pace;
        }
        if (blocked[id]<87) cap=0;
    }
    int t=blocked[id];
    if (now-escape_state[id].tick!=1) t=0;
    escape_state[id].tick=now;
    // A car across the road counts even while it still has forward speed.
    int across=(unsigned)(yaw_cpu[id].angle+58411)>116822;
    if (now<240 || flights[id].mode || rival.lift || now<impacts[id].until ||
        (!across && ((t<=86 && (cap>537 || rival.pace>537)) ||
         (t>86 && rival.pace>537 && !forced_escape(id))))) {
        slips[id].kind=blocked[id]=0;
        return cap;
    }
    // A slow but moving queue is different from being wedged in place.
    if (!across && t==86 && rival.phase-escape_state[id].origin>=road_step(id,36*256)) t=0;
    if (!t) escape_state[id].origin=rival.phase;
    if (++t>=303) t=0;
    blocked[id]=t;
    if (t<87 || t>=216) return cap;
    if (t>=195) {
        rival.lane=rival.offset;
        return cap;
    }
    unsigned i=rival.phase>>13;
    const struct drive_node *a=road_node(id,i);
    if (t==87) {
        int side=yaw_cpu[id].angle ? (yaw_cpu[id].angle>0 ? -1:1) : rival.side;
        if (a->right-rival.offset<52) side=-1;
        if (rival.offset-a->left<52) side=1;
        escape_state[id].sign=side;
        boosts[id].end=now;
        boosts[id].lit=now-BOOST_TAIL;
    }
    // Keep forward pace non-negative for traffic, impacts and lap timing.
    // Move back at most 1.5 world units per tick, easing at either end.
    int ramp=t-86;
    if (ramp>195-t) ramp=195-t;
    unsigned step=road_step(id,ramp<16 ? ramp*24 : 384);
    rival.lane=rival.offset;
    if (rival.phase<step || !rear_clear(id)) return 0;
    unsigned prev=(rival.phase-step)>>13;
    if (prev!=i) {
        // Never roll over a fork boundary or back off a ramp.
        for (int j=0;j<3;j++) {
            const struct fork_info *p=&cpu_forks[circuit][j];
            if (i==p->first || i==p->last) return 0;
        }
        if (road_node(id,prev)->lift || a->lift) return 0;
    }
    rival.phase-=step;
    if (t>=108) rival.lane=forced_escape(id) ? -100 : escape_state[id].sign*70;
    return 0;
}

static ROM_FN void end_skid(int id) {
    turning_cpu&=~(1u<<id);
    yaw_cpu[id].rate=yaw_cpu[id].angle=0;
    sliding_cpu&=~(1u<<id);
    yaw_cpu[id].velocity=yaw_cpu[id].remainder=yaw_cpu[id].frac=0;
}

static ROM_FN int skid_control(int id,int cap) {
    struct yaw_state *y=yaw_cpu+id;
    if ((flights[id].mode!=REJOIN && (flights[id].mode || rival.lift)) ||
        race.ticks<impacts[id].until) {
        end_skid(id);
        return cap;
    }
    int a=y->angle,mag=a<0 ? -a:a;
    if (mag>58411) { // 1.4 radians across the road (4134e0)
        boosts[id].end=race.ticks;
        boosts[id].lit=race.ticks-BOOST_TAIL;
        return 0;
    }
    if (mag>4096) {
        int limit=MAX_PACE-((mag*96)>>10);
        if (cap>limit) cap=limit;
    }
    return cap;
}

static ROM_FN void integrate_yaw(int id) {
    struct yaw_state *y=yaw_cpu+id;
    if (rival.lift) {
        // Keep the last ground attitude until takeoff copies the motion.
        rival.angle=(rival.angle+(y->angle>>8))&1023;
        return;
    }
    if (rival.finish && !crossed_line(&rival)) {
        end_skid(id);
        return;
    }
    // Countersteer towards the driving line without snapping to its angle.
    int target=-y->angle/24;
    if (target>768) target=768;
    if (target< -768) target=-768;
    int change=target-y->rate;
    y->rate+=change>y->grip ? y->grip : change< -y->grip ? -y->grip : change;
    y->angle=((y->angle+y->rate+131072)&262143)-131072;
    if ((unsigned)(y->angle+128)<=256 && (unsigned)(y->rate+16)<=32) {
        turning_cpu&=~(1u<<id);
        y->rate=y->angle=0;
    }
    rival.angle=(rival.angle+(y->angle>>8))&1023;
}
#endif

// The last row is sometimes on a bend. Ease from the straight
// PC grid to the racing line by distance rather than frame count.
static ROM_FN void blend_grid(int i) {
    const struct grid_origin *o=origins+i+1;
    unsigned d=rival.phase-o->phase;
    if (d>=(level->line->count<<13)) d+=level->line->count<<13;
    if (d<256*320) {
        int x=o->x+(((int)(d>>8)*sin_turn(o->angle+256))>>20);
        int z=o->z+(((int)(d>>8)*sin_turn(o->angle))>>20);
        int t=d/10;
        rival.x=line_mix(x,rival.x,t);
        rival.z=line_mix(z,rival.z,t);
        rival.h=line_mix(o->h,rival.h,t);
        int da=((rival.angle-o->angle+512)&1023)-512;
        rival.angle=(o->angle+((da*t)>>13))&1023;
    }
}

#ifdef CD_AUDIO
// IGN_WIN 442d70. The brake goes fully on strictly after
// (driver count - finishing place) * 0.4 seconds. As in finish_order,
// the lower driver ID wins ties. Never advance lap or scoring state here.
static unsigned finish_skid_until[DRIVERS];
static ROM_FN void coast_home(int id,struct opponent *o) {
    if (!crossed_line(o)) return;
    if (o->cooldown) --o->cooldown;
    unsigned age=race.ticks-o->finish;
    if (!age) {
        finish_skid_until[id]=0;
        yaw_cpu[id].steer=0;
        // The crossing pose already includes lateral motion and yaw.
        if (nose_over&(1u<<id)) return;
    }
    if (age && (flights[id].mode==WEATHER_AIR || flights[id].mode==GAP_AIR)) {
        fly_cpu(id,o);
        return;
    }
    int returning=flights[id].mode==REJOIN;
    struct opponent touchdown;
    if (returning) touchdown=*o;
    if (age && !returning && !o->pace && separation[id]<=0 && !((turning_cpu|sliding_cpu)&(1u<<id))) return;
    int place=1;
    for (int j=0;j<DRIVERS;j++) {
        unsigned t=finish_times[j];
        if (t && (t<o->finish || (t==o->finish && j<id))) ++place;
    }
    const struct driving_line *line=level->line;
    unsigned length=line->count<<13;
    if (age*5u>(DRIVERS-place)*144u) {
        cpu_braking[id]=1;
        // race_brake: full pedal above 2 m/s sets ten PC ticks of skid.
        // 21.76 world units/m, Q8 at 72 Hz.
        if (o->pace>154) finish_skid_until[id]=race.ticks+20;
        // Same grip as lateral_step, converted from Q12 to Q8 per tick.
        const struct drive_node *road=line->node+(o->phase>>13);
        int mu=tyre_sum(road->surface,o->offset)>>1;
        int decel=(yaw_cpu[id].side*mu+(1<<21))>>22;
        if (decel<1) decel=1;
        o->pace=o->pace>decel ? o->pace-decel:0;
    }
    // drive_limited already advanced the phase on the crossing tick.
    if (age) o->phase+=contact_travel(id,o->pace);
    if (o->phase>=length) o->phase-=length;
    unsigned i=o->phase>>13;
    const struct drive_node *a=line->node+i,*b=i+1<line->count ? a+1 : line->node;
    int f=o->phase&8191;
    int lo=line_mix(a->left,b->left,f),hi=line_mix(a->right,b->right,f);
    if ((sliding_cpu|turning_cpu)&(1u<<id)) {
        active_driver=id;
        rival=*o;
        o->offset=lateral_step(id,o->offset,lo,hi,b->surface,a->surface);
    }
    if (o->offset<lo) o->offset=lo;
    if (o->offset>hi) o->offset=hi;
    int delta=((b->heading-a->heading+512)&1023)-512;
    o->angle=(a->heading+((delta*f)>>13))&1023;
    o->x=line_mix(a->x,b->x,f)-(((sin_turn(o->angle)>>6)*o->offset)>>14);
    o->z=line_mix(a->z,b->z,f)+(((sin_turn(o->angle+256)>>6)*o->offset)>>14);
    o->h=line_mix(a->h,b->h,f);
    o->lift=line_mix(a->lift,b->lift,f);
    o->piece=f<4096 ? a->piece:b->piece;
    if (turning_cpu&(1u<<id)) {
        rival=*o;
        integrate_yaw(id);
        o->angle=rival.angle;
    }
    if (returning) {
        steer_back(id,o,&touchdown);
        // A stopped finisher can be ahead of its lane sample. Never
        // pull it backwards just to clear the landing state.
        if (!o->pace && !o->lift && !flights[id].speed50 && !flights[id].bounce)
            flights[id].mode=0;
    }
}

// PC phys.c checks pairs after motion, including cars with f528 set.
// in_traffic skips finishers. Resolve those pairs exactly once here.
static ROM_FN void finish_contacts(int id) {
    struct opponent *car=cars_on_track+id-1;
    if (!crossed_line(car) || car->cooldown || car->lift) return;
    if ((!FINISHED || (!PURSUIT && !RESULTS_DUE())) && !wrecked_at(0,race.ticks) && (unsigned)(player.x/UNIT-car->x+174)<=348 &&
        (unsigned)(player.z/UNIT-car->z+174)<=348) {
        active_driver=id;
        rival=*car;
        const struct driving_line *line=level->line;
        unsigned i=car->phase>>13;
        const struct drive_node *a=line->node+i,*b=i+1<line->count ? a+1:line->node;
        int f=car->phase&8191;
        car_contact(0,0,line_mix(a->left,b->left,f),line_mix(a->right,b->right,f));
        *car=rival;
        if (car->cooldown) return;
    }
    for (int j=1;j<DRIVERS;j++) {
        struct opponent *o=cars_on_track+j-1;
        if (j==id || (o->finish && (j<id || !crossed_line(o))) ||
            o->lift || flights[j].mode || wrecked_at(j,race.ticks)) continue;
        cpu_pair(id,car,j,o);
        if (car->cooldown) return;
    }
}
#endif

#ifdef CD_AUDIO
static ROM_FN int finish_pairs(void) {
    if (PURSUIT) return 0;
    int arrivals=0;
    for (int id=1;id<DRIVERS;id++) {
        struct opponent *car=cars_on_track+id-1;
        if (!car->finish || car->finish!=race.ticks || finish_times[id]) continue;
        if (car->completed!=3) return -1;
        finish_times[id]=car->finish;
        arrivals++;
    }
    for (int id=1;id<DRIVERS;id++) if (finish_times[id])
        coast_home(id,cars_on_track+id-1);
    for (int id=1;id<DRIVERS;id++) if (finish_times[id]) finish_contacts(id);
    return arrivals;
}
#endif

#ifdef CD_AUDIO
static ROM_FN void check_displaced(void);
#endif
// Return new arrivals, or -1 on invalid progress.
#ifdef CD_AUDIO
static __attribute__((long_call,noinline,optimize("Os")))
#else
static ROM_FN
#endif
int advance_field(const struct standings *cup) {
    int arrivals=0;
#ifdef CD_AUDIO
    int finished=0;
    if (pushed_cpu) check_displaced();
#endif
    for (int i=0;i<DRIVERS-1;i++) {
        if (cars_on_track[i].finish) {
#ifdef CD_AUDIO
            finished=1;
#endif
            continue;
        }
#ifdef CD_AUDIO
        int mode=flights[i+1].mode;
        if (mode==RESPAWN || return_due(i+1)) {
            end_skid(i+1);
            return_cpu(i+1,cars_on_track+i);
            continue;
        }
        if (mode==WEATHER_AIR || mode==GAP_AIR) {
            end_skid(i+1);
            finished|=fly_to_line(i+1,cars_on_track+i);
            continue;
        }
        if (race.ticks<impacts[i+1].until && impacts[i+1].kind!=303) continue;
#endif
#ifdef SIX_CARS
        active_driver=i+1;
#endif
        rival=cars_on_track[i];
        // PC 422680 rotates the planning slot at 36 Hz. Model the first
        // opportunity to accelerate by driver ID, independent of grid row.
#ifdef CD_AUDIO
        if (race.ticks<=2u*(i+1)) continue;
#else
        if (race.ticks<60) {
            int slot=cup->slot[i+1];
            int delay=14*(slot/2)+22*(slot&1);
            if (race.ticks<=delay) continue;
        }
#endif
        int cap=FREE_PACE;
        if (race.ticks>=60
#ifdef CD_AUDIO
            && !mode
#endif
        ) cap=traffic(i);
#ifdef CD_AUDIO
        if (turning_cpu&(1u<<(i+1))) cap=skid_control(i+1,cap);
        if (cap<=537 || blocked[i+1]) cap=escape_queue(i+1,cap);
#endif
#ifndef CD_AUDIO
        int offset=rival.offset;
#endif
        drive_limited(cap);
#ifndef CD_AUDIO
        if (race.ticks<105) {
            int change=offset-rival.offset;
            rival.offset=offset;
            rival.x-=(change*sin_turn(rival.angle))>>20;
            rival.z+=(change*sin_turn(rival.angle+256))>>20;
        }
        if (rival.phase>=(level->line->count<<13) || (!PURSUIT && rival.completed>3)) return -1;
        if (rival.finish) {
            if (rival.completed!=3 || rival.finish!=race.ticks) return -1;
            finish_times[i+1]=rival.finish;
            arrivals++;
        }
#endif
        if (race.ticks<240) blend_grid(i);
#ifdef CD_AUDIO
        if (!rival.finish) {
            if (turning_cpu&(1u<<(i+1))) integrate_yaw(i+1);
            if (rival.lift) takeoff(i+1,&rival,GAP_AIR);
            else if (mode==REJOIN || flights[i+1].pending_piece)
                steer_back(i+1,&rival,cars_on_track+i);
            else if (impacts[i+1].kind==303) spring_back(i+1);
        } else finished=1;
        if (!PURSUIT && rival.completed>3) return -1;
        unsigned length=level->line->count<<13;
        if (rival.phase>=length-160u*256) {
            if (rival.phase>=length) return -1;
            if (!rival.finish) finished|=rival_crossing(i+1,&rival);
        }
#endif
        cars_on_track[i]=rival;
    }
#ifdef CD_AUDIO
    if (finished) return finish_pairs();
#endif
    return arrivals;
}
