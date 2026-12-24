#pragma once

// A ramp spans a different road, water or a ravine. Ignore those surfaces
// in flight. Measure progress along the exit direction, without steering
// the vehicle towards the landing or advancing its checkpoint early.
static struct {
    int x, z, height, dx, dz, span, peak, goal, curve, lip;
} ramp;

#ifdef CD_AUDIO
// The GBA route fixes both endpoints. Fit the first displacement to
// the wheel slope by scaling t*(n-t) above the chord in Q10.
static ROM_FN int fitted_peak(int *curve,int up,int drop_h,int n) {
    *curve=1024;
    if (n<2 || n>1024) return ramp_peak(n);
    int rise=up*n+10*drop_h;
    if (rise<=0) return ramp_peak(n);
    int denom=n*(n-1);
    int q=(int)(((int64_t)rise*1024+denom/2)/denom);
    if (q<=0 || q>=1024) return ramp_peak(n);
    *curve=q;
    int peak=((n*n*q>>10)*19)/(distance*4);
    return peak<1 ? 1:peak>66 ? 66:peak;
}
static ROM_FN int player_peak(int speed,int drop_h,int n) {
    ramp.curve=1024;
    if (n<2 || n>1024 || !(chassis->lip_mask&16) || !chassis->supported ||
        chassis->lip_tick!=race.ticks) return ramp_peak(n);
    return fitted_peak(&ramp.curve,lip_velocity(speed),drop_h,n);
}
static ROM_FN int curve_height(int curve,int t,int n) {
    int chord=t*(n-t);
    if (!curve || curve==1024) return chord;
    return (chord*curve+512)>>10;
}
static ROM_FN int curve_down(int curve,int dh,int t,int n) {
    int d=ramp_descent(dh,n)-2*(n-t);
    if (curve) d+=((2*t-n-1)*(curve-1024)+512)>>10;
    return d;
}
static inline int arc_height(int t,int n) { return curve_height(ramp.curve,t,n); }
static inline int arc_down(int dh,int t,int n) { return curve_down(ramp.curve,dh,t,n); }

// Keep the incoming velocity after the end of the chord. At 72 Hz
// semi-implicit gravity adds two tenths to the descent on each step.
static ROM_FN int player_air_y(int *down) {
    const struct flight *f=flights;
    int t=race.ticks-f->takeoff,n=f->duration;
    if (t<=n) {
        *down=arc_down(f->origin-f->end,t,n);
        return 10*height+arc_height(t,n);
    }
    int extra=t-n,d=arc_down(f->origin-f->end,n,n);
    *down=d+2*extra;
    return 10*f->end-extra*(d+extra+1);
}
#endif

// SRF records store the mean height of a triangle. At steep joins a
// lower deck can win the height test even with the normal 50-unit lead.
// Only accept a second hit on the road we are already following.
static ROM_FN int upper_road(const struct body *next, int material, int *h, int *segment) {
    int y, piece;
    int alt = road_at(level->track,level->x+next->x/UNIT,height+128,
                      level->z+next->z/UNIT,&y,&piece);
    if ((unsigned)alt<30 && piece!=UINT16_MAX &&
            (unsigned)(lap_segment(piece&2047)-race.segment+1)<=2 &&
            y>height-96 && y<=height+128) {
        *h=y;
        *segment=piece;
        return alt;
    }
#ifdef CD_AUDIO
    // A lower road (20..29) seen through an open upper deck is a
    // lethal landing, even though the same road is usable from below.
    if ((unsigned)(material-20)<10 && (unsigned)(storm.surface-10)<10 &&
        height-*h>96) return 110;
#endif
    return material;
}

