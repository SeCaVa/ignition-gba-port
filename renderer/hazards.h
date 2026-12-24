#pragma once
extern const uint16_t radii[];
extern const struct zone {
    unsigned offset;
    int16_t x,z;
    uint16_t w,h,actor,type;
} zones[7][16];
extern const uint16_t cells_map[7][4096];
extern const uint32_t solids[];
static inline __attribute__((always_inline)) unsigned mover_mask(int x,int z) {
    unsigned col=(unsigned)(x+16384)>>9,row=(unsigned)(z+16384)>>9;
    if ((col|row)>=64) return 0;
    return cells_map[circuit][row*64+col];
}

static ROM_FN int mover_in_cell(int x,int h,int z,unsigned frame,unsigned bits) {
    // Movers on the same timeline share the wrapped POS frame.
    unsigned last_count=0,index=0;
    for (int i=0;bits;bits>>=1,i++) {
        if (!(bits&1)) continue;
        const struct zone *q=&zones[circuit][i];
        const struct actor *a=actors+q->actor;
        if (a->count!=last_count) {
            last_count=a->count;
            index=motion_frame(frame,last_count);
        }
        const struct keyframe *k=motion+a->key+index;
        // World Y grows down, SRF heights grow up. Reject each obstacle
        // separately so an adjacent truck cannot enable a train below us.
        int dy=level->y-h-k->y;
        if (dy<=-190 || dy>=190) continue;
        int dx=x-k->x,dz=z-k->z;
        if (circuit==4 && q->type==300) {
            if ((unsigned)(dx+29)<59 && (unsigned)(dz+29)<59 && (unsigned)(dy+29)<59)
                return 300;
            continue;
        }
        unsigned u=dx-q->x,v=dz-q->z;
        if (u>=q->w || v>=q->h) continue;
        const uint32_t *shape=solids+q->offset;
        unsigned row=shape[v];
        if (!(row>>31)) {
            if (u-(uint16_t)row < (row>>16)) return q->type;
        } else {
            const uint32_t *runs=shape+(uint16_t)row;
            unsigned n=(row>>16)&32767;
            for (unsigned j=0;j<n;j++) {
                unsigned r=runs[j];
                if (u-(uint16_t)r < (r>>16)) return q->type;
            }
        }
    }
    return 0;
}

static inline __attribute__((always_inline)) int mover_at(int x,int h,int z,unsigned frame) {
    unsigned bits=mover_mask(x,z);
    return bits ? mover_in_cell(x,h,z,frame,bits) : 0;
}

// IGN_WIN 0x424570. The lightning mesh has a 121 x 121 base in XZ.
// The car centre must intersect the bolt at road height while it exists.
static ROM_FN int under_bolt(int x,int h,int z) {
    return !no_weather && (unsigned)(x-storm.bolt_x+61)<122 &&
           (unsigned)(z-storm.bolt_z+63)<122 && (unsigned)(h-storm.bolt_h+50)<=100;
}

#include "flight.h"
#include "crash.h"

static ROM_FN void launch_weather(int id,int kind,int h) {
    struct flight *f=flights+id;
    f->start=race.ticks;
    // The ground follower eases over the mean heights of SRF triangles.
    // Start on the actual triangle so an uphill seam cannot swallow a launch.
    if (!id) {
        int road=h;
        int mat=ground_at(level->track,level->x+player.x/UNIT,h+50,level->z+player.z/UNIT,&road);
        if ((unsigned)mat<30 && road>h) h=road;
    }
    f->speed50=f->bounce=0;
    f->y=h*10;
    f->spin=0;
    f->up=80;
    if (kind==TWISTER) {
        unsigned r=storm.vortex=(storm.vortex^race.ticks)*1664525u+1013904223u;
        // The vortex rolls two independent impulses. Preserve vx and vz.
        f->up=45+((r>>16)*30>>16);
        f->spin=-Q20(2.5)-(int)((r&65535)*24);
    }
    struct impact *state=impacts+id;
    state->until=race.ticks+f->up;
    state->immune=state->until+8;
    if (id) {
        takeoff(id,cars_on_track+id-1,WEATHER_AIR);
    } else {
        if (kind==BOLT) {
            unsigned tail=race.ticks+60;
            if (storm.blast_until<tail) storm.blast_until=tail;
        } else {
            player.yaw_rate+=f->spin;
            wall_hit=1;
        }
        airborne=LOFTED;
        f->mode=lift=0;
    }
}

