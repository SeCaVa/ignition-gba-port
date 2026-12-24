// SPDX-License-Identifier: GPL-3.0-only
// Fixed-point adaptation of the contact impulse in xesf/ignition phys.c.
// Road positions use world units. Tangents are Q14, velocities are Q20.
#pragma once

struct wall_edge {
    int16_t x,z,height,grade,tx,tz,length;
};
// Set in length when a drop (110-131) continues the road past the edge.
// PC 428b90 counts those faces as ground for a car on the upper deck.
enum { DECK_OPEN=0x4000 };
struct wall_grid {
    uint16_t offsets[101*101+1];
    uint16_t refs[];
};
static inline const struct wall_edge *wall_at(const struct wall_grid *map,int i) {
    return (const struct wall_edge *)(map->refs+map->refs[i]);
}
_Static_assert(sizeof(struct wall_edge)==14,"Wall grid packing");

static inline int along(int x,int z,int tx,int tz) {
    return (x*tx+z*tz)>>14;
}

// 40f960. Only perimeter crossings count. A segment endpoint inside the
// body is not itself a contact. Coordinates are relative to the centre, Q8 in and Q4 out.
struct wall_point { int x,z; };
static ROM_FN int wall_crossings(const struct wall_point *corners,int fx,int fz,
        const struct wall_edge *edge,int dx,int dz,struct wall_point *p,int n) {
    int tx=edge->tx,tz=edge->tz;
    int a=corners[2].x,b=corners[2].z;
    int base=((dz*tx-dx*tz)>>6)+((fz*tx-fx*tz)>>18);
    int prev=base+((b*tx-a*tz)>>14);
    for (int k=0;k<4;k++) {
        int i=k^(k>>1);
        int c=corners[i].x,d=corners[i].z;
        int now=base+((d*tx-c*tz)>>14);
        if ((prev<0)!=(now<0)) {
            int f=prev*4096/(prev-now);
            int u=a+(((c-a)*f+2048)>>12);
            int v=b+(((d-b)*f+2048)>>12);
            int start=along(dx,dz,tx,tz);
            int frac=((dx*tx+dz*tz)&16383)>>6;
            int pos=start*256+frac+along(u+((fx+8)>>4),v+((fz+8)>>4),tx,tz);
            if ((unsigned)pos<=(unsigned)(edge->length&~DECK_OPEN)*256) {
                if (n==8) return 9;
                p[n++]=(struct wall_point){(u+8)>>4,(v+8)>>4};
            }
        }
        a=c; b=d; prev=now;
    }
    return n;
}

static ROM_FN unsigned wall_root(unsigned v) {
    unsigned r=0;
    for (unsigned bit=1u<<30;bit;bit>>=2) {
        if (v>=r+bit) { v-=r+bit; r=(r>>1)+bit; }
        else r>>=1;
    }
    return r;
}

static inline int wall_mul(int a,int b) {
    return (int)(((int64_t)a*b)>>20);
}

