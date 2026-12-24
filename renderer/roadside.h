// SPDX-License-Identifier: GPL-3.0-only
// Trackside objects, adapted from race/world.c and race/fx.c. The rest
// position and complete 3D mesh belong to the installed track. Motion uses
// Q8 displacement in PC world units per 36 Hz step, positive up for height.
#pragma once
extern const struct actor { uint16_t key,count,base,nv,slot,first,nf,id; } actors[];
extern const uint32_t prop_counts[7];
extern const int8_t car_boxes[11][4];

struct loose {
    struct keyframe pose;
    int x,h,z,vx,vy,vz,spin,phase;
    uint16_t type,air,contacts,bounces;
};
static struct loose props[64] SCENE_RAM;
static int loose_count;
// The intersection of two strips selects the few objects within reach.
// Bits are removed at launch, then reinserted at the new resting point.
static unsigned strips[2][128][2] SCENE_RAM;
static unsigned nearby[2][128][2] SCENE_RAM;
static unsigned flying[2],prop_hits[6],prop_rng;
static int last_prop;

static ROM_FN void map_prop(int i,int add) {
    const struct keyframe *p=&props[i].pose;
    unsigned mask=1u<<(i&31);
    for (int axis=0;axis<2;axis++) {
        int a=32768+(axis ? p->z:p->x);
        for (int j=(a-1450)>>9;j<=((a+1450)>>9);j++) {
            unsigned *bits=&nearby[axis][j&127][i>>5];
            if (add) *bits|=mask;
            else *bits&=~mask;
        }
        for (int j=(a-150)>>9;j<=((a+150)>>9);j++) {
            unsigned *bits=&strips[axis][j&127][i>>5];
            if (add) *bits|=mask;
            else *bits&=~mask;
        }
    }
}

static ROM_FN void reset_props(void) {
    loose_count=prop_counts[circuit];
    last_prop=-1;
    prop_rng=0x9e3779b9;
    flying[0]=flying[1]=0;
    __builtin_memset(prop_hits,0,sizeof(prop_hits));
    __builtin_memset(strips,0,sizeof(strips));
    __builtin_memset(nearby,0,sizeof(nearby));
    int start=scenes[circuit].actor+scenes[circuit].actors;
    for (int i=0;i<loose_count;i++) {
        const struct actor *a=actors+start+i;
        const struct keyframe *k=motion+a->key;
        props[i]=(struct loose){.pose=*k,.type=a->id,.x=k->x*256,
            .h=(level->y-k->y)*256,.z=k->z*256};
        map_prop(i,1);
    }
}

static inline int magnitude(int a) { return a<0 ? -a:a; }

// Intersect the actual chassis rectangle with a 60x60 square on four
// separating axes. Pick the face with the smallest penetration for the
// impulse. Reject a separating contact so reversing away never pulls it.
static ROM_FN void knock_prop(int i,int id,int x,int z,int h,int angle) {
    struct loose *o=&props[i];
    int dx=o->pose.x-x,dz=o->pose.z-z;
    if (magnitude(dx)>=150 || magnitude(dz)>=150 || magnitude(h-(level->y-o->pose.y))>=50) return;
    const int8_t *box=car_boxes[grid_model(id)];
    int c=sin_turn(angle+256)>>10,s=sin_turn(angle)>>10;
    int a=(box[1]-box[0]+1)/2,b=(box[3]-box[2]+1)/2;
    int u=(box[1]+box[0])/2,v=(box[3]+box[2])/2;
    dx-=(u*c-v*s)>>10;
    dz-=(u*s+v*c)>>10;
    int ac=magnitude(c),as=magnitude(s),r=30*(ac+as);
    int f=dx*c+dz*s,l=dz*c-dx*s;
    int overlap=a*1024+r-magnitude(f);
    int side=b*1024+r-magnitude(l);
    int wx=30*1024+a*ac+b*as-magnitude(dx)*1024;
    int wz=30*1024+a*as+b*ac-magnitude(dz)*1024;
    if ((overlap|side|wx|wz)<0) return;
    int nx=f<0 ? -c:c,nz=f<0 ? -s:s;
    if (side<overlap) { nx=l<0 ? s:-s; nz=l<0 ? -c:c; overlap=side; }
    if (wx<overlap) { nx=dx<0 ? -1024:1024; nz=0; overlap=wx; }
    if (wz<overlap) { nx=0; nz=dz<0 ? -1024:1024; }
    int vx,vz;
    if (id) {
        const struct opponent *car=cars_on_track+id-1;
        vx=car->pace*c>>10;
        vz=car->pace*s>>10;
    } else {
        // 21.76 units per metre, 72 car steps per second, Q20 to Q8.
        vx=(int)(((int64_t)player.vx*136)/1843200);
        vz=(int)(((int64_t)player.vz*136)/1843200);
    }
    int closing=(vx*nx+vz*nz)>>10;
    if (closing<32) return;
    if (closing>8192) closing=8192;
    // PC mass 10 for the chassis vs 0.3, 25 or 2. Approximate the
    // rotational denominator with the offset across the contact normal.
    int mass=o->type==152 ? 250 : o->type==153 ? 20 : 3;
    int inertia=o->type==152 ? 8000 : o->type==153 ? 1500 : 100;
    int arm=(dx*nz-dz*nx)>>10;
    int edge=arm/2;
    if (edge>30) edge=30;
    if (edge< -30) edge=-30;
    int kick=closing*150/(100+mass);
    kick=kick*(10*inertia)/(10*inertia+mass*edge*edge);
    o->vx=(kick*nx)>>10;
    o->vz=(kick*nz)>>10;
    prop_rng=prop_rng*1664525u+1013904223u;
    o->vy=512+(prop_rng>>23);
    o->spin=closing*64/45;
    o->air=1;
    ++o->contacts;
    ++prop_hits[id];
    last_prop=i;
    map_prop(i,0);
    flying[i>>5]|=1u<<(i&31);
    // The original returns angular recoil to the driver. AI follows a
    // spline, so do not feed a fictitious steering input back to the AI.
    if (!id) {
        int yaw=arm*(closing*mass/(100+mass))*15;
        if (yaw>Q20(0.35)) yaw=Q20(0.35);
        if (yaw< -Q20(0.35)) yaw=-Q20(0.35);
        player.yaw_rate-=yaw;
    }
    if (closing>10*256 && magnitude(x-player.x/UNIT)<1100 && magnitude(z-player.z/UNIT)<1100)
        storm.clatter=1;
}