static ROM_FN int launch_jump(const struct body *next, int material) {
    const struct waypoint *from = current_waypoint();
    if (!(from->map_z & 128) || (material!=110 && material!=131)) return 0;
    const struct waypoint *to = from+1;
    int x = player.x/UNIT, z = player.z/UNIT;
    int dx = to->x-x, dz = to->z-z;
    int span = dx*dx+dz*dz;
    if (span < 200*200 || span > 1400*1400 || next->speed < Q20(10)) return 0;
    int ax = x-from->x, az = z-from->z;
    if (ax*ax+az*az>400*400 || ax*(to->x-from->x)+az*(to->z-from->z)<0) return 0;
    int forward = (next->vx>>12)*dx + (next->vz>>12)*dz;
    if (forward <= 0) return 0;
#ifdef CD_AUDIO
    // A grazing exit reaches the side of the ramp corridor before
    // travelling even its shortest legal span (200). Do not build an
    // arc to a deck the car cannot reach. begin_jump handles the drop.
    int lateral=(next->vx>>12)*dz-(next->vz>>12)*dx;
    if (magnitude(lateral)*5>forward*8) return 0;
    // Project the same per-tick displacement used by advance_jump.
    int step=(next->vx/1152)*dx/UNIT+(next->vz/1152)*dz/UNIT;
    if (step<=0) return 0;
    int duration=span/step;
    // PC race_car_fall rejects a slope above four units per step
    // below 50 km/h. Only use the inferred slope on a miss. For an
    // aligned launch the chord to a lower deck is not the lip slope.
    int length=wall_root(span);
    int64_t offset=(int64_t)magnitude(lateral)*length;
    if (offset>(int64_t)320*forward) {
        int up=2*duration-ramp_descent(height-to->height,duration);
        if (next->speed<Q20(50.0/3.6) && magnitude(up)>40) return 0;
        // Beyond the first three quarters advance_jump checks the actual
        // landing and lip walls. For earlier exits probe the first point
        // outside the corridor, allowing for integer position rounding.
        if (offset*3>(int64_t)4*320*forward) {
            int goal=(side_id ? side_id : race.segment)+1;
            // lateral uses vx>>12. Convert back to the same map units
            // as advance_jump (vx / 1152 / UNIT) before probing the lip.
            int sideways=magnitude(lateral)/length;
            if (!sideways) return 0;
            int edge=(320*1152*UNIT/4096)/sideways;
            int sx=next->vx/1152, sz=next->vz/1152;
            for (int n=edge-1;;n++) {
                int h,piece;
                int px=level->x+(player.x+sx*n)/UNIT;
                int pz=level->z+(player.z+sz*n)/UNIT;
                int surface=road_at(level->track,px,to->height+50,pz,&h,&piece);
                if ((unsigned)surface<30 && (piece&2047)==goal) break;
                if (n==edge+2) return 0;
            }
        }
    }
#endif
    ramp.goal=race.segment+1;
#ifdef CD_AUDIO
    if (side_id) ramp.goal=side_id+1;
    flights[0].takeoff=race.ticks;
    ramp.lip=0;
    flights[0].speed50=flights[0].bounce=0;
#endif
    ramp.x=x;
    ramp.z=z;
    ramp.dx=dx;
    ramp.dz=dz;
    ramp.span=span;
    ramp.height=height;
#ifdef CD_AUDIO
    flights[0].duration=duration;
    flights[0].origin=height;
    flights[0].end=to->height;
    ramp.peak=player_peak(next->speed,height-to->height,duration);
#else
    ramp.peak=6+(next->speed>>21);
    if (ramp.peak>26) ramp.peak=26;
#endif
    // PC phys_step keeps turning the body in the air at its last rate.
    player=*next;
    airborne=1;
    return 1;
}

#ifdef CD_AUDIO
// The PC treats 110 and 131 as boundaries from below, but as a
// lethal drop and water when approached from deck 1, respectively.
// Surfaces 20..29 are ordinary roads unless reached from above.
enum { SINK_TICKS=WRECK_TICKS, SPRAY_TICKS=62 };
static struct { unsigned start; int floor,kind; } drop;
static inline int upper_deck(void) {
    return (unsigned)(storm.surface-10)<10;
}
static ROM_FN int drop_kind(int material) {
    if (material==131) return 131;
    if (material==110 || (unsigned)(material-20)<10) return 110;
    return 0;
}

// PC 0x422680 calls step_car on both half steps. Gravity is applied
// at 72 Hz, just as in gap_fall and weather_flight.
static ROM_FN void finish_drop(int x,int z) {
    flights[0].crush_until=0;
    struct impact *m=impacts;
    m->x=x; m->z=z; m->h=drop.floor+5; m->kind=drop.kind;
    wreck_charge(0);
    m->until=race.ticks+SINK_TICKS;
    m->immune=m->until+8;
    ++m->hits;
    storm.blast_until=m->until;
    wall_hit=1;
    airborne=lift=0;
    player=(struct body){.x=x*UNIT,.z=z*UNIT,.heading=player.heading};
    drive=(struct drivetrain){.gear=1,.charge=drive.charge,.rank_force=drive.rank_force};
    height=m->h;
}

