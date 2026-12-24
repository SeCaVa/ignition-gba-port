#pragma once

// Keep the traffic and pace decisions in 16-bit Thumb on the cartridge
// bus. The steering integrator in IWRAM still runs in ARM state.
#if defined(__arm__) && defined(CD_AUDIO)
#define DECISION_FN ROM_FN __attribute__((target("thumb")))
#else
#define DECISION_FN ROM_FN
#endif

// Nodes are spaced 32 world units apart. The car advances at 72 Hz using
// 8 fractional bits of distance and can change lanes within the road.
struct drive_node {
    int16_t x,h,z;
    uint16_t heading:10,surface:6;
#ifdef CD_AUDIO
    uint8_t piece;
    int8_t aim;
    uint8_t pace_code;
#else
    uint16_t piece;
    uint8_t kmh;
#endif
    int8_t left,right;
    uint8_t lift;
};
struct driving_line {
    unsigned count, approach;
    struct drive_node node[];
};
_Static_assert(sizeof(struct drive_node)==14,"Driving line packing");

#ifndef CD_AUDIO
static unsigned duel;
#endif
#ifdef SIX_CARS
static int active_driver FAST;
#ifdef CD_AUDIO
extern const uint8_t driver_order[4][11][6];
extern const uint16_t driver_pace[4][11][256];
static int free_class,field_class;
static uint8_t field_models[6];
static unsigned steer_gain[6];
static uint16_t accel_knee,avoid_range,avoid_gain;
static const uint16_t *field_pace[6];
extern const uint8_t ai_plan[7][256];
extern const uint8_t cpu_limits[256];
// lit is the tick of the last ignition. The extra speed outlives the
// flames, so the pace table is indexed by its age and not by end.
static struct cpu_boost {
    unsigned end,ready,lit;
    int peak,period;
} boosts[6];
enum { BOOST_TAIL=160, MAX_PACE=6000 };
static unsigned last_boost_end;
// Angle relative to the sampled road and angular velocity, both in
// 1/262144 revolutions, with one integration step per 1/72 second.
extern const uint8_t driver_grip[4][11];
// Lateral acceleration in Q20 track units per tick squared at unit friction.
// 9.81 * 1.3 * 21.76 * 2^20 / 72^2, scaled by driver grip in percent.
static inline int lateral_grip(int tier,int car) {
    return (driver_grip[tier][car]*56131+50)/100;
}
static struct yaw_state { int angle,rate,grip,turn,side,velocity,frac,steer,remainder; } yaw_cpu[6];
static int separation[6];
static unsigned turning_cpu FAST;
static uint8_t cpu_braking[6] FAST;
static uint8_t coast_drag[6] FAST;
static unsigned coast_tick[6];
static unsigned sliding_cpu FAST;
// Collision impulses can carry a driver beyond the AI's planned lanes.
// Only displaced cars need a four-corner ground test at 72 Hz.
static unsigned pushed_cpu;
static uint8_t outside_cpu[6];

// 40ec20. kick already incorporates mass split, inertia and restitution.
// span = twice the signed lever, 579.46 angle units per radian/s.
static ROM_FN void impact_yaw(int id,int span,int kick) {
    if (!span || kick<=0 || flights[id].mode) return;
    int m=models[field_models[id]].mass;
    // Signed double lever in track units. Convert impulse to turn ticks:
    // 2^30 * 262144 / (72 * 2pi * 256 * 4000 * 2 * 21.76).
    int64_t torque=(int64_t)kick*m*span*13962;
    int delta=(int)((torque+(1<<29)-(torque<0))>>30);
    if (delta>-32 && delta<32) return;
    int rate=yaw_cpu[id].rate+delta;
    yaw_cpu[id].rate=rate>4608 ? 4608 : rate< -4608 ? -4608 : rate;
    turning_cpu|=1u<<id;
}
// share: passes out of 256 that take the side road, for each class.
struct fork_info { uint16_t first,last,base,ratio,trigger; uint8_t share[4]; };
extern const struct fork_info cpu_forks[7][3];
extern const struct drive_node side_line[];
static struct fork_state {
    unsigned next;
    const struct fork_info *road;
} forks_cpu[6] FAST;
// Where the PC drivers lose the car. See crash.h.
enum { OFF_WALL=1, OFF_EDGE, OFF_BACK, ANY_ROAD=4 };
struct crash_site { uint16_t node; uint8_t road:4,kind:4; int8_t side; uint8_t rate[4]; };
static struct slip { uint8_t kind,wide,hit,lost; int8_t side; } slips[6];
static ROM_FN void plan_crash(int id,unsigned index,int lap);

// PC 4134e0. Use a repeatable 15-bit draw per decision, car and lap.
// Adjacent forks without a new marker share the same draw.
static ROM_FN void choose_road(int id,unsigned index,int lap) {
    struct fork_state *state=forks_cpu+id;
    state->road=0;
    state->next=~0u;
    for (int j=0;j<3;j++) {
        const struct fork_info *p=&cpu_forks[circuit][j];
        if (!p->last || index>=p->last) continue;
        if (index<p->first) { state->next=p->first; break; }
        unsigned seed=1+id+7*field_models[id]+83*(lap+1)+619*p->trigger+1777*circuit;
        seed=214013u*seed+2531011u;
        seed=214013u*seed+2531011u;
        if (((seed>>23)&255)>=256u-p->share[field_class]) state->road=p;
        state->next=p->last;
        break;
    }
    plan_crash(id,index,lap);
}

static inline const struct drive_node *road_node(int id,unsigned i) {
    const struct fork_info *p=forks_cpu[id].road;
    if (p && i>=p->first && i<p->last) return side_line+p->base+(i-p->first);
    return level->line->node+i;
}

#include "air_throttle.h"
static DECISION_FN unsigned plan_node(int id,unsigned index) {
    const struct fork_info *p=forks_cpu[id].road;
    if (p && index>=p->first && index<p->last)
        return air_base[7]+p->base+(index-p->first);
    return air_base[circuit]+index;
}

// The lane is stored every second node, for the first two classes and
// for the last two together.
static DECISION_FN int lane_at(int id,unsigned index) {
    return pc_lane[field_class<2 ? field_class:2][plan_node(id,index)>>1];
}

static inline unsigned road_step(int id,int pace) {
    const struct fork_info *p=forks_cpu[id].road;
    return p ? (pace*p->ratio+2048)>>12 : pace;
}

static inline int grid_model(int id) {
    return id ? field_models[id] : selected;
}