// One PC half-step at 72 Hz. 0x40e6b0 advances the horizontal body with
// zero tyre forces. 0x423aa0 adds 0.2 to downward speed before moving.
// Keep the camera and shadow on the road under the body.
static ROM_FN void weather_flight(unsigned keys) {
    struct flight *f=flights;
    unsigned t=race.ticks-f->start;
    int roll=impacts[0].kind==BOLT && t<80 ? (t+1)*Q20(.078):0;
    const struct controls free_body={.airborne=1,.roll=roll};
    if (!drive.half_tick)
        control_tick(&player,keys,&current_car,Q20(4.5),0);
    drive.half_tick^=1;
    struct body next=player;
    step_fixed(&next,&free_body);
    if (next.heading>Q20(3.14159265)) next.heading-=Q20(6.28318531);
    if (next.heading< -Q20(3.14159265)) next.heading+=Q20(6.28318531);
    int angle=(int)(((int64_t)next.heading*683565276+(1LL<<41))>>42);
    int bounced=weather_wall(0,&next,angle,next.speed);
    int h=height,seg=-1;
    int mat=road_at(level->track,level->x+next.x/UNIT,height+50,
                    level->z+next.z/UNIT,&h,&seg);
    int pit=upper_deck() || (current_waypoint()->map_z&128) ? drop_kind(mat):0;
    if (!pit && (unsigned)mat>=80) {
        // Do not fly straight through vertical walls or out of the SRF map.
        next.x=player.x; next.z=player.z;
        if (!bounced) next.vx=next.vz=0;
        h=height;
    } else if (!pit) {
        if ((unsigned)mat<30) {
            if (race.quarter==3) air_line(&next,f->y/10,angle);
            cross_piece(seg,level->course->count);
        }
        height=h;
        storm.surface=mat;
    }
    player=next;
    f->up-=2;
    f->y+=f->up;
    if (!pit && f->up>0 && f->y<h*10) f->y=h*10;
    if (f->y<h*10 || t>=200) {
        if (pit) {
            drop.floor=h; drop.kind=pit;
            finish_drop(player.x/UNIT,player.z/UNIT);
            return;
        }
        land_body(0,-f->up);
        airborne=lift=0;
        finish_weather(0);
        return;
    }
    int above=f->y-height*10;
    lift=above>0 ? above*19/distance:0;
    if (lift>66) lift=66;
}

// PC srf_lookup keeps the last face when a corner has no mesh below it, and
// contact.c extends that plane. Q8 height at corner k of the player.
static ROM_FN int lost_corner(int k) {
    const struct chassis *b=chassis;
    const struct ground *map=level->track;
    const struct span *base=(const void *)((const uint8_t *)map+map->records_offset),*s=0;
    for (int j=k+3;!s && j>k;j--) s=b->cache[j&3].face;
    if (!s) return height*256;
    unsigned index=s-base;
    if (index>=map->cells[101*101]) return s->height*256;
    const struct plane *p=(const struct plane *)base-1-index;
    const int8_t *box=car_boxes[selected];
    int angle=direction(),c=sin_turn(angle+256)>>8,sn=sin_turn(angle)>>8;
    int scale=1024+(kmh(player.speed)*1024+110)/220;
    int a=box[k>>1],d=box[k==0 || k==3 ? 2:3];
    int u=level->x+player.x/UNIT+(((a*c-d*sn)*scale)>>(22+b->narrow));
    int v=level->z+player.z/UNIT+(((a*sn+d*c)*scale)>>(22+b->narrow));
    return p->origin*256+((p->gx*(u-s->x)+p->gz*(v-s->z)+8)>>4);
}