static ROM_FN void spin_airborne(void) {
    player.heading+=player.yaw_rate/72;
    if (player.heading>Q20(3.14159265)) player.heading-=Q20(6.28318531);
    if (player.heading<Q20(-3.14159265)) player.heading+=Q20(6.28318531);
}

static ROM_FN void falling_car(void) {
    spin_airborne();
    unsigned t=race.ticks-drop.start;
    int x=(player.x+player.vx/(72*16))/UNIT,z=(player.z+player.vz/(72*16))/UNIT;
    int h,piece;
    struct flight *f=flights;
    int type=road_at(level->track,level->x+x,height+50,level->z+z,&h,&piece);
    int kind=drop_kind(type);
    f->up-=2;
    f->y+=f->up;
    height=f->y/10;
    // Keep falling at the last known floor when we reach a vertical
    // wall or the end of the SRF mesh. Never read an uninitialised height.
    if (kind || (unsigned)type<20) {
        player.x+=player.vx/(72*16);
        player.z+=player.vz/(72*16);
        if (!kind && f->up<=0 && f->y<=10*(h+5) && f->y>=10*(h-50)) {
            // A glancing exit can land back on the same road. Only a
            // marked jump may cross to a different checkpoint in flight.
            if (piece!=UINT16_MAX && lap_segment(piece&2047)==race.segment) {
                airborne=lift=0;
                height=h;
                storm.surface=type;
                land_body(0,-f->up);
                cross_piece(piece,level->course->count);
                return;
            }
        }
        if (kind) { drop.floor=h; drop.kind=kind; }
    } else {
        player.vx=player.vz=0;
    }
    if (f->y>10*(drop.floor+5) && t<320) return;
    finish_drop(player.x/UNIT,player.z/UNIT);
}

static ROM_FN int start_drop(const struct body *car) {
    int x=car->x/UNIT,z=car->z/UNIT,h;
    int type=ground_at(level->track,level->x+x,height+50,level->z+z,&h);
    int kind=drop_kind(type);
    if (!kind || h>height+16) return 0;
    struct flight *f=flights;
    if (airborne==1) {
        // Continue a missed ramp at its world height and velocity.
        int down;
        f->y=player_air_y(&down);
        f->up=-down;
    } else if (!hopping()) {
        f->y=10*height;
        f->up=lip_velocity(car->speed);
    }
    flights[0].speed50=flights[0].bounce=0;
    drop.start=race.ticks;
    drop.floor=h;
    drop.kind=kind;
    player=*car;
    airborne=2; lift=0;
    return 1;
}

// fx_sink: leave the camera at the impact during the first 40 steps,
// then ease to the return point without advancing lap state until expiry.
static ROM_FN void drop_return(int left) {
    if (left>=80) return;
    int key=return_key();
    const struct waypoint *to=key<SIDE_FIRST ? level->course->points+key :
                              side_points+key-SIDE_FIRST;
    const struct impact *m=impacts;
    int t=(80-left)*256/79;
    int s=(t*t*(768-2*t)+32768)>>16;
    int shift=m->kind==304 ? 255:0;
    int x=m->x+shift,z=m->z+shift;
    player.x=(x+(((to->x-x)*s)>>8))*UNIT;
    player.z=(z+(((to->z-z)*s)>>8))*UNIT;
    height=m->h+(((to->height-m->h)*t)>>8);
}
#endif