// The original uses a separate grip and a torque offset per driver.
// Project them onto the port's sampled driving line once at race start.
static ROM_FN void select_field(void) {
    last_boost_end=0;
    turning_cpu=0;
    __builtin_memset(cpu_braking,0,sizeof(cpu_braking));
    __builtin_memset(coast_drag,0,sizeof(coast_drag));
    sliding_cpu=pushed_cpu=0;
    __builtin_memset(outside_cpu,0,sizeof(outside_cpu));
    // PC launches: about 2.5 km/h per tick up to 100, 120 and 133 km/h.
    static const uint16_t knee[4] __attribute__((section(".tracks")))={2149,2579,2858,2858};
    accel_knee=knee[field_class];
    static const uint16_t look[4] __attribute__((section(".tracks")))={320,472,624,776};
    avoid_range=look[field_class];
    avoid_gain=200*1024/avoid_range;
    for (int id=0;id<6;id++) {
        int model=driver_order[field_class][selected][id];
        field_models[id]=model;
        // PC 4134e0. The fourth class uses the mirrored course.
        static const uint8_t gain[4]={100,90,80,75};
        steer_gain[id]=gain[field_class]*(model==5 || model==8 ? 12:10);
        choose_road(id,0,0);
        field_pace[id]=driver_pace[field_class][model];
        const struct model *m=models+model;
        // AI traction is 1.3 for every car. Surface is applied at contact.
        // 579.46*9.81*1.3/(8000*24) in Q12; lateral acceleration in
        // Q12 world units/tick^2 = 9.81*1.3*4096/(72^2*UNIT/65536).
        separation[id]=0;
        yaw_cpu[id]=(struct yaw_state){.turn=m->mass*158,
            .side=lateral_grip(field_class,model)};
        // PC 443130 gives every computer driver the same force (145). The
        // measured gain of each model is stored in Q8 around the mean.
        // The control clock is 36 Hz, the driving line runs twice as fast.
        boosts[id]=(struct cpu_boost){.peak=boost_car[model],.lit=-BOOST_TAIL,
            .period=2*((9999+m->refill)/m->refill)};
    }
    // choose_road may have drawn one for a site on the finish line.
    __builtin_memset(slips,0,sizeof(slips));
}
#else
static inline int grid_model(int id) {
    return id ? (selected+2*id-1)%11 : selected;
}
#endif
#endif
static struct opponent {
    int x,z,h,angle,offset,lift,pace,side,place;
    int completed,piece;
    unsigned phase,finish;
    int screen_x,screen_y,scale,frame;
    unsigned cooldown,contacts;
    int lane;   // Desired offset from the line: overtaking another rival.
} rival FAST;  // Scratch for all five drivers, updated on every 72 Hz step.

#ifdef CD_AUDIO
static unsigned nose_over;
// Two axles, each with a left and right tyre. The packed SRF probes
// are 48 units apart and the line nodes are spaced by 32 units.
static ROM_FN int tyre_sum(unsigned bits,int x) {
    static const uint16_t friction[4]={4608,4096,3584,10};
    int l=x< -4 ? 0:x>44 ? 4:2;
    int r=x< -44 ? 0:x>4 ? 4:2;
    return friction[(bits>>l)&3]+friction[(bits>>r)&3];
}
static ROM_FN int beyond_lane(int id,int offset) {
    unsigned i=rival.phase>>13;
    const struct drive_node *a=road_node(id,i);
    const struct drive_node *b=i+1<level->line->count ? a+1:level->line->node;
    int f=rival.phase&8191;
    int x=a->x+(((b->x-a->x)*f)>>13)-(((sin_turn(rival.angle)>>6)*offset)>>14);
    int z=a->z+(((b->z-a->z)*f)>>13)+(((sin_turn(rival.angle+256)>>6)*offset)>>14);
    int h=rival.h;
    int m=ground_at(level->track,level->x+x,h+50,level->z+z,&h);
    return (unsigned)m<80 && (unsigned)(h-rival.h+96)<=192;
}
static DECISION_FN int lateral_step(int id,int target,int lo,int hi,unsigned front,unsigned rear) {
    struct yaw_state *y=yaw_cpu+id;
    int x=rival.offset;
    if (flights[id].mode && (flights[id].mode!=REJOIN ||
        !((turning_cpu|sliding_cpu)&(1u<<id)))) return x;
    int surface;
    if (front==rear && (front==0 || front==21 || front==42 || front==63))
        surface=front==63 ? 10:4608-((front&3)<<9);
    else surface=(tyre_sum(front,x)+tyre_sum(rear,x))>>2;
    // Carry sub-Q12 friction between ticks, especially on ice (0.01).
    int force=y->side*surface+y->remainder;
    if (surface==10) force+=(y->side*246)>>10;
    int limit=(force+(1<<17))>>18;
    int desired=(target-x)*1024;
    if (desired>12288) desired=12288;
    if (desired< -12288) desired=-12288;
    if (turning_cpu&(1u<<id)) {
        int grip=(y->turn*surface+(1<<21))>>22;
        y->grip=grip ? grip:1;
        // Forward motion projected on the road normal, Q8 -> Q12.
        if (y->angle && rival.pace)
            desired=((sin_turn(y->angle>>8)>>8)*rival.pace)>>8;
    }
    int diff=desired-y->velocity;
    y->remainder=(diff>limit || diff< -limit) ? force-limit*(1<<18):0;
    y->velocity+=diff>limit ? limit:diff< -limit ? -limit:diff;
    int pos=y->frac+y->velocity;
    int step=(pos+2048-(pos<0))>>12;
    x+=step;
    y->frac=pos-step*4096;
    if (pushed_cpu&(1u<<id)) {
        if (x<lo || x>hi) {
            if (beyond_lane(id,x)) return x;
            // Stop the outward impulse at a wall. Try the old lateral
            // position on the new section before retreating towards the lane.
            int edge=x<lo ? lo:hi;
            int pos=rival.offset;
            y->velocity=y->remainder=y->frac=0;
            while (x<lo ? pos<edge : pos>edge) {
                if (beyond_lane(id,pos)) return pos;
                pos+=x<lo ? 12:-12;
            }
            pushed_cpu&=~(1u<<id);
        } else if (y->velocity>=-12288 && y->velocity<=12288) {
            pushed_cpu&=~(1u<<id);
        }
    }
    if (x<lo || x>hi || !y->velocity) {
        if (x<lo || x>hi) y->frac=0;
        y->velocity=y->remainder=0;
        sliding_cpu&=~(1u<<id);
        return x<lo ? lo:x>hi ? hi:x;
    }
    sliding_cpu|=1u<<id;
    return x;
}
#endif

