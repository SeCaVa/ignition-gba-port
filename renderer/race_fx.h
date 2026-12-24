#pragma once
// Visual effects live in the back buffer, under the vehicles and the HUD.
// All timing is in 72 Hz race ticks. No state advances while paused.
extern const uint8_t fx_ink[7][6];
extern const uint32_t fx_pixels[],fx_offsets[];
// pc_fx.py. Three mip sizes per frame, then fixed-size weather.
enum { BOOM_PC=0, FIRE_PC=16, SOOT_PC=32, SKID_PC=40, EXHAUST_PC=48,
       BOOST_PC=56, POLICE_PC=57, BEACON_PC=65, SPARK_PC=70,
       FX_STRIDE=71, BOLT_PC=3*FX_STRIDE, SNOW_PC=BOLT_PC+8, RAIN_PC=SNOW_PC+3, ARROW_PC=RAIN_PC+2 };
extern void draw_fx(const uint32_t *,int,int,volatile uint16_t *,const uint8_t *,int,int)
    __attribute__((long_call));

static ROM_FN void stamp_fx(int x,int y,int frame) {
    draw_fx(fx_pixels+fx_offsets[frame],x-128,y-128,back,level->shade,cols,rows);
}

// Pick a mip from projection and render density. No runtime image scaling.
static inline __attribute__((always_inline)) int fx_mip(int k) {
    int size=k*cols;
    return size<11200 ? 0 : size<14900 ? FX_STRIDE:2*FX_STRIDE;
}

static inline int frame_at(unsigned tick,unsigned step) {
    return ((tick>>1)*step)>>10;
}
static struct trace {
    int16_t x,z,h,angle;
    unsigned stamp;
    uint8_t sand,joined,front;
} tracks_fx[16];


extern const int16_t bolt_sites[77][3];
static ROM_FN void weather_tick(void) {
    if (no_weather || (circuit!=2 && circuit!=0)) return;
    // PC race/misc.c, race_weather_zone. Track directory indices differ.
    int n=FINISHED && tv_driver ? cars_on_track[tv_driver-1].piece:race.segment;
    int wet=circuit==2 ? n>45 && n<120 : n>28 && n<100;
    // One drop every three 36 Hz steps up to 50: about four seconds.
    if (!((race.ticks+after_finish)&3)) {
        if (wet && storm.amount<72) storm.amount++;
        if (!wet && storm.amount) storm.amount--;
    }
    if (storm.flash) --storm.flash;
    if (circuit!=2 || (race.ticks&1)) return;
    // PC fx.c: one chance in a hundred per 36 Hz step while drops remain.
    if (storm.amount && !FINISHED && ((race.ticks^storm.seed)*2654435761u>>16)*100<65536)
        storm.rumble=1;
    if (!wet || no_obstacles) return;
    unsigned r=storm.seed=storm.seed*1664525u+1013904223u;
    if ((r>>16)<328 && race.ticks>=storm.until) {
        // race_weather targets one of four PLC placements, including
        // the current one. The two offsets are independent in [-100,100).
        const int16_t *p=bolt_sites[n-46+((r>>8)&3)];
        storm.flash=12;
        storm.until=race.ticks+12;
        storm.bolt_x=p[0]+((r&255)*200>>8)-100;
        r=storm.seed=r*1664525u+1013904223u;
        storm.bolt_z=p[2]+((r>>16)*200>>16)-100;
        storm.bolt_h=p[1];
        storm.boom=1;
    }
}

static unsigned throttle_held;
// Two independent strips in the existing 16-slot ring. Store sequence
// numbers (one-based) so an overwritten endpoint cannot join another axle.
// PC 42bc80 emits from both wheels before checking mark spacing.
// Two pairs per axle. The two sides have independent lifetimes and growth.
static struct tyre_puff {
    int16_t x,z,h;
    uint16_t rate;
    uint8_t vx,vz,size,grow;
    unsigned stamp;
} tyre_cloud[2][2][2];

static ROM_FN void make_pair(struct tyre_puff *pair,int x,int z,int h,int a,int w,unsigned *seed) {
    int dx=-(sin_turn(a)*w>>20),dz=sin_turn(a+256)*w>>20;
    for (int j=0;j<2;j++) {
        unsigned r=(*seed)*1664525u+1013904223u;
        unsigned s=(*seed)=r*1664525u+1013904223u;
        pair[j]=(struct tyre_puff){x+(j ? dx:-dx),z+(j ? dz:-dz),h,
            204+((r>>16)*410>>16),(r>>8)&127,r&127,
            50+((s>>24)*100>>8),64+((s>>16)&63),race.ticks};
    }
}

static ROM_FN void emit_tyres(unsigned front,int x,int z,int a) {
    unsigned n=storm.tyre_head[front];
    if (n && race.ticks-tyre_cloud[front][(n-1)&1][0].stamp<16) return;
    struct tyre_puff *pair=tyre_cloud[front][n&1];
    storm.tyre_head[front]=n+1;
    storm.tyre_until=race.ticks+80;
    make_pair(pair,x,z,height,a,-current_car.wheel[0][1],&storm.tyre_seed);
}

// PC 42bc80. Sample one driver per tick and compare each axle's
// displacement with the body axis. A single sharp turn is not a skid.
static struct axle_sample {
    int x[2],z[2],h,angle;
    unsigned stamp,slip;
} axle_samples[5];
static struct rival_trace {
    int x,z,h,a,u,v,b,w;
    unsigned owner,stamp;
    struct tyre_puff pair[2];
} rival_traces[4];

static ROM_FN int rival_ground(int i) {
    const struct opponent *o=cars_on_track+i;
    return o->scale && !o->lift && (!o->finish || crossed_line(o)) && !(covered_cars&(1u<<i)) &&
           !flights[i+1].mode && !wrecked(i+1);
}

// PC race_steer, computer table 11. Demand is +/-100000. Convert
// demand * 5 / mean_grip * scale to ticks of a 1024-unit revolution.
static ROM_FN int cpu_wheel_angle(int demand,int pace,const struct chassis *ch) {
    int total=0;
    for (int k=0;k<4;k++) {
        unsigned m=ch->material[k];
        if (m>=30) return 0;
        total+=grip_table[m];
    }
    int units=(total*100+Q20(.5))>>20;
    if (!units) return 0;
    // Q12 coefficient for .3 + max(40 - km/h, 0) / 90.
    int scale=4005;
    if (pace<860) scale+=((860-pace)*1767+128)>>8;
    int mag=demand<0 ? -demand:demand;
    int turn=(mag*scale+(units<<11))/(units<<12);
    return demand<0 ? -turn:turn;
}