static ROM_FN void fly_prop(int i) {
    struct loose *o=&props[i];
    o->vx=o->vx*99/100;
    o->vz=o->vz*99/100;
    o->vy-=102;
    o->phase=(o->phase+o->spin)&0x3ffff;
    o->pose.ax=o->pose.ay=o->pose.az=o->phase>>8;
    o->spin=o->spin*98/100;
    o->x+=o->vx;
    o->h+=o->vy;
    o->z+=o->vz;
    int x=(o->x>>8)+level->x,z=(o->z>>8)+level->z;
    int h=o->h>>8,floor=h;
    int mat=ground_at(level->track,x,h+150,z,&floor);
    // Objects falling off a bridge into an unmapped area leave the race.
    if (o->air>=360 || h< -10000 || x<0 || x>51200 || z<0 || z>51200) {
        flying[i>>5]&=~(1u<<(i&31));
        o->air=0;
        o->pose.x=-32768;
        return;
    }
    if (mat>=0 && mat<80 && h<floor+15) {
        o->h=(floor+15)*256;
        int speed2=o->vx*o->vx+o->vy*o->vy+o->vz*o->vz;
        if (speed2>4*65536) {
            o->vx=o->vx*9/10;
            o->vz=o->vz*9/10;
            o->vy=magnitude(o->vy)*3/5;
            if (o->vy>5120) o->vy=5120;
            int speed=magnitude(o->vx)+magnitude(o->vz)+o->vy;
            o->spin=speed*64/45;
            ++o->bounces;
        } else {
            o->vx=o->vy=o->vz=o->spin=0;
            o->air=0;
        }
    }
    o->pose.x=o->x>>8;
    o->pose.y=level->y-(o->h>>8);
    o->pose.z=o->z>>8;
    if (o->air) ++o->air;
    else {
        flying[i>>5]&=~(1u<<(i&31));
        map_prop(i,1);
    }
}

// Run the grid scan in IWRAM. Leave the occasional impact and flight in ROM.
static __attribute__((long_call,noinline,optimize("Os"))) void props_tick(void) {
    int banks=(loose_count+31)>>5;
    for (int j=0;j<banks;j++) {
        unsigned mask=flying[j];
        while (mask) {
            int i=__builtin_ctz(mask)+j*32;
            mask&=mask-1;
            fly_prop(i);
        }
    }
    if (no_obstacles) return;
    for (int id=FINISHED ? 1:0;id<(duel ? 6:1);id++) {
        int x,z;
        if (id) {
            const struct opponent *car=cars_on_track+id-1;
            if (car->finish || car->lift || !car->pace) continue;
            x=car->x; z=car->z;
        } else {
            if (airborne) continue;
            x=player.x/UNIT; z=player.z/UNIT;
        }
        const unsigned *a=strips[0][((x+32768)>>9)&127];
        const unsigned *b=strips[1][((z+32768)>>9)&127];
        for (int j=0;j<banks;j++) {
            unsigned mask=a[j]&b[j];
            if (!mask || wrecked(id)) continue;
            const struct opponent *car=id ? cars_on_track+id-1 : NULL;
            int h=car ? car->h:height,angle=car ? car->angle:direction();
            while (mask) {
                int i=__builtin_ctz(mask)+j*32;
                mask&=mask-1;
                knock_prop(i,id,x,z,h,angle);
            }
        }
    }
}

static ROM_FN void report_props(void) {
    volatile int *out=(volatile int *)0x02000260;
    out[0]=loose_count;
    out[1]=last_prop;
    out[2]=prop_hits[0];
    out[3]=prop_hits[1]+prop_hits[2]+prop_hits[3]+prop_hits[4]+prop_hits[5];
    if (last_prop>=0) {
        const struct loose *p=props+last_prop;
        out[4]=p->pose.x; out[5]=p->pose.z; out[6]=p->pose.y;
        out[7]=p->air; out[8]=p->bounces; out[9]=p->type;
    }
}