// PC race_car_fall, 0x423aa0. On any road the body falls by itself and only
// takes the slope from the ground on contact. 25 units clear of it the car is
// in the air, without steering or grip, until it lands. Heights in tenths.
static ROM_FN void crest(struct controls *input) {
    struct chassis *b=chassis;
    struct flight *f=flights;
    int run=race.ticks-b->ride<2 ? b->ride_run:0,sum=0;
    int climb=run && b->narrow==b->ride_narrow ? kmh(magnitude(player.speed))*22+1024:1<<30;
    // 424570 puts a corner over a wall at the last mean and vertical speed.
    for (int k=0;k<4;k++) {
        int y=b->y8[k];
        int last=b->ride_sum>>2;
        // All four over walls: hold the last ground and learn it again after.
        if (run && !b->supported) y=last;
        else if (run && !(b->supported>>k&1)) {
            if (b->material[k]<0) y=lost_corner(k);
            if (b->material[k]>=0 || (unsigned)(y-last+25600)>51200) y=last+f->up*128/5;
        }
        // A seam in the mesh can lift one corner for a single step.
        int seen=y;
        if (b->supported>>k&1 && y-b->ride_y[k]>climb) y=b->ride_y[k];
        b->ride_y[k]=seen;
        sum+=y;
    }
    int floor=(sum*10+512)>>10;
    // The PC drops the slope whenever the probes change width.
    int slope=b->narrow==b->ride_narrow ? wheel_impulse(magnitude(player.speed),sum-b->ride_sum):0;
    b->ride=race.ticks;
    b->ride_sum=sum;
    b->ride_narrow=b->narrow;
    b->ride_run=!b->supported ? 0:run<2 ? run+1:2;
    input->airborne=airborne;
    if (airborne) {
        // The PC keeps the terrain angles and slowly drops the nose.
        input->pitch=b->pitch=b->ride_pitch;
        input->roll=b->roll=b->ride_roll+(b->ride_roll<Q20(.785) ? Q20(.01):0);
    }
    b->ride_pitch=b->pitch;
    b->ride_roll=b->roll;
    f->up-=2;
    f->y+=f->up;
    if (airborne) {
        lift=bounded((f->y-floor)*19/distance,66);
        if (f->y>=floor) return;
        slope=f->up<-80 ? -f->up/5:f->up/2;
        if (slope>150) slope=150;
        airborne=lift=0;
        land_body(0,-f->up);
        f->speed50=0;
    } else if (run==2 && f->y>=floor) {
        // Marked ramps keep their own arc.
        if (f->y>floor+250 && player.speed>Q20(50.0/3.6) && race.running && !FINISHED &&
            !(current_waypoint()->map_z&128)) {
            airborne=LOFTED;
            f->mode=HOP;
        } else if (f->y>floor+250) {
            // Still driving. Do not store height for a later take-off.
            f->y=floor+250;
            if (f->up>0) f->up=0;
        }
        return;
    }
    f->y=floor;
    f->up=run ? slope:0;
}

// Marked jumps, falls and storms. A hop goes on along the ordinary road code.
static ROM_FN int fly(unsigned keys) {
    if (!airborne || hopping()) return 0;
    if (airborne==LOFTED) weather_flight(keys);
    else advance_jump(keys);
    return 1;
}

extern const struct smoke_source { uint16_t start,count,kind,id; } smoke_plc[7][32];
extern const struct vertex smoke_path[];
// PC fx.c, type 305: 40 idle steps of 36 Hz and 15 of steam, eight steps
// apart. contact.c launches a car on the ground within 80 units, like
// lightning, while the jet is on.
static ROM_FN int geyser_at(int x,int h,int z) {
    const struct smoke_source *s=smoke_plc[circuit];
    for (;s->kind==10;s++) {
        if (((race.ticks>>1)+s->id)%55-40u>=14) continue;
        const struct vertex *p=smoke_path+s->start;
        if ((unsigned)(x-p->x+79)<159 && (unsigned)(z-p->z+79)<159 &&
            (unsigned)(h-level->y+p->y+189)<379) return BOLT;
    }
    return 0;
}