#ifdef CD_AUDIO
// The PC never probes the centre. A crack between two pieces of the mesh
// is not a wall while the four corners are on the road.
static ROM_FN int cross_crack(const struct body *next) {
    const struct chassis *b=chassis;
    for (int k=0;k<4;k++) if ((unsigned)b->material[k]>=30) return 0;
    player=*next;
    if (b->supported==15) height=(b->y8[0]+b->y8[1]+b->y8[2]+b->y8[3]+512)>>10;
    return 1;
}
#endif
static ROM_FN int begin_jump(const struct body *next,int material) {
#ifdef CD_AUDIO
    if (material<0 && cross_crack(next)) return 1;
#endif
    if (FINISHED) return 0;
    if (launch_jump(next,material)) return 1;
#ifdef CD_AUDIO
    if ((material==110 || material==131) && (upper_deck() ||
                          (current_waypoint()->map_z&128)))
        return start_drop(next);
#endif
    return 0;
}

#ifdef CD_AUDIO
static ROM_FN void verge_wreck(void);
// Outside the nominal ramp corridor, a broad landing can still support
// the car. Separate support from checkpoint progress as in PC 424570.
static ROM_FN int wide_support(int x,int z,int h,int piece,int *floor) {
    int a=direction();
    struct chassis probe={0};
    contact_plane(&probe,car_boxes[selected],level->x+x,level->z+z,h,
                  kmh(player.speed),sin_turn(a+256),sin_turn(a),piece,1);
    int mask=probe.supported;
    int sum=0,count=0;
    for (int k=0;k<4;k++) {
        if ((unsigned)probe.material[k]>=20) mask&=~(1<<k);
        if (mask&(1<<k)) { sum+=probe.y8[k]; count++; }
    }
    if (count && floor) *floor=(sum/count+128)>>8;
    return mask;
}

// The last step before an impassable wall can already have reached the
// lip of a ravine. Use that surface, not a floor behind the wall.
static int weather_wall(int id,struct body *b,int angle,int velocity);
static ROM_FN int ramp_edge_impact(int wall) {
    if (wall!=80 && wall!=90 && wall!=91) return 0;
    int x=(player.x-player.vx/1152)/UNIT;
    int z=(player.z-player.vz/1152)/UNIT;
    int floor;
    int type=ground_at(level->track,level->x+x,height+50,level->z+z,&floor);
    if ((type!=110 && type!=131) || floor>height+50) return 0;
    if (floor<height-5) {
        // A vertical face can block the descent while the ravine floor
        // is still far below. Keep the last free position and the arc's
        // vertical speed. Only tyres at deck height can support the car.
        int down,deck;
        int y=player_air_y(&down);
        if (down<=0 || (wide_support(x,z,height,ramp.goal,&deck) &&
                        y<=10*(deck+5))) return 0;
        struct body before=player;
        before.x-=player.vx/1152;
        before.z-=player.vz/1152;
        if (!start_drop(&before)) return 0;
        weather_wall(0,&player,direction(),player.speed);
        height=flights->y/10;
        return 1;
    }
    drop.kind=type;
    drop.floor=floor;
    finish_drop(x,z);
    return 1;
}
#endif
static ROM_FN void missed_jump(void) {
#ifdef CD_AUDIO
    if (start_drop(&player)) return;
    // The airborne path bypasses player_contact. Check the footprint
    // before recovering so an empty SRF gets the normal reset=1 effect.
    if (race.running && !FINISHED) {
        int angle=direction();
        verge_steps=0;
        contact_plane(chassis,car_boxes[selected],level->x+player.x/UNIT,
                      level->z+player.z/UNIT,height,kmh(player.speed),
                      sin_turn(angle+256),sin_turn(angle),race.segment,1);
        check_narrow(chassis);
        if (verge_steps>=6) {
            verge_wreck();
            return;
        }
    }
#endif
    recover();
}