static ROM_FN void start_rival(void) {
    rival = (struct opponent){.place=1,.completed=-1,.side=1,.offset=80};
    const struct driving_line *line=level->line;
    rival.phase=(line->count<<13)-line->approach;
    rival.piece=level->course->count-1;
    rival.angle=direction();
    rival.x=level->grid_x-((80*sin_turn(rival.angle))>>20);
    rival.z=level->grid_z+((80*sin_turn(rival.angle+256))>>20);
    rival.h=height;
}

static inline int line_mix(int a,int b,int f) {
    return a+(((b-a)*f)>>13);
}

#ifdef CD_AUDIO
// 40fee0 / 40f050. Use the mesh extrema from wall_box. Divide the
// separation by 1.1 instead of rounding the four scaled edges.
// Project both asymmetric rectangles on their four face normals in Q14.
extern const int8_t car_boxes[11][4];
struct bump { int x,z,arm_a,arm_b,sumx,sumz,count,angle; };
static inline int magnitude10(int x) { return x<0 ? -x:x; }
// PC collide_pair / unsquash. On the ground vertical speeds tie, so
// the second car in the PC's ascending pair loop takes the deformation.
// The initial impact still resolves. Skip later pairs until it recovers.
static ROM_FN int crush_contact(int a,int b,int x,int z) {
    int near=(unsigned)(x+29)<59 && (unsigned)(z+29)<59;
    for (int n=0;n<2;n++) {
        struct impact *m=impacts+(n ? b:a);
        if (m->kind!=303 || m->until<=race.ticks) continue;
        if (near && m->until-race.ticks<=2) m->until=race.ticks+3;
        return 0;
    }
    if ((unsigned)(x+24)<49 && (unsigned)(z+24)<49) {
        flatten_car(a>b ? a:b);
    }
    return 1;
}
static inline __attribute__((always_inline)) int body_contact(int a,int b,int x,int z) {
    if (((unsigned)(x+24)>=49 || (unsigned)(z+24)>=49) &&
        impacts[a].kind!=303 && impacts[b].kind!=303) return 1;
    return crush_contact(a,b,x,z);
}
static unsigned wall_root(unsigned v);
// 40f050. In A's local axes intersect its four sides with the four
// planes of B. Project on the other axis to clip to the finite edge.
static ROM_FN int edge_hit(int x,int z,const int8_t *u,const int8_t *v,
                           int a,int c,int s,int cx,int cz,struct bump *hit) {
    int centre[2]={(cx+1)>>1,(cz+1)>>1};
    int px[8],pz[8],sumx=0,sumz=0,n=0,common=15;
    int x0=v[0]*16384,x1=v[1]*16384,z0=v[2]*16384,z1=v[3]*16384;
    // PC visits xmin, zmax, xmax, zmin. The order breaks equal chords.
    for (int order=0;order<4;order++) {
        int i=(0x9c>>(order*2))&3;
        int fixed=u[i],lo=i<2 ? u[2]:u[0],hi=i<2 ? u[3]:u[1];
        int bx=centre[0]+(i<2 ? c:-s)*fixed;
        int bz=centre[1]+(i<2 ? s:c)*fixed;
        int kx=i<2 ? -s:c,kz=i<2 ? c:s;
        int xl=bx+kx*(kx>0 ? lo:hi),xh=bx+kx*(kx>0 ? hi:lo);
        int zl=bz+kz*(kz>0 ? lo:hi),zh=bz+kz*(kz>0 ? hi:lo);
        if (xh<x0 || xl>x1 || zh<z0 || zl>z1) continue;
        unsigned edges=0;
        if (kx) edges=(xl<=x0) | ((xh>=x1)<<1);
        if (kz) edges|=((zl<=z0)<<2) | ((zh>=z1)<<3);
        while (edges) {
            unsigned bit=(edges&1) ? 1:(edges&8) ? 8:edges&-edges;
            edges-=bit;
            int along;
            if (bit<4) {
                along=((((bit==1 ? x0:x1)-bx)*1024)/kx+2)>>2;
                int q=bz+((kz*along+128)>>8);
                if (q<z0 || q>z1) continue;
            } else {
                along=((((bit==4 ? z0:z1)-bz)*1024)/kz+2)>>2;
                int q=bx+((kx*along+128)>>8);
                if (q<x0 || q>x1) continue;
            }
            if (n==8) return 0;
            sumx+=(px[n]=i<2 ? fixed*256:along);
            sumz+=(pz[n]=i<2 ? along:fixed*256);
            common&=bit;
            n++;
        }
    }
    if (n<2) return 0;
    int dx=0,dz=0;
    unsigned best=0;
    for (int i=0;i<n;i++) for (int j=i+1;j<n;j++) {
        int h=px[i]-px[j],k=pz[i]-pz[j];
        unsigned d=(unsigned)h*h+(unsigned)k*k;
        if (d>best) best=d,dx=h,dz=k;
    }
    if (!best) return 0;
    int nx,nz;
    if (common) {
        nx=common<4 ? c:s;
        nz=common<4 ? -s:c;
    } else if (!dx || !dz) { nx=dx ? 0:16384; nz=dz ? 0:16384; }
    else {
        while (best<(1u<<28)) { best<<=2; dx*=2; dz*=2; }
        int length=wall_root(best);
        nx=(-dz*16384)/length; nz=(dx*16384)/length;
    }
    int side=(int)(((int64_t)sumx*nx+(int64_t)sumz*nz)>>14);
    int ca=(sin_turn(a+256)+32)>>6,sa=(sin_turn(a)+32)>>6;
    hit->x=(nx*ca-nz*sa+(1<<17))>>18;
    hit->z=(nx*sa+nz*ca+(1<<17))>>18;
    if ((side>=-n && side<=n) ? x*hit->x+z*hit->z<0 : side>0) {
        hit->x=-hit->x; hit->z=-hit->z; nx=-nx; nz=-nz;
    }
    // The chord direction is scale invariant. Restore track units for
    // debris and torque only after averaging the intersections.
    sumx=(int)(((int64_t)sumx*72090+32768)>>16);
    sumz=(int)(((int64_t)sumz*72090+32768)>>16);
    hit->sumx=sumx; hit->sumz=sumz; hit->count=n; hit->angle=a;
    int lever=(int)(((int64_t)sumx*nz-(int64_t)sumz*nx+8192)>>14);
    hit->arm_a=(lever+(lever<0 ? -64:64)*n)/(128*n);
    hit->arm_b=((z*hit->x-x*hit->z+256)>>9)-hit->arm_a;
    return 1;
}
static inline int mesh_delta(int q20) {
    return (int)(((int64_t)q20*122016116+(1LL<<31))>>32);
}
static ROM_FN int hulls(int x,int z,int ma,int mb,int a,int b,struct bump *hit) {
    // PC rejects pairs beyond 4+4 metres.
    if ((unsigned)(x+174)>348 || (unsigned)(z+174)>348 || x*x+z*z>30298) return 0;
    // Conservative corner radii of the eleven packed vehicle hulls.
    static const uint8_t radius[11]={46,52,54,49,54,98,58,47,100,49,54};
    int r=radius[ma]+radius[mb];
    if (x*x+z*z>r*r) return 0;
    const int8_t *u=wall_box[ma],*v=wall_box[mb];
    // Project the relative displacement directly into each car's
    // frame. Keep the four interval bounds in Q14 mesh units.
    int c=(sin_turn(a-b+256)+32)>>6,s=(sin_turn(a-b)+32)>>6;
    int ac=magnitude10(c),as=magnitude10(s);
    int w=u[1]-u[0],h=u[3]-u[2],l=v[1]-v[0],k=v[3]-v[2];
    int ux=u[1]+u[0],uz=u[3]+u[2],vx=v[1]+v[0],vz=v[3]+v[2];
    int ca=sin_turn(a+256),sa=sin_turn(a);
    int side=mesh_delta(z*ca-x*sa)+uz*16384+s*vx-c*vz;
    if (magnitude10(side)>=h*16384+k*ac+l*as) return 0;
    int nose=mesh_delta(x*ca+z*sa)+ux*16384-c*vx-s*vz;
    if (magnitude10(nose)>=w*16384+l*ac+k*as) return 0;
    int cb=sin_turn(b+256),sb=sin_turn(b);
    int cx=mesh_delta(x*cb+z*sb),cz=mesh_delta(z*cb-x*sb);
    int dx=cx+c*ux-s*uz-vx*16384;
    int dz=cz+s*ux+c*uz-vz*16384;
    if (magnitude10(dx)>=w*ac+h*as+l*16384 ||
        magnitude10(dz)>=h*ac+w*as+k*16384) return 0;
    if (!hit) return 1;
    return edge_hit(x,z,u,v,a,c,s,cx,cz,hit);
}