static ROM_FN void rival_tyres(int i) {
    struct axle_sample *p=axle_samples+i;
    const struct opponent *o=cars_on_track+i;
    const struct chassis *ch=rival_chassis+i;
    int braking=o->finish && o->pace && race.ticks<finish_skid_until[i+1];
    if ((!braking && o->pace<=171) || !rival_ground(i) || !ch->stamp || race.ticks-ch->stamp>12) {
        p->stamp=0;
        return;
    }
    int model=grid_model(i+1),a=o->angle;
    int c=sin_turn(a+256)>>10,s=sin_turn(a)>>10;
    unsigned slip=0;
    int valid=(storm.rival_seen&(1u<<i)) && p->stamp && race.ticks-p->stamp==5 &&
              (unsigned)(o->h-p->h+55)<=110;
    for (int j=0;j<2;j++) {
        int axle=models[model].wheel[2*j][0];
        int x=o->x+((c*axle)>>10),z=o->z+((s*axle)>>10);
        int dx=x-p->x[j],dz=z-p->z[j];
        unsigned m=ch->material[2-2*j],other=ch->material[3-2*j];
        if (valid && (unsigned)(dx+160)<=320 && (unsigned)(dz+160)<=320 &&
            m<30 && m%10!=6 && m%10!=8 && ((j && braking) || o->pace>(j ? 171:214))) {
            int wc=c,ws=s;
            if (!j && yaw_cpu[i+1].steer) {
                int wheel=a+cpu_wheel_angle(yaw_cpu[i+1].steer,o->pace,ch);
                wc=sin_turn(wheel+256)>>10;
                ws=sin_turn(wheel)>>10;
            }
            int across=wc*dz-ws*dx,along=wc*dx+ws*dz;
            if (across<0) across=-across;
            if (along<0) along=-along;
            if ((j && braking) || (across*1024>along*424 && dx*dx+dz*dz>9)) {
                slip|=1u<<j;
                if (j) slide_source(i,m,x,z);
                if (p->slip&(1u<<j)) {
                    int w=-models[model].wheel[0][1];
                    struct rival_trace *t=rival_traces+(storm.rival_head++&3);
                    t->x=x; t->z=z; t->h=o->h; t->a=a; t->w=dx*dx+dz*dz>900 ? w:0;
                    t->u=p->x[j]; t->v=p->z[j]; t->b=p->angle;
                    t->owner=i; t->stamp=race.ticks;
                    storm.rival_until=race.ticks+80;
                    t->pair[0].rate=0;
                    if (m%10!=5 && !(other<30 && other%10==5))
                        make_pair(t->pair,x,z,o->h,a,w,&storm.rival_seed);
                }
            }
        }
        p->x[j]=x; p->z[j]=z;
    }
    storm.rival_seen|=1u<<i;
    p->angle=a; p->h=o->h; p->stamp=race.ticks; p->slip=slip;
}

static ROM_FN void mark_axle(unsigned front,int x,int z,int a,unsigned kind,int fresh) {
    unsigned other=chassis->material[front ? 1:3];
    int sand=kind==5 || (other<30 && other%10==5);
    if (!fresh && !sand) emit_tyres(front,x,z,a);
    unsigned seq=storm.last_trace[front];
    int joined=!fresh && seq && storm.skid_head-seq<16;
    if (joined) {
        const struct trace *prev=tracks_fx+((seq-1)&15);
        int dx=x-prev->x,dz=z-prev->z;
        if ((unsigned)(dx+160)>320 || (unsigned)(dz+160)>320) joined=0;
        else if (dx*dx+dz*dz<=900) return;
    }
    tracks_fx[storm.skid_head++&15]=(struct trace){
        x,z,height,a,race.ticks,sand,joined,front};
    storm.last_trace[front]=storm.skid_head;
}

// PC front_dir - (heading + steer). Project the actual displacement
// onto the steered wheel axes, avoiding atan2 and preserving reverse slip.
static ROM_FN void front_marks(unsigned speed) {
    unsigned m=chassis->material[0], k=m%10;
    if (speed<=Q20(10.0/3.6) || m>=30 || k==6 || k==8) {
        storm.front_tick=storm.front_skid=0;
        return;
    }
    int a=direction(), axle=current_car.wheel[0][0]*UNIT;
    int x=player.x+((sin_turn(a+256)>>8)*axle>>12);
    int z=player.z+((sin_turn(a)>>8)*axle>>12);
    int dx=(x-storm.front_x)>>6,dz=(z-storm.front_z)>>6;
    int valid=storm.front_tick && race.ticks-storm.front_tick==2;
    storm.front_tick=race.ticks;
    storm.front_x=x; storm.front_z=z;
    if (!valid || (unsigned)(dx+7500)>15000 || (unsigned)(dz+7500)>15000) {
        storm.front_skid=0;
        return;
    }
    int wheel=a+(((int64_t)drive.steer*683565276+(1LL<<41))>>42);
    int c=sin_turn(wheel+256)>>7,s=sin_turn(wheel)>>7;
    int along=c*dx+s*dz,across=c*dz-s*dx;
    if (along<0) along=-along;
    if (across<0) across=-across;
    if (across<=(along>>10)*424) { storm.front_skid=0; return; }
    mark_axle(1,x/UNIT,z/UNIT,a,k,storm.front_skid!=m+1);
    storm.front_skid=m+1;
}

// PC 432f20 / 42e860. A player emits two points per step, a CPU one.
// Store the origin and launch speed, then sample the trajectory at draw time.
struct spark {
    int16_t x,z,h,vx,vz;
    uint8_t owner,light;
    unsigned stamp;
};
static struct spark sparks[16];

static ROM_FN void scrape_tick(void) {
    for (int id=duel ? 5:0;id>=0;--id) {
        const struct chassis *b=id ? rival_chassis+id-1:chassis;
        if (race.ticks>=b->scrape_end || wrecked(id)) continue;
        int x,z,h,a,v,model;
        if (!id) {
            if (airborne || lift) continue;
            x=player.x/UNIT; z=player.z/UNIT; h=height;
            a=direction(); v=kmh(player.speed); model=selected;
        } else {
            const struct opponent *o=cars_on_track+id-1;
            if (!o->scale || o->lift || o->finish || (covered_cars&(1u<<(id-1)))) continue;
            x=o->x; z=o->z; h=o->h; a=o->angle;
            v=(o->pace*3050)>>16; model=grid_model(id);
        }
        int j=b->corner,c=sin_turn(a+256)>>10,s=sin_turn(a)>>10;
        const int8_t *box=car_boxes[model];
        unsigned r=storm.spark_seed=storm.spark_seed*1664525u+1013904223u;
        int offset=((r>>16)*20)>>16;
        int dx=box[j>>1]+(j<2 ? offset:-offset),dz=box[j==0 || j==3 ? 2:3];
        x+=(dx*c-dz*s)>>10; z+=(dx*s+dz*c)>>10;
        for (int n=0;n<(id ? 1:2);n++) {
            r=storm.spark_seed=storm.spark_seed*1664525u+1013904223u;
            sparks[storm.spark_head++&15]=(struct spark){
                x,z,h,c*v/160+(int)(r>>25)-64,s*v/160+(int)((r>>18)&127)-64,
                id,15-((r&65535)*5>>16),race.ticks};
        }
    }
}