static inline __attribute__((always_inline)) int hit_mover(int id,int x,int h,int z) {
    struct impact *state=impacts+id;
    if (race.ticks<state->immune) return 0;
    int kind=storm.flash && under_bolt(x,h,z) ? BOLT :
        no_obstacles ? 0:circuit==4 && geyser_at(x,h,z) ? BOLT:mover_at(x,h,z,race.ticks>>1);
    // PC contact.c only lets the bolt and the vortex take a car on the ground.
    if (!kind || (!id && airborne && (kind==BOLT || kind==TWISTER))) return 0;
    state->hits++;
    if (kind==300 || kind==304) {
        wreck_charge(id);
        unsigned tail=race.ticks+WRECK_TICKS;
        if (tail>storm.blast_until) storm.blast_until=tail;
    }
    state->x=x; state->z=z; state->h=h;
    state->kind=kind;
    if (kind==303) crush_sound(x,z);
    if (kind==BOLT || kind==TWISTER) launch_weather(id,kind,h);
    else {
        state->until=race.ticks+(kind==303 ? 200 : WRECK_TICKS);
        state->immune=state->until+96;
    }
    return kind;
}

// PC 432040. Integrate k=min(10,30-age) from the impact, without
// touching the race phase. X and Z end up displaced by 255 units.
static ROM_FN void tumble_move(int id,int frame) {
    const struct impact *m=impacts+id;
    int tail=frame>21 ? frame-21:0;
    int d=frame*10-tail*(tail+1)/2;
    int h=m->h+(frame<=10 ? 4*frame : 40-10*(frame-10));
    if (id) {
        struct opponent *o=cars_on_track+id-1;
        o->x=m->x+d; o->z=m->z+d; o->h=h;
    } else {
        player.x=(m->x+d)*UNIT; player.z=(m->z+d)*UNIT; height=h;
    }
}

static ROM_FN void hazard_tick(void) {
    if (duel) for (int i=0;i<5;i++) {
        struct opponent *o=cars_on_track+i;
        if (o->finish || o->lift) continue;
        int kind=hit_mover(i+1,o->x,o->h,o->z);
        if (impacts[i+1].kind==304) {
            unsigned t=race.ticks+WRECK_TICKS-impacts[i+1].until;
            if (t<62) tumble_move(i+1,1+(t>>1));
        }
        if (kind && kind!=303 && kind!=BOLT && kind!=TWISTER) o->pace=0;
    }
    if ((airborne && !hopping()) || FINISHED) return;
    int kind=hit_mover(0,player.x/UNIT,airborne ? flights[0].y/10:height,player.z/UNIT);
    // A flattened car keeps its speed on PC. Only the steering changes.
    if (!kind || kind==303 || kind==BOLT || kind==TWISTER) return;
    wall_hit=1;
    // Stop the car while the wreck is hidden. Reinsert at expiry.
    recover();
}

// Same PC reset=1 and effect 3 as zone 300. Record the impact position
// before recover() repositions the hidden body.
static ROM_FN void outside_impact(int id,int x,int z,int h) {
    struct impact *m=impacts+id;
    m->x=x;
    m->z=z;
    m->h=h;
    wreck_charge(id);
    m->kind=300;
    ++m->hits;
    m->until=race.ticks+WRECK_TICKS;
    m->immune=m->until+96;
    if (storm.blast_until<race.ticks+WRECK_TICKS) storm.blast_until=race.ticks+WRECK_TICKS;
}

static ROM_FN void verge_wreck(void) {
    outside_impact(0,player.x/UNIT,player.z/UNIT,height);
    wall_hit=1;
    recover();
}