// 40ec20. Q8 m/s, restitution 0.6*0.6, inertia 8000.
// Keep the signed double lever in track units until after squaring.
static ROM_FN int body_kick(int dv,int mass,int arm) {
    // 4 * (arm / (2 * 21.76))^2. Round resistance and impulse once each.
    int resistance=16000+(int)(((int64_t)mass*arm*arm*2215+(1<<19))>>20);
    return (dv*21760+(resistance>>1))/resistance;
}
struct motion { int forward,side; };
// Q42 track units/tick along the outward normal. Combine both cars
// before rounding so that opposite translations and spins cancel.
static ROM_FN int64_t contact_speed(int id,const struct opponent *o,int angle,
                                   int nx,int nz,int arm,struct motion *m) {
    int c=sin_turn(angle+256),s=sin_turn(angle);
    int f=c*nx+s*nz,l=c*nz-s*nx;
    m->forward=(f+(1<<19)-(f<0))>>20;
    m->side=(l+(1<<19)-(l<0))>>20;
    int64_t dot=(int64_t)(o->pace*16)*f+(int64_t)yaw_cpu[id].velocity*l;
    // Signed arms are twice the lever, rates are in 1/262144 turns.
    return dot+(int64_t)(yaw_cpu[id].rate*arm)*52707179; // pi * 2^24
}
static ROM_FN int64_t body_motion(const struct body *p,int nx,int nz,int arm) {
    // Q20 m/s and rad/s. One metre is 544/25 track units, normal is Q10.
    // Common factor 2^16/900, approximated to avoid 64-bit division.
    int64_t linear=(int64_t)p->vx*nx+(int64_t)p->vz*nz;
    int64_t v=linear*17+(int64_t)p->yaw_rate*arm*400;
    return (v*1193046+8192-(v<0))>>14;
}
static ROM_FN int closing_speed(int64_t dot) {
    if (dot>=0) return 0;
    // Q8 m/s, rounded once. Preserve separation for sub-Q8 contacts.
    int speed=(int)(((-dot>>12)*54212+((int64_t)1<<35))>>36);
    return speed ? -speed:-1;
}
static ROM_FN void deflect(int id,struct opponent *o,struct motion m,int arm,int dv) {
    int kick=body_kick(dv,models[field_models[id]].mass,arm);
    impact_yaw(id,arm,kick);
    // Q8 m/s to Q8 track units/tick. Same scale as the Q12 lateral kick.
    // Remove first-order length error in the rounded Q10 normal.
    int error=(1<<20)-m.forward*m.forward-m.side*m.side;
    int scale=1238*1024+((error*619+512)>>10);
    int64_t longitudinal=(int64_t)kick*m.forward*scale;
    int pace=o->pace+(int)((longitudinal+((int64_t)1<<31)-(longitudinal<0))>>32);
    o->pace=pace<0 ? 0:pace>MAX_PACE ? MAX_PACE:pace;
    // 40ec20 moves both cars. Project the same quarter metre onto the
    // line in Q8, keeping the displacement separate from engine speed.
    separation[id]=(m.forward*1393+512)>>10;
    if (m.side>1 || m.side< -1) {
        struct yaw_state *y=yaw_cpu+id;
        int64_t lateral=(int64_t)kick*m.side*scale;
        int v=y->velocity+(int)((lateral+(1<<27)-(lateral<0))>>28);
        y->velocity=v>49152 ? 49152:v< -49152 ? -49152:v;
        if (v>12288 || v< -12288) {
            if (!(pushed_cpu&(1u<<id))) outside_cpu[id]=0;
            pushed_cpu|=1u<<id;
        }
        sliding_cpu|=1u<<id;
        // Keep the fractional part of the 5.44-unit separation.
        int pos=y->frac+((m.side*22282+512-(m.side<0))>>10);
        int step=(pos+2048-(pos<0))>>12;
        o->offset+=step;
        y->frac=pos-step*4096;
        o->side=m.side<0 ? -1:1;
    }
    o->cooldown=6;
}