// PC 443320 / 443640. Sample at 36 Hz. Keep four flames and two
// smoke slots per car. Velocities are Q6 world units per PC update.
struct jet {
    int16_t x,z,h,vx,vz;
    unsigned stamp;
    int frame;
};
static struct jet jets[6][6];

static ROM_FN void jet_tick(void) {
    for (int id=duel ? 5:0;id>=(FINISHED ? 1:0);--id) {
        if (id ? race.ticks>=boosts[id].end:!drive.active) continue;
        if (wrecked(id) || (PURSUIT && chase.last==id)) continue;
        unsigned n=storm.jet_head[id];
        struct jet *base=jets[id];
        unsigned age=n ? race.ticks-base[(n-1)&3].stamp:100;
        int start=!n || age>14;
        unsigned clock=id ? (80+race.ticks-boosts[id].end)>>1 :
                             (unsigned)(10000-drive.charge)/250;
        int puff=start || (!id && drive.active==2 && (clock&10)==10 && !(clock&1));
        if (age<14 && !puff) continue;
        int a,x,z,h,vx,vz,model;
        if (id) {
            const struct opponent *o=cars_on_track+id-1;
            if (o->lift || o->finish) continue;
            x=o->x; z=o->z; h=o->h; a=o->angle; model=grid_model(id);
            vx=((sin_turn(a+256)>>10)*o->pace)>>11;
            vz=((sin_turn(a)>>10)*o->pace)>>11;
        } else {
            if (airborne) continue;
            x=player.x/UNIT; z=player.z/UNIT; h=height; a=direction(); model=selected;
            vx=player.vx/(UNIT*9); vz=player.vz/(UNIT*9);
        }
        int c=sin_turn(a+256)>>10,s=sin_turn(a)>>10;
        int rear=car_boxes[model][0];
        unsigned r=storm.jet_seed=storm.jet_seed*1664525u+1013904223u;
        if (age>=14) {
            int d=rear+((r>>24)*10>>8),side=(int)((r>>16)&255)*30/256-15;
            base[n&3]=(struct jet){x+((c*d-s*side)>>10),z+((s*d+c*side)>>10),h,
                vx/2+(int)(r&63)-32,vz/2+(int)((r>>8)&63)-32,race.ticks,BOOST_PC};
            storm.jet_head[id]=n+1;
            storm.jet_until=race.ticks+52>storm.jet_until ? race.ticks+52:storm.jet_until;
        }
        if (puff) {
            for (int j=0;j<2;j++) {
                r=storm.jet_seed=r*1664525u+1013904223u;
                int d=rear+((r>>24)*20>>8),side=(j ? 1:-1)*(int)((r>>16)&255)*30/256;
                base[4+j]=(struct jet){x+((c*d-s*side)>>10),z+((s*d+c*side)>>10),h,
                    (int)(r&255)-128,(int)((r>>8)&255)-128,race.ticks,EXHAUST_PC};
            }
            storm.jet_until=race.ticks+100;
        } else if (model==8 && (r>>24)*40 < (id ? 10000-clock*250:drive.charge)) {
            int side=(n&1) ? 22:-22;
            base[5]=(struct jet){x+((-25*c-s*side)>>10),z+((-25*s+c*side)>>10),h+50,
                vx*9/10,vz*9/10,race.ticks,SOOT_PC};
            storm.jet_until=race.ticks+100;
        }
    }
}

static ROM_FN void terrain_tick(void);
static ROM_FN void marked_tick(void);
static ROM_FN void spectator_effects(void) {
    if ((!no_obstacles && !(race.ticks&1)) || storm.flash) hazard_tick();
    if (!(race.ticks&1) && loose_count) props_tick();
    if (PURSUIT && chase.last) marked_tick();
    rival_tyres(race.ticks%5);
    if (!(race.ticks&1) && race.ticks<last_boost_end) jet_tick();
    weather_tick();
}

static ROM_FN void fx_tick(void) {
    if (duel) rival_tyres(race.ticks%5);
    if (PURSUIT) marked_tick();
    if (race.ticks<storm.scrape_until && !(race.ticks&1)) scrape_tick();
    if (!(race.ticks&1) && (drive.active || (duel && race.ticks<last_boost_end))) jet_tick();
    terrain_tick();
    weather_tick();
    if (!player.speed || airborne || wrecked(0)) {
        storm.front_tick=storm.front_skid=storm.skid=0;
        return;
    }
    // 0x442d70. Ten PC updates are twenty physics ticks.
    if ((drive.brake && player.speed>Q20(2)) ||
        (throttle_held && player.speed< -Q20(2.0/3.6)))
        storm.brake_until=race.ticks+20;
    unsigned along=player.speed<0 ? 0u-player.speed : (unsigned)player.speed;
    if (!(race.ticks&1)) front_marks(along);
    unsigned m=chassis->material[2], k=m%10;
    unsigned across=player.lateral<0 ? 0u-player.lateral : (unsigned)player.lateral;
    if (m>=30 || k==6 || k==8 || (race.ticks>=storm.brake_until &&
        (along<=Q20(8.0/3.6) || across<=(along>>10)*424))) {
        storm.skid=0;
        return;
    }
    if (storm.skid!=k+1) {
        storm.skid=k+1;
        storm.skid_start=race.ticks;
    }
    if (race.ticks==storm.skid_start || !(race.ticks&1)) {
        int a=direction(),axle=current_car.wheel[2][0];
        int x=player.x/UNIT+((sin_turn(a+256)*axle)>>20);
        int z=player.z/UNIT+((sin_turn(a)*axle)>>20);
        mark_axle(0,x,z,a,k,race.ticks==storm.skid_start);
    }
}

static ARM_FN void speck(int x,int y,int c) {
    if ((unsigned)x>=(unsigned)cols || (unsigned)y>=(unsigned)rows) return;
    volatile uint16_t *p=back+120*y+(x>>1);
    *p=x&1 ? (*p&255)|(c<<8) : (*p&0xff00)|c;
}

static ROM_FN void streak(int x,int y,int u,int v,int ink) {
    int a=u-x,b=v-y,dx=a<0 ? -a:a,dy=b<0 ? -b:b;
    int e=dx-dy;
    if (dx+dy>40) return;
    for (;;) {
        speck(x,y,ink);
        if (x==u && y==v) break;
        int e2=2*e;
        if (e2> -dy) { e-=dy; x+=a<0 ? -1:1; }
        if (e2<dx) { e+=dx; y+=b<0 ? -1:1; }
    }
}