static ROM_FN void advance_jump(unsigned keys) {
#ifdef CD_AUDIO
    if (airborne==2) { falling_car(); return; }
#endif
    const struct waypoint *to = current_waypoint()+1;
    // Keep the gearbox and turbo clock running. No wheel forces or
    // steering torques act on the body while it is off the road.
    if (!drive.half_tick)
        control_tick(&player,keys,&current_car,Q20(4.5),0);
    drive.half_tick ^= 1;
    // Same Q20 velocity to Q16 position conversion as step_fixed at 72 Hz.
#ifdef CD_AUDIO
    spin_airborne();
#endif
    player.x += player.vx/(72*16);
    player.z += player.vz/(72*16);
    int x=player.x/UNIT, z=player.z/UNIT;
    int dot = (x-ramp.x)*ramp.dx + (z-ramp.z)*ramp.dz;
    if (dot <= 0 || dot > ramp.span + ramp.span/4) {
        missed_jump();
        return;
    }
    // The camera follows the chord. The car rises above its shadow on
    // a parabolic arc in screen pixels and meets it on the far deck.
    int t = dot>=ramp.span ? 256 : dot*256/ramp.span;
    int off_x = x-ramp.x-(t*ramp.dx>>8), off_z = z-ramp.z-(t*ramp.dz>>8);
    int wide=off_x*off_x+off_z*off_z>320*320;
#ifndef CD_AUDIO
    if (wide) {
        missed_jump();
        return;
    }
#endif
    height = ramp.height + ((to->height-ramp.height)*t>>8);
    lift = (t*(256-t)*ramp.peak+8192)>>14;
#ifdef CD_AUDIO
    if (race.quarter==3 && race.segment==level->course->count-1) {
        int down;
        air_line(&player,player_air_y(&down)/10,direction());
    }
    // At an oblique approach the projected chord can lag behind the
    // actual landing strip. Look one physics step ahead near touchdown.
    // Check for a wall at the lip throughout the final quarter.
    // Wide exits must check the actual road even before the last quarter.
    if (t<192 && !wide) return;
#else
    if (t<240) return;
#endif
    int ground, piece;
    int surface = road_at(level->track,level->x+x,to->height+50,level->z+z,&ground,&piece);
    int target=(unsigned)surface<30 && (piece&2047)==ramp.goal;
#ifdef CD_AUDIO
    if (t>=192 && !target && ramp_edge_impact(surface)) return;
    // A downhill flight can clear the final branch piece. Require a
    // previous pass over that piece and its exact, marked merge. Credit
    // only the branch here; ordinary driving must confirm the main road.
    int exit=to->map_z&127;
    if (!target && side_id && ramp.lip && t==256 && exit &&
        (unsigned)surface<20 && (piece&2047)==to->map_x+exit) {
        target=1;
        piece=ramp.goal;
    }
    // The centre can pass over the edge while a tyre is still above
    // the same landing strip. Never award progress on the pit itself.
    int edge=0;
    if (wide && t>=240 && ramp.lip && drop_kind(surface) && (piece&2047)==ramp.goal) {
        edge=wide_support(x,z,height,ramp.goal,&ground);
        if (edge) { target=1; surface=ramp.lip-1; }
    }
    // Keep the normal flight clock over the expected road. Never extend
    // the corridor over another deck or transfer to a later checkpoint.
    if (wide && (!target || ground>height+50 || height-ground>100+kmh(player.speed)/2)) {
        missed_jump();
        return;
    }
    if (t<192) return;
#endif
    if (target) {
#ifdef CD_AUDIO
        int down,q;
        struct patch cache={0};
        int y=player_air_y(&down);
        if (!edge && (unsigned)surface<20) ramp.lip=surface+1;
        if (!edge && road_probe(level->track,level->x+x,to->height+50,level->z+z,&q,&cache)==surface)
            ground=(q+128)>>8;
        if (y>10*(ground+5) || down<0) {
            if (t<224) return;
            if ((unsigned)(ground-height+50)>100) return;
            int nx=(player.x+player.vx/(72*16))/UNIT;
            int nz=(player.z+player.vz/(72*16))/UNIT;
            int wall=material_at(level->track,level->x+nx,to->height+50,level->z+nz);
            // Only unconditional walls in PC contact.c:is_wall. Leave
            // water, gaps and open landings on the normal flight path.
            if (wall!=80 && wall!=90 && wall!=91) {
                if (!lift) lift=1;
                return;
            }
        }
        if (wide) {
            int support=edge ? edge:wide_support(x,z,height,piece&2047,0);
            if (!support) {
                missed_jump();
                return;
            }
            // If one front corner is over the gap, leave the checkpoint
            // to normal road motion. Keep the impact and both velocities.
            if (edge || (support&3)!=3) piece=UINT16_MAX;
        }
        storm.surface=surface;
#endif
        height=ground;
#ifdef CD_AUDIO
        land_body(0,down);
#endif
        airborne=lift=0;
        cross_piece(piece,level->course->count);
    }
}