// 4242b0. One burst uses a depth bucket for all six pieces. The mean
// 36 Hz motion is the sum of two 72 Hz displacements, here in Q8.
// Reuse the same contact centroid as the impulse. Only convert to
// world coordinates for impacts strong enough to shed bodywork.
static ROM_FN void debris_origin(const struct bump *hit,int ax,int az) {
    if (!hit) return;
    int c=sin_turn(hit->angle+256),s=sin_turn(hit->angle);
    int sx=(int)(((int64_t)hit->sumx*c-(int64_t)hit->sumz*s)>>20);
    int sz=(int)(((int64_t)hit->sumx*s+(int64_t)hit->sumz*c)>>20);
    int n=hit->count;
    // Round the world contact, so a half-unit impact stays at the
    // same point when the two cars exchange roles.
    // Quantise to 1/64 before resolving ties (mesh to track conversion).
    sx=((sx+2)>>2)+ax*(64*n);
    sz=((sz+2)>>2)+az*(64*n);
    storm.part_x=(sx+(sx<0 ? -32:32)*n)/(64*n);
    storm.part_z=(sz+(sz<0 ? -32:32)*n)/(64*n);
}
static ROM_FN void contact_volume(unsigned volume,unsigned distance);
static ROM_FN void crunch(int id,const struct opponent *a,int j,const struct opponent *b,int h,const struct bump *hit,unsigned impact) {
    int x=((a ? a->x:player.x/UNIT)+b->x)/2;
    int z=((a ? a->z:player.z/UNIT)+b->z)/2;
    if (id && ((unsigned)(x-player.x/UNIT+600)>=1200 ||
               (unsigned)(z-player.z/UNIT+600)>=1200)) return;
    // PC phys_collide gives both cars the same absolute closing speed.
    // The sample uses (impact A + impact B) * 400 even below debris speed.
    unsigned distance=0;
    if (id) {
        int u=a->x-player.x/UNIT,v=a->z-player.z/UNIT;
        distance=u*u+v*v;
    }
    contact_volume(impact*800>>8,distance);
    storm.crunch=1;
    if (impact<=15*256 || (id && storm.parts_until>race.ticks+24)) return;
    storm.parts_until=race.ticks+30;
    storm.part_x=x; storm.part_z=z; storm.part_h=h;
    debris_origin(hit,a ? a->x:player.x/UNIT,a ? a->z:player.z/UNIT);
    int dx=0,dz=0;
    for (int n=0;n<2;n++) {
        const struct opponent *o=n ? b:a;
        int k=n ? j:id;
        if (!o || (flying_cpu&(1u<<k))) {
            const struct body *p=o ? &flights[k].body:&player;
            dx+=p->vx/(UNIT*72/16);
            dz+=p->vz/(UNIT*72/16);
        } else {
            dx+=(o->pace*(sin_turn(o->angle+256)>>10))>>10;
            dz+=(o->pace*(sin_turn(o->angle)>>10))>>10;
        }
    }
    storm.part_dx=dx; storm.part_dz=dz;
}
#endif

static ROM_FN void car_contact(int c,int s,int lo,int hi) {
    if (airborne || rival.lift || rival.h-height>55 || height-rival.h>55) return;
    int x=player.x/UNIT-rival.x, z=player.z/UNIT-rival.z;
#ifdef CD_AUDIO
    int id=active_driver,model=field_models[id];
    if (flights[id].mode==REJOIN) return;
    struct bump b;
    if (!hulls(x,z,selected,model,direction(),rival.angle+(yaw_cpu[id].angle>>8),&b)) return;
    if (!body_contact(0,id,x,z)) return;
    struct motion m;
    int closing=closing_speed(contact_speed(id,&rival,rival.angle,-b.x,-b.z,b.arm_b,&m)
                             +body_motion(&player,b.x,b.z,b.arm_a));
    if (closing>=0) return;
    crunch(0,0,id,&rival,(height+rival.h)/2,&b,-closing);
    int mass=models[model].mass;
    int dv=(-closing)*mass/(current_car.mass+mass);
    int kick=body_kick(dv,current_car.mass,b.arm_a);
    player.vx+=kick*b.x*4;
    player.vz+=kick*b.z*4;
    player.yaw_rate+=(int)((int64_t)kick*current_car.mass*(b.arm_a*UNIT/512)/250);
    // 40ec20 separates each body by 0.25 m. The normal is Q10 and
    // positions are Q16 metres (velocities use Q20). Stay on this deck.
    int px=player.x+b.x*16, pz=player.z+b.z*16, floor;
    int mat=ground_at(level->track,level->x+px/UNIT,height+50,level->z+pz/UNIT,&floor);
    if ((unsigned)mat<80 && floor>height-96 && floor<height+96) {
        player.x=px;
        player.z=pz;
    }
    deflect(id,&rival,m,b.arm_b,-closing-dv);
    if (rival.offset<lo) rival.offset=lo;
    if (rival.offset>hi) rival.offset=hi;
#else
    int along=(x*c+z*s)>>14, across=(z*c-x*s)>>14;
    int length=37+(current_car.wheel[0][0]-current_car.wheel[2][0])/2;
    int width=21+(current_car.wheel[1][1]-current_car.wheel[0][1])/2;
    int end=length-(along<0 ? -along : along);
    int side=width-(across<0 ? -across : across);
    if (end<=0 || side<=0) return;
    int lateral=side<end;
    int sign=(lateral ? across : along)<0 ? -1 : 1;
    int nx=(lateral ? -s : c)*sign, nz=(lateral ? c : s)*sign;
    int closing=(int)(-((int64_t)player.vx*nx+(int64_t)player.vz*nz)>>14);
    // Q8 world units/tick to Q20 metres/s.
    const int unit=UNIT*72/16;
    if (!lateral) closing+=sign*rival.pace*unit;
    if (closing<=0) return;
#ifdef SIX_CARS
    int other=models[grid_model(active_driver)].mass;
#else
    int other=models[selected==7 ? 0 : 7].mass;
#endif
    int kick=(int)((int64_t)closing*other/(current_car.mass+other));
    player.vx+=(int)(((int64_t)kick*nx)>>14);
    player.vz+=(int)(((int64_t)kick*nz)>>14);
    if (lateral) {
        int push=sign*(side<8 ? side : 8);
        rival.offset-=push;
        if (rival.offset<lo) rival.offset=lo;
        if (rival.offset>hi) rival.offset=hi;
        rival.side=-sign;
    } else {
        rival.pace-=sign*((closing-kick)/unit);
        if (rival.pace<0) rival.pace=0;
        if (rival.pace>3500) rival.pace=3500;
    }
#endif
    ++rival.contacts;
    rival.cooldown=6;
}