static int fx_depth;
static ARM_FN int fx_project(int x,int z,int h,int *sx,int *sy) {
    int dx=x-camera_x,dz=z-camera_z,y=height-h;
    if ((unsigned)(dx+1600)>3200 || (unsigned)(dz+1600)>3200) return 0;
    int u=(dx*rotation_x+dz*rotation_z)>>14;
    int v=(dz*rotation_x-dx*rotation_z)>>14;
    int depth=distance+((pitch_c*y-pitch_s*v)>>8);
    if (depth<300 || depth>2200) return 0;
    int k=(306<<8)/depth;
    int px=120+((u*k)>>8), py=80+(((pitch_s*y+pitch_c*v)*k)>>16);
    if ((unsigned)(px+36)>312 || (unsigned)(py+36)>232) return 0;
    fx_depth=depth;
    *sx=(px*modes[reduced].pa)>>8;
    *sy=(py*modes[reduced].pd)>>8;
    return k;
}

// Sum of the 0x3e1/1024 horizontal drag series in Q8. Vertical
// displacement follows v0=0x4cc and gravity=-0x99 in PC Q10 units.
static ROM_FN void draw_sparks(const uint8_t *ink) {
    static const uint16_t travel[15] __attribute__((section(".tracks")))={0,256,504,745,978,1205,1424,1637,1844,2044,2238,2426,2609,2786,2957};
    for (unsigned i=0;i<16 && i<storm.spark_head;i++) {
        const struct spark *p=sparks+((storm.spark_head-1-i)&15);
        unsigned t=(race.ticks-p->stamp)>>1;
        if (t>=15) break;
        if (p->owner ? (covered_cars&(1u<<(p->owner-1))) : window_used) continue;
        int x=p->x+((p->vx*travel[t])>>14),z=p->z+((p->vz*travel[t])>>14);
        int h=p->h+((t*(2*0x4cc+0x99-0x99*t))>>11);
        int u,v;
        if (!fx_project(x,z,h,&u,&v)) continue;
        int light=p->light-((t*0x266)>>10);
        speck(u,v,ink[light>=13 ? 2:light>=8 ? 1:0]);
        if (light>=8) speck(u+1,v,ink[light>=13 ? 1:0]);
    }
}

static ROM_FN void draw_pair(const struct tyre_puff *pair,unsigned age) {
    // Velocity halves on each PC update. Sum the geometric series in Q7.
    int drift=256-(256>>(age<9 ? age:9));
    for (int j=0;j<2;j++) {
        const struct tyre_puff *p=pair+j;
        int t=age,frame=t*p->rate>>10;
        if ((t+1)*p->rate>8192) continue;
        int x,y,k=fx_project(p->x+((p->vx*drift)>>13),
                             p->z+((p->vz*drift)>>13),p->h+t,&x,&y);
        if (!k) continue;
        int size=p->size+((p->grow*t)>>4);
        int area=k*size*cols;
        int mip=area<11200*180 ? 0:area<14900*180 ? FX_STRIDE:2*FX_STRIDE;
        stamp_fx(x,y,SKID_PC+mip+frame);
    }
}

static ROM_FN void rival_marks(const uint8_t *ink) {
    unsigned clouds=0;
    for (unsigned j=0;j<4 && j<storm.rival_head;j++) {
        const struct rival_trace *t=rival_traces+((storm.rival_head-1-j)&3);
        unsigned age=(race.ticks-t->stamp)>>1;
        if (age>=40) break;
        if (!rival_ground(t->owner) || (unsigned)(t->h-height+55)>110) continue;
        if (t->w) {
            int dx=sin_turn(t->a)*t->w>>20,dz=sin_turn(t->a+256)*t->w>>20;
            int du=sin_turn(t->b)*t->w>>20,dv=sin_turn(t->b+256)*t->w>>20;
            for (int side=-1;side<=1;side+=2) {
                int x,y,u,v;
                if (fx_project(t->x-side*dx,t->z+side*dz,t->h,&x,&y) &&
                    fx_project(t->u-side*du,t->v+side*dv,t->h,&u,&v))
                    streak(x,y,u,v,ink[4]);
            }
        }
        if (t->pair[0].rate && clouds<2) {
            draw_pair(t->pair,age);
            ++clouds;
        }
    }
}

static ROM_FN void draw_tyres(void) {
    for (unsigned f=0;f<2;f++) {
        unsigned n=storm.tyre_head[f];
        for (unsigned i=0;i<2 && i<n;i++) {
            const struct tyre_puff *pair=tyre_cloud[f][(n-1-i)&1];
            unsigned age=(race.ticks-pair->stamp)>>1;
            if (age>=40) break;
            if ((unsigned)(pair->h-height+55)>110) continue;
            draw_pair(pair,age);
        }
    }
}

static ROM_FN int tyre_marks(const uint8_t *ink) {
    int px[2][2],py[2][2],last[2]={0},lines=0;
    if (window_used || !storm.skid_head || race.ticks-tracks_fx[(storm.skid_head-1)&15].stamp>110) return 0;
    for (unsigned i=0;i<16 && i<storm.skid_head;i++) {
        const struct trace *t=tracks_fx+((storm.skid_head-i-1)&15);
        if (race.ticks-t->stamp>110) break;
        unsigned f=t->front;
        int x,y,k=fx_project(t->x,t->z,t->h,&x,&y);
        if (!k || t->h-height>55 || height-t->h>55) { last[f]=0; continue; }
        int a=t->angle-yaw;
        int w=-current_car.wheel[0][1];
        int dx=((-(sin_turn(a)>>10)*w*k)>>10)*modes[reduced].pa>>16;
        int dy=((((sin_turn(a+256)>>10)*w*k)>>10)*pitch_c>>8)*modes[reduced].pd>>16;
        for (int j=0;j<2;j++) {
            int u=x+(j ? dx:-dx),v=y+(j ? dy:-dy);
            if (last[f]) {
                streak(px[f][j],py[f][j],u,v,ink[4]);
                ++lines;
            }
            px[f][j]=u; py[f][j]=v;
        }
        last[f]=t->joined;
    }
    return lines;
}

static ROM_FN void draw_jets(int id) {
    unsigned n=storm.jet_head[id];
    if (!n || wrecked(id) || (PURSUIT && chase.last==id)) return;
    if (id) {
        const struct opponent *o=cars_on_track+id-1;
        if (!o->scale || o->lift || o->finish || (covered_cars&(1u<<(id-1)))) return;
    } else if (window_used || airborne) return;
    for (int j=5;j>=0;--j) {
        if (j<4 && ((unsigned)j>=n || (j==3 && reduced==HALF))) continue;
        const struct jet *p=jets[id]+(j<4 ? (int)((n-1-j)&3):j);
        unsigned age=(race.ticks-p->stamp)>>1;
        if (age>=(j<4 ? 26u:50u)) continue;
        int u,v,t=age;
        int k=fx_project(p->x+((p->vx*t)>>6),p->z+((p->vz*t)>>6),
                         p->h+(p->frame==EXHAUST_PC ? t/2:t),&u,&v);
        if (!k) continue;
        int f=p->frame,mip=fx_mip(k);
        if (f==EXHAUST_PC) f+=t*153>>10;
        else if (f==SOOT_PC) f+=4+((t*61)>>10);
        else if (t>=8 && mip<2*FX_STRIDE) mip+=FX_STRIDE;
        stamp_fx(u,v,f+mip);
    }
}