// Use world positions even for cars that have never been rendered.
static ROM_FN void check_displaced(void) {
    for (int id=1;id<=5;id++) {
        unsigned bit=1u<<id;
        if (!(pushed_cpu&bit)) continue;
        struct opponent *o=cars_on_track+id-1;
        if (o->finish || o->lift || flights[id].mode || !(sliding_cpu&bit) ||
            (race.ticks<=impacts[id].until && (wrecked(id) || return_due(id)))) {
            pushed_cpu&=~bit;
            continue;
        }
        int model=field_models[id];
        const int8_t *box=wall_box[model];
        // Both components share a quadrant and the same two sine entries.
        unsigned angle=o->angle,offset=angle&255;
        int u=sine[offset],v=sine[256-offset];
        int c=angle&256 ? u:v,s=angle&256 ? v:u;
        c=(((angle+256)&512) ? -c:c)>>8;
        s=(angle&512 ? -s:s)>>8;
        int scale=wall_scale(o->pace*13554);
        int m[4],wall=0,deck=0;
        unsigned index=o->phase>>13;
        unsigned plan=forks_cpu[id].road ? plan_node(id,index):air_base[circuit]+index;
        const struct drive_node *node=plan>=air_base[7] ?
            side_line+(plan-air_base[7]):level->line->node+index;
        int dx=o->x-node->x,dz=o->z-node->z;
        // Compare squared distances. Keep three units for rotated corner
        // rounding, including negative offsets on the longer vehicles.
        int gap=wall_margin[plan]-((wall_radius[model]*scale)>>15)-3;
        if (gap>0 && dx*dx+dz*dz<gap*gap) {
            // No possible wall intersection, even for the widest model.
            // One supported tyre suffices to rule out an off-road reset.
            for (int k=0;k<4;k++) {
                int i=k==0 ? 2:k==1 ? 0:k==2 ? 1:3;
                struct wheel q=wall_corner(box,i,level->x+o->x,o->h+50,level->z+o->z,c,s,scale);
                m[k]=material_at(level->track,q.x,q.y,q.z);
                if ((unsigned)m[k]<=40) { outside_cpu[id]=0; break; }
                if (k==3) outside_cpu[id]=outside_steps(m,outside_cpu[id]);
            }
        } else {
            struct wheel w[4];
            for (int k=0;k<4;k++) {
                int i=k==0 ? 2:k==1 ? 0:k==2 ? 1:3;
                w[i]=wall_corner(box,i,level->x+o->x,o->h+50,level->z+o->z,c,s,scale);
                int x=w[i].x,z=w[i].z;
                int h=o->h;
                int t=m[k]=ground_at(level->track,x,o->h+50,z,&h);
                if ((unsigned)(t-10)<10) deck=1;
                // PC contact.c is_wall. A low rail stops being a wall once
                // the car is 20 units or more above it.
                if (t==80 || t==90 || t==91 ||
                    ((t==81 || t==92 || t==93) && h>o->h-20)) wall|=1;
                if (t==110 || t==120 || t==121 || t==130 || t==131 ||
                    t==140 || t==141 || (t==111 && h>o->h-20)) wall|=2;
                if (k==3) outside_cpu[id]=outside_steps(m,outside_cpu[id]);
            }
            rival_deck=deck;
            if ((wall&(deck ? 1:3)) && outside_cpu[id]<6) rival_wall(id,o,w);
            rival_deck=0;
        }
        if (outside_cpu[id]<6 && !lost_cpu(id,o)) continue;
        outside_impact(id,o->x,o->z,o->h);
        o->pace=0;
        end_skid(id);
        pushed_cpu&=~bit;
    }
}

static ROM_FN int hazard_input(unsigned *keys) {
    if (airborne) {
        verge_steps=0;
        if (!hopping()) nose_drop(chassis,1);
    }
    if (!race.running) return 0;
    if (airborne==RESPAWN || return_due(0)) {
        return_player();
        if (duel && ((!no_obstacles && !(race.ticks&1)) || storm.flash)) hazard_tick();
        return 1;
    }
    if ((!no_obstacles && !(race.ticks&1)) || storm.flash) hazard_tick();
    if (airborne==LOFTED && !hopping()) return 0;
    if (!airborne && (flights[0].bounce || flights[0].speed50)) lift=bounce_step(flights);
    int left=(int)impacts[0].until-(int)race.ticks;
    // PC unsquash: vy-=6 for a car on the ground.
    if (!left && impacts[0].kind==303 && !airborne) {
        flights[0].speed50=300;
        storm.spring=1;
    }
    if (left<=0) return 0;
    switch (impacts[0].kind) {
        case 304:
            if (left>WRECK_TICKS-62) { tumble_move(0,1+((WRECK_TICKS-left)>>1)); return 1; }
            // fall through
        case 300: case 110: case 131: drop_return(left); return 1;
        case 303: {
            // PC input.c negates the steering while the car is flat.
            unsigned turn=*keys&48;
            if (turn==16 || turn==32) *keys^=48;
            break;
        }
        case BOLT: case TWISTER: break;
        default: return 1;
    }
    return 0;
}