#ifdef CD_AUDIO
// IGN_WIN 4134e0. Test centre distance, then the cone from the front
// axle to the other car's rear axle. 79/256 approximates tan(0.3).
// PC cars.c: look = class*0.19+0.4, and ai.c multiplies it by 800.
// avoid_gain is the Q10 inverse that keeps a push of 200 at contact.
static DECISION_FN int avoid_lane(int along,int other,int lo,int hi,int lane,int leader,int angle,int lateral) {
    int side=other-rival.offset;
    int width=side<0 ? -side:side;
    int range=avoid_range;
    if (along<=0 || along>=range || width>=52 || ((range-along)*avoid_gain>>10)<=width ||
        (unsigned)(lateral+range-1)>=2u*range-1 || along*along+lateral*lateral>=range*range) return lane;
    int front=models[field_models[active_driver]].wheel[0][0];
    int rear=-models[leader].wheel[2][0];
    int delta=(angle-rival.angle)&1023;
    int forward=along-front-rear,across=lateral;
    if (delta) {
        forward=along-front-((rear*(sin_turn(delta+256)>>6)+8192)>>14);
        across-=((rear*(sin_turn(delta)>>6)+8192)>>14);
    }
    if (forward<=0 || magnitude10(across)*256>=forward*79) return lane;
    int sign=across>0 ? -1 : across<0 ? 1 : rival.side;
    if (other+60>hi) sign=-1;
    if (other-60<lo) sign=1;
    if (other+sign*60<lo || other+sign*60>hi) return lane;
    // 4134e0: normalize (pi/2 - 3*abs(angle)) to Q10, retaining the
    // port's 60-unit passing clearance at 280 units straight ahead.
    // atan(r) = r - r^3/3 within the 0.3 rad cone. For close cars
    // with oblique headings use the actual centre distance as well.
    int steer=(range-along)*avoid_gain>>10;
    if (across || lateral) {
        int r=(magnitude10(across)<<10)/forward;
        int rad=r-((r*r*r)>>20)/3;
        int weight=1024-((1956*rad+512)>>10);
        unsigned d2=along*along+lateral*lateral;
        int dist=along;
        for (int step=512;step;step>>=1) {
            unsigned next=dist+step;
            if (next*next<=d2) dist=next;
        }
        steer=((range-dist)*avoid_gain>>10)*weight>>10;
        if (steer<=width) return lane;
    }
    if (steer>60) steer=60;
    return other+sign*steer;
}

#ifdef SIX_CARS
static ROM_FN int closest_driver(void);
static ROM_FN void spring_back(int id);
#endif
// Blend in lane coordinates without a division on the ARM7. Keep
// rounding symmetric for left and right turns, including half units.
static DECISION_FN int blend_pass(int path,int target) {
    unsigned index=plan_node(active_driver,rival.phase>>13);
    int d=(path-target)*bend_hold[index];
    return target+((d+128-(d<0))>>8);
}
static ROM_FN int pass_player(int side,int ahead,int lo,int hi,int path) {
    if (!airborne && !rival.lift && ahead>-90 && ahead<avoid_range && side>-140 && side<140) {
        if (ahead>car_boxes[field_models[active_driver]][1]-car_boxes[selected][0]) {
            int target=avoid_lane(ahead,side,lo,hi,path,selected,direction(),side-rival.offset);
#ifdef SIX_CARS
            if (target!=path && closest_driver()!=0) return path;
#endif
            return target==path ? path:blend_pass(path,target);
        }
        if (side-rival.offset<70 && side-rival.offset>-70) return rival.offset;
    }
    return path;
}

// A backward push can absorb several ticks of travel after a slow impact.
// Never rewind a checkpoint or trigger the finish before the line wraps.
static inline int contact_travel(int id,int pace) {
    int shift=separation[id];
    if (!shift) return pace;
    int travel=pace+shift;
    separation[id]=travel<0 ? travel:0;
    return travel<0 ? 0:travel;
}

// PC 4134e0 compensates for 15% of drift up to 45 degrees. Thresholds
// round(1024*tan((k+.5)/(75*.15))) give the nearest steering unit
// without a divide or atan. Q12 side speed vs Q8 forward speed.
static __attribute__((noinline,long_call,optimize("Os")))
int corner_target(int id,int aim,int pace) {
    // PC 4134e0 aims from the displaced car, not the sampled centre.
    // Linearize atan at the usual sight point (four pieces), gain 75.
    int side=rival.offset;
    // 75/960 = 5/64, rounded symmetrically in both directions.
    aim-=(5*side+32-(side<0))>>6;
    int v=yaw_cpu[id].velocity;
    int a=(v<0 ? -v:v)*64;
    if (a>=46*pace && a<=1024*pace && pace>0) {
        int d;
        if (a<433*pace)
            d=a<231*pace ? 1+(a>=137*pace) : 3+(a>=329*pace);
        else if (a<668*pace) d=5+(a>=545*pace);
        else d=7+(a>=806*pace)+(a>=965*pace);
        aim+=v<0 ? d:-d;
    }
    // Map full steering lock onto 32 world units of lateral travel.
    int d=aim*(int)steer_gain[id];
    if (d>100000) d=100000;
    if (d< -100000) d=-100000;
    yaw_cpu[id].steer=d;
    // ceil(2^26/3125) gives exact truncation for magnitudes <=100000.
    unsigned magnitude=d<0 ? -d:d;
    int offset=(magnitude*21475u)>>26;
    return d<0 ? -offset:offset;
}

// Lane driven by the PC cars on this node. The steering request is only
// needed for the front wheels, relative to that lane.
static __attribute__((noinline,long_call,optimize("Os"))) int race_lane(int id,unsigned index,int aim) {
    if (race.ticks<105 || rival.lift || flights[id].mode || (turning_cpu&(1u<<id)))
        return rival.lift ? rival.offset:0;
    int lane=lane_at(id,index);
    if (rival.pace>537) corner_target(id,aim+(5*lane+32-(lane<0))/64,rival.pace);
    return lane;
}

// Nodes where the PC drivers of this class usually spend a full tank.
static inline __attribute__((always_inline)) int boost_visible(int id,unsigned index) {
    unsigned at=forks_cpu[id].road ? plan_node(id,index):air_base[circuit]+index;
    unsigned window=boost_window[at>>1]>>((at&1)*4);
    return (window>>field_class)&1;
}

static DECISION_FN int boost_pace(int id,unsigned entry,int cap) {
    int target=entry&0x3fff;
    // PC 4134e0 tests brake == 0 even on a signed speed limit.
    // Truncating (km/h - limit) / 2 first cuts throttle at limit + 2.
    if (entry&0x4000) {
        unsigned code=road_node(id,rival.phase>>13)->pace_code;
        if (((rival.pace*3050u)>>16)>=(unsigned)cpu_limits[code]+2) return target;
    }
    struct cpu_boost *b=boosts+id;
    unsigned now=race.ticks;
    if (now>=b->end) {
        // Before tick 105 only the grid places chosen by setup_field boost.
        if (now>=b->ready && cap>=target && !rival.lift && !rival.lane &&
            !flights[id].mode && now>=impacts[id].until &&
            (now<105 || boost_visible(id,rival.phase>>13))) {
            b->lit=now;
            b->end=last_boost_end=now+80;
            b->ready=b->end+b->period;
        }
    }
    // Permission to start a boost is not a full-throttle order. Keep
    // braking for slow bends even while the boost clock is running.
    unsigned age=now-b->lit;
    if (target>=2100 && age<BOOST_TAIL)
        target+=(b->peak*boost_gain[field_class][age>>3])>>8;
    return target;
}