// REA 444890: fire shrinks for 14 updates, smoke grows for 25.
// Sample four flames and four smoke puffs, independent of display cadence.
// Keep the original owner for occlusion when the last two drivers swap.
static struct marked_puff { int16_t x,z,h,vx,vz,owner; unsigned stamp; } marked[8];

static ROM_FN int marked_visible(int id) {
    if (wrecked(id)) return 0;
    if (!id) return !FINISHED && !window_used && !airborne;
    const struct opponent *o=cars_on_track+id-1;
    return o->scale && !o->lift && !o->finish && !(covered_cars&(1u<<(id-1)));
}

static ROM_FN void marked_tick(void) {
    int id=chase.last;
    if (race.ticks<=100 || (race.ticks&1)) return;
    if (storm.fire_head) {
        const struct marked_puff *prev=marked+((storm.fire_head-1)&3);
        // At walking speed neighbouring flames cover the same pixels.
        if (prev->owner==id) {
            unsigned dt=race.ticks-prev->stamp;
            if (dt<8 || (dt<16 && (unsigned)(prev->vx+96)<192 &&
                        (unsigned)(prev->vz+96)<192)) return;
        }
    }
    int x,z,h,a,vx,vz,model;
    if (wrecked(id)) return;
    if (id) {
        const struct opponent *o=cars_on_track+id-1;
        if (o->lift || o->finish) return;
        x=o->x; z=o->z; h=o->h; a=o->angle; model=grid_model(id);
        vx=((sin_turn(a+256)>>10)*o->pace)>>12;
        vz=((sin_turn(a)>>10)*o->pace)>>12;
    } else {
        if (airborne) return;
        x=player.x/UNIT; z=player.z/UNIT; h=height; a=direction(); model=selected;
        vx=player.vx/(UNIT*18); vz=player.vz/(UNIT*18);
    }
    int c=sin_turn(a+256)>>10,s=sin_turn(a)>>10;
    for (int j=0;j<2;j++) {
        unsigned r=storm.fire_seed=storm.fire_seed*1664525u+1013904223u;
        if (j && (r>>31)) break;
        int d=car_boxes[model][0]+((r>>23)&255)*10/256;
        int spread=j ? 25:15,side=((int)((r>>15)&255)-128)*spread>>7;
        unsigned slot=j ? 4+(storm.soot_head++&3):storm.fire_head++&3;
        marked[slot]=(struct marked_puff){x+((c*d-s*side)>>10),z+((s*d+c*side)>>10),h,
            vx+(int)(r&63)-32,vz+(int)((r>>8)&63)-32,id,race.ticks};
    }
}

static ROM_FN void draw_marked(void) {
    unsigned hidden=0,checked=0;
    for (int i=7;i>=0;--i) {
        if ((unsigned)(i&3)>=(i>=4 ? storm.soot_head:storm.fire_head)) continue;
        const struct marked_puff *p=marked+i;
        unsigned age=(race.ticks-p->stamp)>>1;
        if (age>=(i>=4 ? 25u:14u)) continue;
        unsigned mask=1u<<p->owner;
        if (!(checked&mask)) {
            checked|=mask;
            if (!marked_visible(p->owner)) hidden|=mask;
        }
        if (hidden&mask) continue;
        int t=age,u,v;
        int k=fx_project(p->x+((p->vx*t)>>6),p->z+((p->vz*t)>>6),p->h+t,&u,&v);
        if (!k) continue;
        int size=i>=4 ? 150+4*t:250-6*t;
        int f=i>=4 ? SOOT_PC+((t*0x133)>>10):FIRE_PC+(t>>1);
        int area=k*size*cols;
        stamp_fx(u,v,f+(area<11200*200 ? 0:area<14900*200 ? FX_STRIDE:2*FX_STRIDE));
    }
}

static ROM_FN void police_lights(int x,int y,int angle,int id,int model,int scale) {
    if (model!=3) return;
    int a=angle-yaw;
    int dx=-(sin_turn(a+256)>>12),dy=-(sin_turn(a)>>12);
    int mip=scale>166 ? 0 : scale>126 ? FX_STRIDE:2*FX_STRIDE;
    int width=mip==0 ? 8 : mip==FX_STRIDE ? 10 : 12;
    unsigned clock=id ? (80+race.ticks-boosts[id].end)>>1 :
                        (unsigned)(10000-drive.charge)/250;
    int lit=clock&8,side=lit ? width/2:-width/2;
    stamp_fx(x+(dy*side>>8),y-(dx*side>>8)-4,
             POLICE_PC+mip+(lit ? 4:0)+((clock&7)>>1));
}

static ROM_FN int explosion(int x,int z,int h,unsigned age) {
    int u,v;
    if (age>=52) return 0;
    int k=fx_project(x,z,h,&u,&v);
    if (!k) return 0;
    int mip=fx_mip(k);
    // Wreck: original 26-step blast with secondary fire and drifting smoke.
    if (age>8) {
        int n=(int)age-8;
        stamp_fx(u-4-(n>>3),v-(n>>1),SOOT_PC+mip+frame_at(n,0x133));
        stamp_fx(u+5+(n>>3),v-(n>>2),FIRE_PC+mip+frame_at(n,0x200));
    }
    // Sample at 72 Hz between the 36 Hz PC steps to reach the last cel.
    stamp_fx(u,v,BOOM_PC+mip+((age*0x266)>>11));
    return 1;
}

#include "impact_fx.h"

// The high bit of a bucket head is free (at most 12288 triangles).
// Insert the small billboards ahead of their emitter. A nearer bridge or
// roof is then rasterized over the plume, just like over the locomotive.
static struct layer_fx { uint16_t link,frame; int16_t x,y; } layers_fx[16] SCENE_RAM;
static int layer_count;
static ROM_FN void enqueue_fx(struct sort_inputs *s,int x,int y,int frame) {
    if (layer_count>=16) return;
    int k=(fx_depth>>3)-6;
    if (k<s->first) s->first=k;
    if (k>s->last) s->last=k;
    layers_fx[layer_count]=(struct layer_fx){s->head[k],frame,x,y};
    s->head[k]=0x8000|layer_count++;
}
static ROM_FN int draw_scenery(int n) {
    do {
        const struct layer_fx *p=layers_fx+(n&15);
        if (p->frame>=WRECK_LAYER) impact_geometry(p->frame,p->x,p->y);
        else stamp_fx(p->x,p->y,p->frame);
        n=p->link;
    } while (n&0x8000);
    return n;
}