// 40f6f0. Resolve the incoming normal speed, including rotation.
// Body velocity is Q20 and displacement is Q16 for all six drivers.
static ROM_FN int deck_response(const struct wheel *w,struct body *body,int h,int mass,int deck) {
    int x=body->x/UNIT,z=body->z/UNIT;
    int gx=x+level->x,gz=z+level->z;
    if ((unsigned)gx>=101*512 || (unsigned)gz>=101*512) return 0;
    const struct wall_grid *map=level->walls;
    int cell=(gz>>9)*101+(gx>>9);
    struct wall_point p[8];
    int n=0,straight_x=0,straight_z=0;
    // Bound the actual rotated outline, including synthetic test bodies.
    // Allow four units for the Q14 projections and the rounded endpoints.
    struct wall_point corners[4];
    // Preserve fractional body position when crossing a wall between
    // integer material probes. Opponents already use whole world units.
    int fx=((body->x-x*UNIT)*4096)/UNIT,fz=((body->z-z*UNIT)*4096)/UNIT;
    int radius2=0;
    for (int k=0;k<4;k++) {
        int u=w[k].x-gx,v=w[k].z-gz;
        corners[k]=(struct wall_point){256*u,256*v};
#ifdef CD_AUDIO
        corners[k].x+=w[k].fx; corners[k].z+=w[k].fz;
#endif
        int d=u*u+v*v;
        if (d>radius2) radius2=d;
    }
    radius2+=8*256+16;
    for (int i=map->offsets[cell];i<map->offsets[cell+1];i++) {
        const struct wall_edge *edge=wall_at(map,i);
        if (deck && (edge->length&DECK_OPEN)) continue;
        int length=edge->length&~DECK_OPEN;
        int dx=x-edge->x, dz=z-edge->z;
        int tx=edge->tx, tz=edge->tz;
        int start=along(dx,dz,tx,tz);
        int dist=along(dx,dz,-tz,tx);
        // Match walls.py REACH, including a speed-scaled bus or truck tail.
        if (dist < -256 || dist>256 || start < -256 || start>length+256) continue;
        int excess=start<0 ? start : start>length ? start-length : 0;
        if (dist*dist+excess*excess>radius2) continue;
        int dy=edge->height+((start*edge->grade)>>10)-h;
        if (dy < -125 || dy>125) continue;
        int old=n;
        n=wall_crossings(corners,fx,fz,edge,dx,dz,p,n);
        if (!old && n==2) { straight_x=tx; straight_z=tz; }
        if (n>8) return 0;
    }
    if (n<2) return 0;
    int sx=0,sz=0,tx=0,tz=0,longest=0;
    if (n==2 && (straight_x || straight_z)) {
        // Both crossings belong to a single edge. Reuse its exact Q14
        // direction instead of normalizing a rounded, possibly tiny chord.
        if (p[0].x==p[1].x && p[0].z==p[1].z) return 0;
        sx=p[0].x+p[1].x; sz=p[0].z+p[1].z;
        tx=straight_x; tz=straight_z;
    } else {
        for (int i=0;i<n;i++) {
            sx+=p[i].x; sz+=p[i].z;
            for (int j=i+1;j<n;j++) {
                int u=p[i].x-p[j].x,v=p[i].z-p[j].z;
                int d=u*u+v*v;
                if (d>longest) { longest=d; tx=u; tz=v; }
            }
        }
        if (!longest) return 0;
        // Normalize in Q14. Keep extra precision for short chords.
        unsigned square=longest;
        while (square<(1u<<28)) { square<<=2; tx*=2; tz*=2; }
        int length=wall_root(square);
        tx=tx*16384/length; tz=tz*16384/length;
    }
    if (sz*tx>sx*tz) { tx=-tx; tz=-tz; }
    int nx=-tz,nz=tx;
    int lever=(int)(((int64_t)(sx*tx+sz*tz)*UNIT)/(n*16384));
    int best=(int)(((int64_t)body->vx*tz-(int64_t)body->vz*tx)>>14)
             -wall_mul(body->yaw_rate,lever);
    if (best<=0) return 0;
    // The original uses restitution 0.6*0.3 and limits the angular arm.
    int turn=(int)((int64_t)lever*mass/8000);
    if (turn>Q20(.1)) turn=Q20(.1);
    if (turn<-Q20(.1)) turn=-Q20(.1);
    int impulse=(int)(((int64_t)best*Q20(1.18))/(Q20(1)+wall_mul(turn,lever)));
    body->yaw_rate+=wall_mul(impulse,turn);
    body->vx+=(int)(((int64_t)impulse*nx)>>14);
    body->vz+=(int)(((int64_t)impulse*nz)>>14);
    // Separate by a quarter metre if that position is still on this deck.
    int px=body->x+nx, pz=body->z+nz;
    int floor;
    int mat=ground_at(level->track,level->x+px/UNIT,h+50,level->z+pz/UNIT,&floor);
    if ((unsigned)mat<80 && floor>h-96 && floor<h+96) {
        body->x=px;
        body->z=pz;
    }
    return best;
}
static inline int wall_response(const struct wheel *w,struct body *body,int h,int mass) {
    return deck_response(w,body,h,mass,0);
}

#ifdef CD_AUDIO
// When the centre reaches an SRF wall at low normal speed, the averaged
// chord of a convex corner can already be behind it. Resolve the incoming
// velocity against the local edge, never teleport to another deck.
static ROM_FN int slide_edge(int seam) {
    int x=player.x/UNIT,z=player.z/UNIT;
    int gx=x+level->x,gz=z+level->z;
    if ((unsigned)gx>=101*512 || (unsigned)gz>=101*512) return 0;
    int cell=(gz>>9)*101+(gx>>9);
    const struct wall_grid *map=level->walls;
    int best=0,nx=0,nz=0,matches=0;
    for (int i=map->offsets[cell];i<map->offsets[cell+1];i++) {
        const struct wall_edge *e=wall_at(map,i);
        if ((e->length&DECK_OPEN) && upper_deck()) continue;
        int dx=x-e->x,dz=z-e->z;
        int u=along(dx,dz,e->tx,e->tz);
        int d=along(dx,dz,-e->tz,e->tx);
        if ((unsigned)u>(unsigned)(e->length&~DECK_OPEN) || d < -6 || d>6) continue;
        int dy=e->height+((u*e->grade)>>10)-height;
        if (dy < -96 || dy>96) continue;
        int a=-e->tz,b=e->tx;
        int closing=-(int)(((int64_t)a*player.vx+(int64_t)b*player.vz)>>14);
        if (closing<0) { a=-a; b=-b; closing=-closing; }
        // A missing SRF sample is not a wall. Only follow a narrow seam
        // if two edges agree on the tangent and motion is along it.
        if (seam) {
            int tangent=(int)(((int64_t)a*player.vz-(int64_t)b*player.vx)>>14);
            if ((tangent<0 ? -tangent:tangent)/8<closing) continue;
            if (best) {
                int dot=along(nx,nz,a,b);
                if (dot>-16300 && dot<16300) continue;
            }
            ++matches;
        }
        if (closing>best) { best=closing; nx=a; nz=b; }
    }
    if ((seam && matches<2) || !best || best>Q20(5)) return 0;
    int h,px=player.x+nx,pz=player.z+nz;
    int mid=material_at(level->track,level->x+(player.x+nx/2)/UNIT,
                        height+50,level->z+(player.z+nz/2)/UNIT);
    if ((unsigned)mid>=30 || mid/10!=storm.surface/10) return 0;
    int m=ground_at(level->track,level->x+px/UNIT,height+50,level->z+pz/UNIT,&h);
    if ((unsigned)m>=30 || m/10!=mid/10 || h<height-96 || h>height+96) return 0;
    player.x=px; player.z=pz;
    int impulse=wall_mul(best,Q20(1.18));
    player.vx+=(int)(((int64_t)impulse*nx)>>14);
    player.vz+=(int)(((int64_t)impulse*nz)>>14);
    int angle=direction();
    player.speed=wall_mul(player.vx,sin_turn(angle+256))+wall_mul(player.vz,sin_turn(angle));
    return 1;
}
#endif