// PC 4134e0 requests trunc((km/h-limit)/2), capped at 50. That cuts
// throttle but never trips the >50 wheel brake. Apply the resulting
// -500*speed engine drag per unit mass at the line follower's 72 Hz.
static DECISION_FN int limit_coast(int id,int pace,int limit) {
    int kmh=(pace*3050u)>>16;
    if (kmh<limit+2) return 0;
    int divisor=models[field_models[id]].mass*72;
    return (pace*500+divisor/2)/divisor;
}

// PC 442670: the drive closes 1/5 of the gap on each control update.
// Project that filter onto the line follower's acceleration after a cut.
// Q22 residuals round(2^22 * (4/5)^n) at 36 Hz, held for two
// movement steps. For drag <= 255 all later corrections round to zero.
static DECISION_FN int exit_accel(int drag,int accel,unsigned age) {
    static const uint32_t residual[] __attribute__((section(".tracks"))) = {
        3355443,2684355,2147484,1717987,1374390,1099512,879609,703687,562950,
        450360,360288,288230,230584,184467,147574,118059,94447,75558,60446,
        48357,38686,30949,24759,19807,15846,12677,10141,8113,6490
    };
    unsigned i=(age-1)>>1;
    if (i>=sizeof(residual)/sizeof(*residual)) return accel;
    return accel-(((accel+drag)*residual[i]+2097152)>>22);
}

static DECISION_FN int apply_limit(int id,unsigned code,int target,int accel) {
    int limit=cpu_limits[code];
    int drag=limit ? limit_coast(id,rival.pace,limit):0;
    if (drag) cpu_braking[id]=1;
    if (race.ticks<impacts[id].until) {
        coast_drag[id]=0;
        return 0;
    }
    if (drag) {
        coast_tick[id]=race.ticks;
        coast_drag[id]=drag>255 ? 255:drag;
        if (!rival.lift && !flights[id].mode) rival.pace-=drag;
        return 1;
    }
    if (!coast_drag[id]) return 0;
    int step=exit_accel(coast_drag[id],accel,race.ticks-coast_tick[id]);
    if (step==accel || race.ticks<boosts[id].end) {
        coast_drag[id]=0;
        return 0;
    }
    if (rival.pace>=target) return 0;
    if (!rival.lift && !flights[id].mode) {
        int next=rival.pace+step;
        rival.pace=next<0 ? 0:next>target ? target:next;
    }
    return 1;
}

static __attribute__((noinline,long_call,optimize("Os")))
#else
static ROM_FN
#endif
void drive_limited(int cap) {
    if (rival.finish) return;
    const struct driving_line *line=level->line;
#ifdef CD_AUDIO
    unsigned index=rival.phase>>13;
    if (index>=forks_cpu[active_driver].next)
        choose_road(active_driver,index,rival.completed);
    const struct drive_node *a=road_node(active_driver,index);
#else
    const struct drive_node *a=&line->node[rival.phase>>13];
#endif
    // 1 km/h is about 21.49 units of Q8 distance per simulation tick.
#ifdef CD_AUDIO
    // Interpolate between bends (45) and straights (115). Pace is Q8
    // units per 1/72 s. The AI follows a line, not player tyre physics.
    unsigned entry=field_pace[active_driver][a->pace_code];
    int target=entry&0x3fff;
    if (race.ticks-boosts[active_driver].lit<BOOST_TAIL ||
        ((entry&0xc000) && ((race.ticks+active_driver)&7)==0))
        target=boost_pace(active_driver,entry,cap);
#else
    int target=a->kmh*(season.league==1 ? 17 : duel==2 ? 23 : 19);
#endif
#ifdef CD_AUDIO
#endif
#if defined(SIX_CARS) && !defined(CD_AUDIO)
    // As in the PC, each rival drives its own car: the boost force of its
    // model (110..380) changes its pace by about -3..+3 %.
    target+=target*(models[grid_model(active_driver)].boost_force-250)/4096;
#endif
#ifdef CD_AUDIO
    int accel=rival.pace<accel_knee || race.ticks<boosts[active_driver].end ? 54 : 20;
#else
    // DOS start, Canada: about 100 km/h over the first 48 ticks.
    int accel=race.ticks<60 ? 52 : 55;
#endif
#ifdef CD_AUDIO
    cpu_braking[active_driver]=rival.pace>cap;
    if (!((entry&0x4000) || coast_drag[active_driver]) ||
        !apply_limit(active_driver,a->pace_code,target,accel))
#endif
    {
        if (rival.pace<target)
            rival.pace=target-rival.pace>accel ? rival.pace+accel : target;
        else
            rival.pace=rival.pace-target>80 ? rival.pace-80 : target;
    }
    if (rival.pace>cap) rival.pace=cap;
#ifdef CD_AUDIO
    rival.phase+=road_step(active_driver,contact_travel(active_driver,rival.pace));
#else
    rival.phase+=rival.pace;
#endif
    if (rival.phase>=(line->count<<13)) {
        rival.phase-=line->count<<13;
#ifdef CD_AUDIO
        nose_over&=~(1u<<active_driver);
        choose_road(active_driver,0,0);
#endif
        if (++rival.completed==3 && !PURSUIT) {
            rival.finish=race.ticks;
            rival.place=2;
            return;
        }
    }
    unsigned i=rival.phase>>13;
#ifdef CD_AUDIO
    if (i!=index) a=road_node(active_driver,i);
#else
    a=line->node+i;
#endif
    const struct drive_node *b=i+1<line->count ? a+1 : line->node;
    int f=rival.phase&8191;
    int x=line_mix(a->x,b->x,f), z=line_mix(a->z,b->z,f);
    rival.h=line_mix(a->h,b->h,f);
    rival.lift=line_mix(a->lift,b->lift,f);
    int delta=((b->heading-a->heading+512)&1023)-512;
    rival.angle=(a->heading+((delta*f)>>13))&1023;
    rival.piece=f<4096 ? a->piece : b->piece;
    int dx=player.x/UNIT-x,dz=player.z/UNIT-z;
    int offset=rival.lane;
#ifdef CD_AUDIO
    yaw_cpu[active_driver].steer=0;
    if (!offset) offset=race_lane(active_driver,i,a->aim);
#endif
    int lo=line_mix(a->left,b->left,f),hi=line_mix(a->right,b->right,f);
#ifdef CD_AUDIO
    int planned=offset;
#endif
    int close=avoid_range+19;
    int near=(unsigned)(dx+close)<=2u*close && (unsigned)(dz+close)<=2u*close;
    // A distant car on the centre line needs neither a lateral rotation
    // nor a contact test. Some narrow nodes exclude the centre entirely.
    if (!near && !offset && !rival.offset && lo<=0 && hi>=0
#ifdef CD_AUDIO
        && !((turning_cpu|sliding_cpu)&(1u<<active_driver))
#endif
    ) {
        rival.x=x; rival.z=z;
        if (rival.cooldown) --rival.cooldown;
        return;
    }
    int c=sin_turn(rival.angle+256)>>6, s=sin_turn(rival.angle)>>6;
    if (near && rival.h-height<125 && height-rival.h<125) {
        int side=(dz*c-dx*s)>>14;
        int ahead=(dx*c+dz*s)>>14;
#ifdef CD_AUDIO
        offset=pass_player(side,ahead,lo,hi,offset);
#else
        if (ahead>-270 && ahead<330 && side>-140 && side<140) {
            // Hysteresis keeps the driver on one side during a pass.
            if (side>35) rival.side=-1;
            if (side< -35) rival.side=1;
            offset=88*rival.side;
        }
#endif
    }
    if (offset<lo) offset=lo;
    if (offset>hi) offset=hi;
#ifdef CD_AUDIO
    // During avoidance the lane controller replaces the bend demand.
    if (rival.lane || offset!=planned) {
        int error=offset-rival.offset;
        yaw_cpu[active_driver].steer=error>32 ? 100000:error< -32 ? -100000:error*3125;
    }
    if ((offset!=rival.offset || ((turning_cpu|sliding_cpu)&(1u<<active_driver))) &&
        race.ticks>=105 && !rival.lift)
        rival.offset=lateral_step(active_driver,offset,lo,hi,b->surface,a->surface);
#else
    int change=offset-rival.offset;
    rival.offset+=change>3 ? 3 : change< -3 ? -3 : change;
#endif
    rival.x=x-((s*rival.offset)>>14);
    rival.z=z+((c*rival.offset)>>14);
    if (rival.cooldown) --rival.cooldown;
    else if ((unsigned)(dx+(x-rival.x)+174)<=348 && (unsigned)(dz+(z-rival.z)+174)<=348)
        car_contact(c,s,lo,hi);
}