// Kinds 350..359 are placed in the level, independent of the visible meshes.
// For a moving stack, sample where it was at emission, not where it is now.
extern const unsigned smoke_map[7][1024];
// Seven puffs per burst, one every other step. Each lives 20 steps.
static ROM_FN int geyser_steam(struct sort_inputs *srt,const struct smoke_source *s,unsigned now,int drawn) {
    const struct vertex *p=smoke_path+s->start;
    unsigned t=(now+s->id)%55;
    for (int birth=41;birth<55;birth+=2) {
        unsigned age=(t+55-birth)%55;
        if (age>=20 || age>now) continue;
        int u,v,k=fx_project(p->x+(birth*37&31)-16,p->z+(birth*53&31)-16,
                             level->y-p->y+10*(int)age,&u,&v);
        if (!k || (unsigned)(u+8)>=(unsigned)(cols+16) ||
                  (unsigned)(v+8)>=(unsigned)(rows+16)) continue;
        enqueue_fx(srt,u,v,EXHAUST_PC+fx_mip(k)+(age*0x18f>>10));
        if (++drawn==(reduced==HALF ? 4:6)) break;
    }
    return drawn;
}

static ROM_FN int scenery_smoke(struct sort_inputs *srt,unsigned mask) {
    unsigned now=(race.ticks+after_finish)>>1;
    int drawn=0;
    while (mask) {
        const struct smoke_source *s=smoke_plc[circuit]+__builtin_ctz(mask);
        mask&=mask-1;
        unsigned kind=s->kind;
        int moving=s->count>1;
        // A stationary column can only rise. Cull it once, before
        // projecting its puffs. Steam (kind 3) also travels horizontally.
        if (!moving && kind!=3) {
            const struct vertex *p=smoke_path+s->start;
            int x=p->x-camera_x,z=p->z-camera_z,y=p->y-camera_y;
            int u=(x*rotation_x+z*rotation_z)>>14;
            int v=(z*rotation_x-x*rotation_z)>>14;
            int d=distance+((pitch_c*y-pitch_s*v)>>8);
            int h=(pitch_s*y+pitch_c*v)>>8;
            if (d<300 || 256*magnitude(u)>d*136 ||
                h*256 < -d*104 || h*256 > d*104+256*240) continue;
        }
        if (kind==10) {
            drawn=geyser_steam(srt,s,now,drawn);
            if (drawn==(reduced==HALF ? 4:6)) return drawn;
            continue;
        }
        unsigned t=now+s->id;
        unsigned step=moving ? 10 : kind>=8 ? 48:16;
        // Keep each puff's birth time fixed until its animation expires.
        unsigned age=moving ? t%10 : kind>=8 ? t%48 : t&15;
        int offset=moving ? (int)motion_frame(now,s->count):0;
        for (int i=0;i<(moving ? 4:3) && age<=now;i++,age+=step) {
            int frame=moving ? offset-(int)age:0;
            if (frame<0) frame+=s->count;
            if (frame<0) break;
            const struct vertex *p=smoke_path+s->start+frame;
            int rise=age*(kind==9 ? 3 : kind==8 ? 5:6)/2;
            int u,v;
            int k=fx_project(p->x,p->z-(kind==3 ? (int)age*7:0),
                             level->y-p->y+rise,&u,&v);
            if (!k || (unsigned)(u+8)>=(unsigned)(cols+16) ||
                      (unsigned)(v+8)>=(unsigned)(rows+16)) continue;
            unsigned speed=kind==9 ? 0x28 : kind==8 ? 0x35 : kind==3 ? 0x33:0xa3;
            int base=kind==9 || kind==1 ? SOOT_PC : kind==0 ? SKID_PC:EXHAUST_PC;
            int cel=(kind==3 ? 3:0)+((age*speed)>>10);
            if (cel>=8) continue;
            int j=(int)(((t-age)*13>>4)&3)-1;
            int mip=moving ? 2*FX_STRIDE:fx_mip(k);
            enqueue_fx(srt,u+j,v,base+mip+cel);
            if (++drawn==(reduced==HALF ? 4:6)) return drawn;
        }
    }
    return drawn;
}

// PC fx.c, type 302. One puff every two steps around the foot of the
// tornado, left behind as it moves. Draw one out of four.
static ROM_FN void twister_dust(struct sort_inputs *srt,unsigned now) {
    for (int i=0;i<16;i++) {
        const struct zone *q=&zones[circuit][i];
        if (q->type!=302) continue;
        const struct actor *a=actors+q->actor;
        for (unsigned age=now&7;age<30 && age<=now;age+=8) {
            unsigned birth=now-age,r=birth*2654435761u;
            const struct keyframe *k=motion+a->key+motion_frame(birth,a->count);
            int u,v;
            if (!fx_project(k->x+((r>>16)*150>>16)-75,k->z+((r&65535)*150>>16)-75,
                            level->y-k->y+(int)(3*age>>2),&u,&v)) continue;
            enqueue_fx(srt,u,v,SKID_PC+2*FX_STRIDE+(age*0x10f>>10));
        }
        return;
    }
}

// At most eight scenery effects, six hazards and one knockout in a frame.
static ROM_FN void queue_wreck(struct sort_inputs *s,int id,int x,int z,int h,unsigned age) {
    int u,v;
    if (age<120 && fx_project(x,z,h,&u,&v))
        enqueue_fx(s,u,v,(id+1)*WRECK_LAYER+age);
}

static ROM_FN void queue_impacts(struct sort_inputs *s,unsigned now) {
    for (int i=0;i<(duel ? 6:1);i++) {
        const struct impact *m=impacts+i;
        if (!m->hits) continue;
        if (m->kind==BOLT && !i) {
            unsigned age=now-flights[0].start;
            if (age<60) queue_wreck(s,0,m->x,m->z,m->h,age);
        } else if (m->kind==131) {
            unsigned age=now+SINK_TICKS-m->until;
            if (age<SPRAY_TICKS) queue_wreck(s,i,m->x,m->z,m->h,age);
        } else if (m->kind==110 || m->kind==300)
            queue_wreck(s,i,m->x,m->z,m->h,now+WRECK_TICKS-m->until);
    }
}

static ROM_FN void schedule_scenery(struct sort_inputs *s) {
    layer_count=0;
    if (!race.running || (RESULTS_DUE() && !TV_ACTIVE)) return;
    unsigned now=race.ticks+after_finish;
    if (now<storm.blast_until) queue_impacts(s,now);
    if (PURSUIT && chase.out>=0 && now-chase.stamp<120)
        queue_wreck(s,6,chase.x,chase.z,chase.h,now-chase.stamp);
    if (now<storm.parts_until) {
        int age=now+30-storm.parts_until;
        queue_wreck(s,CRASH_ID,storm.part_x+((storm.part_dx*(age>>1))>>8),
                    storm.part_z+((storm.part_dz*(age>>1))>>8),storm.part_h,age);
    }
    unsigned cx=(unsigned)(camera_x+16384)>>10,cz=(unsigned)(camera_z+16384)>>10;
    unsigned smoke=(cx|cz)<32 ? smoke_map[circuit][cz*32+cx]:0;
    if (smoke) scenery_smoke(s,smoke);
    if (circuit==6 && !no_obstacles) twister_dust(s,now>>1);
    for (int i=0;i<beacon_count;i++) {
        const struct beacon *b=beacons+i;
        int u,v,k=fx_project(b->x,b->z,b->h,&u,&v);
        if (k && magnitude(height-b->h)<85)
            enqueue_fx(s,u,v,BEACON_PC+fx_mip(k)+b->frame);
    }
}