#ifdef CD_AUDIO
// Share one voice between walls and cars. Preserve the loudest hit.
static ROM_FN void contact_volume(unsigned volume,unsigned distance) {
    if (volume>65536) volume=65536;
    unsigned gain=(volume*768+32768)>>16;
    if (distance) gain=gain*distance_gain(distance)/1500;
    if (!gain) gain=1;
    if (gain>storm.impact_gain) storm.impact_gain=gain;
}
static ROM_FN void wall_volume(int impact,unsigned distance) {
    contact_volume((unsigned)(((int64_t)(impact-Q20(5))*2500)>>20),distance);
}
#endif

static ROM_FN int collide_wall(const struct wheel *w,int blocked) {
    if (!blocked) {
        // Off-road grip alone is not a wall. Do not bounce off the lip
        // of a jump while the front wheels are over the gap.
        if (current_waypoint()->map_z&128) return 0;
        int i=0;
        for (;i<4;i++) {
            int m=material_at(level->track,w[i].x,w[i].y,w[i].z);
            if (m<80) continue;
#ifdef CD_AUDIO
            if ((m==110 || m==131) && upper_deck()) continue;
#endif
            break;
        }
        if (i==4) return 0;
    }
#ifdef CD_AUDIO
    int impact=deck_response(w,&player,height,current_car.mass,upper_deck());
#else
    int impact=wall_response(w,&player,height,current_car.mass);
#endif
    if (!impact) {
#ifdef CD_AUDIO
        if (blocked<0) return slide_edge(1);
#endif
        return 0;
    }
    if (impact>Q20(5)) {
        wall_hit=1;
#ifdef CD_AUDIO
        wall_volume(impact,0);
#endif
    }
    // Update the signed speed seen by controls, the camera and the dial.
    int angle=direction();
    player.speed=(int)(((int64_t)player.vx*sin_turn(angle+256)
                        +(int64_t)player.vz*sin_turn(angle))>>20);
    return 1;
}

#if defined(CD_AUDIO) && defined(SIX_CARS)
// The AI integrates velocity in the road frame. A skidding car's
// chassis can point elsewhere, so rotate only the outline by its yaw.
static int rival_deck;
static ROM_FN int rival_wall(int id,struct opponent *o,const struct wheel *w) {
    struct yaw_state *y=yaw_cpu+id;
    int a=(o->angle-(y->angle>>8))&1023;
    int c=sin_turn(a+256),s=sin_turn(a);
    // 72 Hz, UNIT Q16 metres per world unit, Q8 pace and Q12 slide.
    int u=o->pace*13554,v=y->velocity*847;
    struct body body={.x=o->x*UNIT,.z=o->z*UNIT,
        .vx=wall_mul(c,u)-wall_mul(s,v),.vz=wall_mul(s,u)+wall_mul(c,v),
        .yaw_rate=y->rate*1810};
    int impact=deck_response(w,&body,o->h,models[grid_model(id)].mass,rival_deck);
    if (!impact) return 0;
    int pace=(wall_mul(c,body.vx)+wall_mul(s,body.vz))/13554;
    int side=(wall_mul(c,body.vz)-wall_mul(s,body.vx))/847;
    int rate=body.yaw_rate/1810;
    o->pace=pace<0 ? 0:pace>MAX_PACE ? MAX_PACE:pace;
    y->velocity=bounded(side,49152);
    y->rate=bounded(rate,4608);
    if (y->rate) turning_cpu|=1u<<id;
    int dx=body.x-o->x*UNIT,dz=body.z-o->z*UNIT;
    separation[id]+=(wall_mul(c,dx)+wall_mul(s,dz))*256/UNIT;
    o->offset+=((wall_mul(c,dz)-wall_mul(s,dx))/UNIT);
    if (impact>Q20(5) && (unsigned)(o->x-player.x/UNIT+600)<1200 &&
        (unsigned)(o->z-player.z/UNIT+600)<1200) {
        int x=o->x-player.x/UNIT,z=o->z-player.z/UNIT;
        storm.crunch=1;
        wall_volume(impact,x*x+z*z);
    }
    return impact;
}
#endif