static inline void drive_rival(void) { drive_limited(65535); }

#ifdef CD_AUDIO
static ROM_FN int crossed_line(const struct opponent *car) {
    return car->completed==3 && !PURSUIT;
}
#endif
static ROM_FN void project_body(struct opponent *car,int altitude,int pixels) {
    if ((car->finish
#ifdef CD_AUDIO
        && !crossed_line(car)
#endif
    ) || (FINISHED
#ifdef CD_AUDIO
        && !FIELD_LIVE
#endif
    )) {
        car->scale=0;
        car->place=car->finish && car->finish<race.ticks ? 2 : 1;
        return;
    }
    int n=level->course->count;
    int mine=race.completed*n+race.segment;
    int theirs=car->completed*n+car->piece;
    // The grid lies just before the first crossing of piece zero.
    if (!race.quarter && race.segment>n*3/4) mine-=n;
    if (car->completed<0) theirs=-1;
    else if (car->piece==n-1 && car->phase<256*160) theirs-=n;
    else if (!car->piece && car->phase>(level->line->count<<13)-256*160) theirs+=n;
    int dx=car->x-player.x/UNIT, dz=car->z-player.z/UNIT;
    if (car->finish) car->place=car->finish<race.ticks ? 2 : 1;
    else if (mine-theirs>1 || theirs-mine>1) car->place=mine>theirs ? 1 : 2;
    else {
        int gap=(dx*(sin_turn(car->angle+256)>>6)+dz*(sin_turn(car->angle)>>6))>>14;
        if (gap>6) car->place=2;
        if (gap< -6) car->place=1;
    }
    car->scale=0;
    dx=car->x-camera_x;
    dz=car->z-camera_z;
    if (dx<-2000 || dx>2000 || dz<-2000 || dz>2000) return;
    int y=height-altitude;
#ifdef CD_AUDIO
    if (TV_ACTIVE) y=level->y-camera_y-altitude;
#endif
    int x=(dx*rotation_x+dz*rotation_z)>>14;
    int z=(dz*rotation_x-dx*rotation_z)>>14;
    int depth=distance+((pitch_c*y-pitch_s*z)>>8);
    if (depth<300 || depth>2300) return;
    int sx=120+x*306/depth;
    int sy=80+((pitch_s*y+pitch_c*z)*306/256)/depth-pixels;
    if (sx< -32 || sx>=272 || sy< -32 || sy>=192) return;
    car->screen_x=sx;
    car->screen_y=sy;
#ifdef CD_AUDIO
    // Same physical scale as the player at the same camera depth.
    // The affine matrix maps screen pixels to half-resolution texels.
    int px=player.x/UNIT-camera_x,pz=player.z/UNIT-camera_z;
    int player_depth=distance-((pitch_s*((pz*rotation_x-px*rotation_z)>>14)+255)>>8);
    if (TV_ACTIVE) player_depth=distance-54;
    car->scale=((distance*256/760)*depth+player_depth)/(2*player_depth);
#else
    car->scale=(depth*75)>>8;
    if (car->scale<128) car->scale=128;
#endif
    car->frame=((car->angle-yaw+512/CAR_ANGLES)&1023)/(1024/CAR_ANGLES);
}

static inline void show_rival(struct opponent *car) {
    project_body(car,car->h,car->lift);
}

// Keep race telemetry separate from the renderer fixtures at words 17..26.
static ROM_FN void report_rival(void) {
    volatile int *out=(volatile int *)0x02000080;
    out[0]=duel;
    out[1]=rival.place;
    out[2]=rival.completed;
    out[3]=rival.finish;
    out[4]=rival.x;
    out[5]=rival.z;
    out[6]=rival.scale;
    out[7]=rival.contacts;
}

static ROM_FN void score_round(void) {
    if (!season.league || scored || race.completed!=3) return;
    scored=1;
    int score=rival.finish==race.ticks ? 1 : rival.place==1 ? 2 : 0;
    season.points+=score;
    season.cpu+=2-score;
    season.round++;
    reward=0;
    if (season.round==rounds(season.league)) {
        if (season.points>season.cpu && season.league==cleared+1) {
            cleared=season.league;
            reward=cleared;
        }
        checkpoint=(struct season){0};
    } else checkpoint=season;
    save_progress();
}