// A modest brightness change keeps the gauge readable on a real LCD.
// Save the coefficient with the displayed frame, even in the three-page path.
static inline void weather_blend(int light) {
    REG16(0x04000050)=(1<<10)|(light ? (light>0 ? 0x94:0xd4) : 0);
    REG16(0x04000054)=light<0 ? -light:light;
}

static ROM_FN void precipitation(const uint8_t *ink) {
    int rain=circuit==2;
    unsigned t=race.ticks+after_finish;
    int count=storm.amount;
    if (FINISHED) count-=after_finish/4;
    if (count<=0) return;
    if (rain) storm.mix=storm.flash>=6 ? 6 : -(count*6/72);
    const uint32_t *rain_pixels=fx_pixels+fx_offsets[RAIN_PC];
    for (int i=0;i<count/2;i++) {
        unsigned r=i*2654435761u;
        int x=(((r+(rain ? -t:t)*0x01100000u)>>24)*cols)>>8;
        int y=((((r>>11)+t*(rain ? 13:3))&255)*rows)>>8;
        const uint32_t *sprite=rain ? rain_pixels :
            fx_pixels+fx_offsets[SNOW_PC+((i&3)==3 ? 2:i&1)];
        draw_fx(sprite,x-128,y-128,back,level->shade,cols,rows);
    }
    if (storm.flash && FIELD_LIVE) {
        int x,y;
        if (!fx_project(storm.bolt_x,storm.bolt_z,storm.bolt_h,&x,&y)) return;
        stamp_fx(x,y,BOLT_PC+(((t>>1)*5)&7));
        if (storm.flash>5) stamp_fx(x,y,BEACON_PC+FX_STRIDE+2);
        else stamp_fx(x,y-2,SOOT_PC+FX_STRIDE+6-storm.flash);
    }
}

// PC 0x444450. Two independent outlets, sampled every third 36 Hz step.
// Derive the random pair from time so weather and driving keep their seeds.
static inline unsigned exhaust_sides(unsigned group,unsigned kmh) {
    unsigned r=group*2654435761u+1013904223u;
    return ((r>>24)*160>kmh*256) | ((((r>>8)&255)*160>kmh*256)<<1);
}
static ROM_FN void exhaust_puff(int x,int y,int a,int k,unsigned velocity) {
    unsigned group=race.ticks/6;
    unsigned sides=exhaust_sides(group,velocity);
    if (!sides) return;
    int d=(-car_boxes[8][0]*(k>166 ? 8:k>126 ? 10:12)+28)/56;
    x-=(sin_turn(a+256)>>12)*d>>8;
    y-=(sin_turn(a)>>12)*d>>8;
    int age=race.ticks%6;
    int sx=sin_turn(a)>>18,sy=sin_turn(a+256)>>18;
    int frame=EXHAUST_PC+2*FX_STRIDE+age;
    if (sides&1) stamp_fx(x-sx,y+sy-age/2,frame);
    if (sides&2) stamp_fx(x+sx,y-sy-age/2,frame);
}

// PC 433f90, 4338d0, 4333e0. Keep particle origins in world space.
// Eight slots shared by spray and dust. Q6 velocities in world units per
// PC step. A separate random stream keeps the weather and race intact.
enum { TRAIL_DUST, LAND_DUST, WHEEL_SPRAY };
static struct plume {
    int x,z,h;
    int16_t vx,vz,vy;
    uint8_t kind,age,size,grow;
} plumes[8];

static ROM_FN void terrain_tick(void) {
    unsigned landed=flights[0].landed;
    // The probes still hold the takeoff materials on the contact tick.
    int landing=landed && race.ticks-landed==1;
    if (race.ticks&1 && !landing) return;
    if (race.ticks>=storm.plume_until) storm.plume_head=0;
    if (!(race.ticks&1) && storm.plume_head) {
        for (unsigned i=0;i<8 && i<storm.plume_head;i++) {
            struct plume *p=plumes+i;
            if (p->age>=100) continue;
            p->x+=p->vx; p->z+=p->vz; p->h+=p->vy;
            if (p->kind==WHEEL_SPRAY) {
                p->vx=p->vx*983/1024; p->vz=p->vz*983/1024;
                p->vy-=10;
            }
            ++p->age;
        }
    }
    if (airborne || wrecked(0) || (landed && race.ticks==landed)) return;
    const int *mat=chassis->material;
    unsigned rear=(unsigned)mat[2]<40 ? mat[2]:mat[3];
    unsigned kind=rear<30 ? rear%10:10;
    landing=landing && (kind==1 || kind==3 || kind==4);
    unsigned v=0,wet=0,trail=0;
    int wheel=(race.ticks>>1)&3;
    int surface=mat[wheel];
    int water_contact=surface==6 || surface==16 || surface==26;
    if (!landing && kind!=4 && !water_contact) return;
    v=kmh(player.speed);
    if (!(race.ticks&1) && !lift && v>5) {
        if (kind==4 && v>20) {
            unsigned r=storm.plume_seed=storm.plume_seed*1664525u+1013904223u;
            trail=(r>>16)*70000ull<((uint64_t)v*v<<16);
        }
        // Stagger the pairs so a full puddle costs two new drops per step.
        wet=water_contact ? 1u<<wheel:0;
    }
    if (!(wet || landing || trail)) return;
    int a=direction(),c=sin_turn(a+256)>>10,s=sin_turn(a)>>10;
    int x=player.x/UNIT,z=player.z/UNIT;
    for (int j=0;j<5;j++) {
        int water=wet&(1u<<j);
        if (j==4 ? !trail : !(landing || water)) continue;
        int dx=current_car.wheel[j==4 ? 2:j][0];
        int dz=j==4 ? 0:current_car.wheel[j][1];
        for (int n=0;n<1+!!water;n++) {
            unsigned r=storm.plume_seed=storm.plume_seed*1664525u+1013904223u;
            struct plume *p=plumes+(storm.plume_head++&7);
            p->x=x*64+((dx*c-dz*s)>>4);
            p->z=z*64+((dx*s+dz*c)>>4);
            p->h=height*64; p->age=0;
            if (water) {
                // 2/7 of the car's displacement in 1/36 s, plus jitter.
                p->kind=WHEEL_SPRAY;
                p->vx=player.vx/(UNIT*63/2)+((int)(r>>24)-128);
                p->vz=player.vz/(UNIT*63/2)+((int)((r>>16)&255)-128);
                p->vy=64+v*64/15;
            } else {
                p->kind=j==4 ? TRAIL_DUST:LAND_DUST;
                p->vx=j==4 ? 0:(int)(r>>25)-64;
                p->vz=j==4 ? 0:(int)((r>>18)&127)-64;
                p->vy=j==4 ? 32+((r>>12)&31):64;
                p->size=j==4 ? 150+((r>>5)&127):50+((r>>5)&31);
                p->grow=j==4 ? (v*v/8000)+(r&1):2+(r&1);
            }
            storm.plume_until=race.ticks+200;
        }
    }
}

static ROM_FN void terrain_fx(void) {
    for (unsigned i=0;i<8 && i<storm.plume_head;i++) {
        const struct plume *p=plumes+i;
        unsigned t=p->age;
        if (t>=(p->kind==TRAIL_DUST ? 100:p->kind==LAND_DUST ? 40:60)) continue;
        int u,v,k=fx_project(p->x>>6,p->z>>6,p->h>>6,&u,&v);
        if (!k) continue;
        if (p->kind==WHEEL_SPRAY) {
            int side=(i&1) ? 1:-1;
            speck(u,v,fx_ink[circuit][2]);
            speck(u+side,v+1+(t&1),fx_ink[circuit][5]);
        } else {
            unsigned frame=p->kind==TRAIL_DUST ? 2+((t*61)>>10):(t*204)>>10;
            int mip=fx_mip(k*(p->size+t*p->grow)/180);
            stamp_fx(u,v,SKID_PC+mip+frame);
        }
    }
}

// PC 432bb0. A 36 Hz sprite orbit shrinks from 250 to 50 world units.
static ROM_FN void recovery_halo(int x,int y,unsigned age) {
    int radius=age<50 ? 250-4*(int)age:50;
    int r=radius*cols/distance;
    for (int j=0;j<4;j++) {
        int a=age*9+j*256;
        int b=age*5+j*256+96;
        stamp_fx(x+((sin_turn(a)>>12)*r>>8),
                 y+((sin_turn(a+256)>>12)*r>>9)-((sin_turn(b)>>12)*r>>9),
                 SPARK_PC+FX_STRIDE);
    }
}

static ROM_FN void race_effects(void) {
    const uint8_t *ink=fx_ink[circuit];
    volatile int *out=(volatile int *)0x02000240;
    storm.mix=0;
    if (!race.running || (RESULTS_DUE() && !TV_ACTIVE)) {
        for (int j=0;j<6;j++) out[j]=0;
        return;
    }
    if (!FINISHED && storm.spark_head && race.ticks<storm.scrape_until) draw_sparks(ink);
    if (!window_used && duel && FIELD_LIVE && race.ticks<storm.rival_until) rival_marks(ink);
    int impact=race.ticks+after_finish<storm.blast_until;
    if (!window_used && !FINISHED && !wrecked(0)) {
        int u=screen_x*3*modes[reduced].pa>>9,v=screen_y*3*modes[reduced].pd>>9;
        if (race.ticks<storm.halo_until) recovery_halo(u,v,race.ticks+64-storm.halo_until);
        if (race.ticks<storm.plume_until) terrain_fx();
        if (race.ticks<storm.tyre_until) draw_tyres();
    }
    if (!airborne && !drive.active && !impact && !window_used && !FINISHED &&
        selected==8 && speed<160 && throttle_held && !drive.brake && drive.gear)
        exhaust_puff(screen_x*3*modes[reduced].pa>>9,screen_y*3*modes[reduced].pd>>9,
                     direction()-yaw,distance*24/cols,speed);
    if (duel && exhaust_driver && FIELD_LIVE) {
        int id=exhaust_driver;
        const struct opponent *o=cars_on_track+id-1;
        if (o->scale && o->pace>0 && o->pace<3414 && !o->lift && !o->finish &&
            race.ticks>=boosts[id].end && !(covered_cars&(1u<<(id-1))) &&
            !wrecked(id) && !(PURSUIT && chase.last==id))
            exhaust_puff(o->screen_x*modes[reduced].pa>>8,o->screen_y*modes[reduced].pd>>8,
                         o->angle-yaw,o->scale*143/cols,o->pace*3/64);
    }
    int cpu_turbo=duel && FIELD_LIVE && race.ticks<last_boost_end;
    int smoke=FIELD_LIVE && race.ticks<storm.jet_until;
    if (!smoke && !cpu_turbo && !PURSUIT && !drive.active && !impact && !storm.amount &&
        (!storm.skid_head || race.ticks-tracks_fx[(storm.skid_head-1)&15].stamp>110)) {
        for (int j=0;j<6;j++) out[j]=0;
        return;
    }
    int x=(screen_x*3*modes[reduced].pa)>>9,y=(screen_y*3*modes[reduced].pd)>>9;
    int turbo=drive.active && !airborne && !window_used && !FINISHED;
    int flame=0,blast=0;
    out[5]=storm.skid_head ? tyre_marks(ink):0;
    if (smoke) for (int id=duel ? 5:0;id>=(FINISHED ? 1:0);--id) draw_jets(id);
    if (turbo && !wrecked(0)) police_lights(x,y,direction(),0,selected,distance*24/cols);
    if (cpu_turbo) for (int id=1;id<=5;id++) {
        const struct opponent *o=cars_on_track+id-1;
        if (race.ticks>=boosts[id].end || !o->scale || o->lift || o->finish ||
            (covered_cars&(1u<<(id-1))) || wrecked(id) || (PURSUIT && chase.last==id)) continue;
        police_lights(o->screen_x*modes[reduced].pa>>8,o->screen_y*modes[reduced].pd>>8,
              o->angle,id,grid_model(id),o->scale*143/cols);
    }
    if (PURSUIT && FIELD_LIVE && race.ticks>100) {
        draw_marked();
        flame=marked_visible(chase.last);
    }
    if (PURSUIT && chase.out>=0)
        blast=explosion(chase.x,chase.z,chase.h,race.ticks+after_finish-chase.stamp);
    if (impact) for (int i=0;i<(duel ? 6 : 1);i++) {
        struct impact *m=impacts+i;
        if (!m->hits) continue;
        if ((m->kind==131 || m->kind==110 || m->kind==300 || m->kind==304) && !i) {
            int left=(int)m->until-(int)(race.ticks+after_finish);
            if ((m->kind==110 || m->kind==300) && (unsigned)(SINK_TICKS-left)<52)
                blast|=explosion(m->x,m->z,m->h,SINK_TICKS-left);
            if (left>0 && left<=40 && !window_used && race.ticks>=storm.halo_until)
                recovery_halo(x,y,40-left);
            continue;
        }
        if (m->kind!=300) continue;
        unsigned age=race.ticks+after_finish+WRECK_TICKS-m->until;
        if (age<52) blast|=explosion(m->x,m->z,m->h,age);
    }
    if (storm.amount) precipitation(ink);
    out[0]=storm.amount; out[1]=storm.flash;
    out[2]=turbo; out[3]=flame; out[4]=blast;
}
