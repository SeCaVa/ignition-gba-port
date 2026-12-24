#pragma once
// One pending mono cue per frame. A crush takes priority over landing.
static ROM_FN void crush_sound(int x,int z) {
    int dx=x-player.x/UNIT,dz=z-player.z/UNIT;
    if ((unsigned)(dx+480)<960 && (unsigned)(dz+480)<960 &&
        dx*dx+dz*dz<480*480) storm.touchdown=2;
}

// The recovery hop has its own cue, COLL/07, within the same range.
static ROM_FN void spring_sound(int x,int z) {
    int dx=x-player.x/UNIT,dz=z-player.z/UNIT;
    if ((unsigned)(dx+480)<960 && (unsigned)(dz+480)<960 &&
        dx*dx+dz*dz<480*480) storm.spring=1;
}

static ROM_FN void flatten_car(int id) {
    struct impact *m=impacts+id;
    // Weather owns the impact slot until the flip or drift ends.
    if (folded(id)) return;
    if (id ? flights[id].mode==WEATHER_AIR : airborne==LOFTED && !hopping()) {
        flights[id].crush_until=race.ticks+199;
        ++m->hits;
        crush_sound(id ? cars_on_track[id-1].x:player.x/UNIT,
                    id ? cars_on_track[id-1].z:player.z/UNIT);
        return;
    }
    if (m->until>race.ticks) return;
    const struct opponent *o=id ? cars_on_track+id-1:0;
    m->x=o ? o->x:player.x/UNIT;
    m->z=o ? o->z:player.z/UNIT;
    m->h=o ? o->h:height;
    m->kind=303;
    m->until=race.ticks+199; // PC counter 1..200, one per 72 Hz half step
    m->immune=m->until;
    ++m->hits;
    crush_sound(m->x,m->z);
}

static ROM_FN void finish_weather(int id) {
    struct impact *m=impacts+id;
    unsigned until=flights[id].crush_until;
    if (until>race.ticks) {
        m->kind=303;
        m->immune=m->until=until;
    } else {
        m->until=race.ticks;
        m->immune=race.ticks+8;
    }
    flights[id].crush_until=0;
}

// PC visits the smaller index first. Equal vy flattens the larger index.
static inline int underneath(int a,int b,int va,int vb) {
    return va==vb ? (a>b ? a:b) : (va<vb ? a:b);
}

// PC collide_pair: positive vy is down. Sample the last descending
// segment before the rebound, against cars already on this deck.
static ROM_FN void landing_contact(int id,int down10) {
    if (!duel || down10<=0 || folded(id)) return;
    const struct opponent *car=id ? cars_on_track+id-1:0;
    int x=car ? car->x:player.x/UNIT,z=car ? car->z:player.z/UNIT,h=car ? car->h:height;
    for (int j=0;j<DRIVERS;j++) {
        if (j==id) continue;
        const struct opponent *o=j ? cars_on_track+j-1:0;
        if (o ? (o->lift || (o->finish && !crossed_line(o)) ||
                 (flights[j].mode && flights[j].mode!=REJOIN)) : (airborne || FINISHED)) continue;
        int dx=x-(o ? o->x:player.x/UNIT),dz=z-(o ? o->z:player.z/UNIT);
        if ((unsigned)(dx+24)<49 && (unsigned)(dz+24)<49 &&
            (unsigned)(h-(o ? o->h:height)+69)<139 && !folded(j)) {
            int other=flights[j].landed==race.ticks ? flights[j].down10:0;
            int victim=underneath(id,j,down10,other);
            flatten_car(victim);
            if (victim==id) break;
        }
    }
}

// IGN_WIN 0x423aa0, 0x422680. Positive 'up' here means rising. Positions
// in the rebound are relative to the contact plane, in 1/50 world units.
// The PC clears its airborne flag on contact: steering is live again even
// during the small rebound. Only the first contact triggers landing audio.
static ROM_FN void land_body(int id,int down10) {
    landing_contact(id,down10);
    struct flight *f=flights+id;
    f->bounce=0;
    f->speed50=down10>80 ? (down10>750 ? 750:down10):0;
    f->landed=race.ticks;
    f->down10=down10;
    // 423aa0 updates vy before 422680 plays COLL/09. At <= 8 it halves
    // the descent, otherwise it reverses one fifth. Use fiftieths of a unit.
    if (storm.touchdown==2 || (id && storm.touchdown==3)) return;
    int fall50=down10>80 ? f->speed50:0;
    unsigned volume=4096+(down10>80 ? fall50*8192/50 :
                         (down10<0 ? -down10:down10)*8192/20);
    if (volume>65536) volume=65536;
    unsigned gain=(volume*768+32768)>>16;
    if (id) {
        const struct opponent *car=cars_on_track+id-1;
        int dx=car->x-player.x/UNIT,dz=car->z-player.z/UNIT;
        if ((unsigned)(dx+480)>=960 || (unsigned)(dz+480)>=960 ||
            dx*dx+dz*dz>=480*480) return;
        gain=gain*distance_gain(dx*dx+dz*dz)/1500;
        if (storm.touchdown && gain<=storm.land_gain) return;
    }
    storm.touchdown=id ? 1:3;
    storm.land_gain=gain;
}

static ROM_FN int bounce_step(struct flight *f) {
    f->speed50-=10;
    f->bounce+=f->speed50;
    if (f->bounce<=0) {
        f->bounce=f->speed50=0;
        return 0;
    }
    // 190 screen units per world unit at unit depth, as in weather_flight.
    int px=(f->bounce*38+distance*5)/(distance*10);
    return px>66 ? 66:px;
}

// PC unsquash gives a rival on the ground the same hop as the player.
static ROM_FN void spring_back(int id) {
    struct flight *f=flights+id;
    if (impacts[id].until==race.ticks) {
        f->speed50=300;
        spring_sound(rival.x,rival.z);
    }
    if (f->speed50 || f->bounce) rival.lift=bounce_step(f);
}

// For gaps the crossing time and both deck heights are known. With
// a=0.2 and semi-implicit Euler, the closing speed is H/n + (n-1)/10.
static ROM_FN int ramp_descent(int drop,int ticks) {
    return ticks>0 ? (10*drop)/ticks+ticks-1:0;
}

// A 0.2-unit acceleration yields n*n/40 units above the chord at midair.
// Scale the whole arc to fit the screen instead of clipping the apex.
static ROM_FN int ramp_peak(int ticks) {
    if (ticks>=256) return 66;
    int peak=ticks*ticks*19/(distance*4);
    return peak<1 ? 1:peak>66 ? 66:peak;
}

// World-space trajectory in tenths. Sprite lift saturates at 66 pixels
// and is unsuitable for resolving cars on different decks.
static int cpu_curve[6];
static ROM_FN int flight_height(int id,int *down) {
    const struct flight *f=flights+id;
    if (id ? f->mode==WEATHER_AIR : airborne==LOFTED) {
        *down=-f->up;
        return f->y;
    }
    int t=race.ticks-f->takeoff,n=f->duration;
    int h=id ? cars_on_track[id-1].h:height;
    if (id && t>=n && f->mode==GAP_AIR && f->deck) {
        *down=-f->up;
        return f->y;
    }
    if (!id && airborne==1) return player_air_y(down);
    if (t>n) t=n;
    int end=id ? road_node(id,f->end)->h:f->end;
    if (id && f->mode==GAP_AIR) {
        *down=curve_down(cpu_curve[id],f->origin-end,t,n);
        return 10*h+curve_height(cpu_curve[id],t,n);
    }
    *down=ramp_descent(f->origin-end,n)-2*(n-t);
    return 10*h+t*(n-t);
}

// The race solver uses Q20 velocities, while a grounded CPU follows
// the line in Q8. Convert only at the contact, after the hull test.
static ROM_FN int64_t air_speed(int id,int nx,int nz,int arm,struct motion *m) {
    if (id && !(flying_cpu&(1u<<id))) {
        struct opponent *o=cars_on_track+id-1;
        return contact_speed(id,o,o->angle-(yaw_cpu[id].angle>>8),nx,nz,arm,m);
    }
    const struct body *p=id ? &flights[id].body:&player;
    return body_motion(p,nx,nz,arm);
}

// 40ec20. Separate each body by a quarter metre on the common normal.
// An airborne body may pass over water. Only ground motion needs a deck.
static unsigned air_impulse;
static ROM_FN void air_push(int id,int nx,int nz,int arm,int dv,const struct motion *m) {
    struct opponent *o=id ? cars_on_track+id-1:0;
    if (id && !(flying_cpu&(1u<<id))) {
        deflect(id,o,*m,arm,dv);
        return;
    }
    struct body *p=id ? &flights[id].body:&player;
    int mass=id ? models[field_models[id]].mass:current_car.mass;
    int kick=body_kick(dv,mass,arm);
    p->vx+=kick*nx*4;
    p->vz+=kick*nz*4;
    p->yaw_rate+=(int)((int64_t)kick*mass*(arm*UNIT/512)/250);
    int x=p->x+nx*16,z=p->z+nz*16;
    if (!id && !airborne) {
        int h;
        int mat=ground_at(level->track,level->x+x/UNIT,height+50,level->z+z/UNIT,&h);
        if ((unsigned)mat>=80 || (unsigned)(h-height+95)>190) return;
    }
    p->x=x;
    p->z=z;
    if (o) {
        air_impulse|=1u<<id;
        o->x=x/UNIT;
        o->z=z/UNIT;
        // Project both components after impact, including pre-existing
        // drift. The chassis can have rotated since the previous contact.
        int pace=(wall_mul(sin_turn(o->angle+256),p->vx)
                 +wall_mul(sin_turn(o->angle),p->vz))/13554;
        o->pace=pace<0 ? 0:pace>MAX_PACE ? MAX_PACE:pace;
    }
}

static ROM_FN void air_hit(int i,int j,int dx,int dz,int h) {
    struct opponent *b=cars_on_track+j-1;
    int ma=i ? field_models[i]:selected,mb=field_models[j];
    int angle=i ? cars_on_track[i-1].angle:direction();
    struct bump hit;
    if (!hulls(dx,dz,ma,mb,angle,b->angle,&hit)) return;
    struct motion a_motion,b_motion;
    int closing=closing_speed(air_speed(i,hit.x,hit.z,hit.arm_a,&a_motion)
               +air_speed(j,-hit.x,-hit.z,hit.arm_b,&b_motion));
    if (closing>=0) return;
    crunch(i,i ? cars_on_track+i-1:0,j,b,h,&hit,-closing);
    int m=models[mb].mass;
    int dv=(-closing)*m/(models[ma].mass+m);
    air_push(i,hit.x,hit.z,hit.arm_a,dv,&a_motion);
    air_push(j,-hit.x,-hit.z,hit.arm_b,-closing-dv,&b_motion);
    // Count contacts within the local sound range.
    if (!i || ((unsigned)(b->x-player.x/UNIT+600)<1200 &&
               (unsigned)(b->z-player.z/UNIT+600)<1200)) ++b->contacts;
}

static ROM_FN void airborne_pairs(void) {
    unsigned mask=flying_cpu | (airborne==1 || airborne==LOFTED);
    if (!mask) return;
    for (int i=0;i<DRIVERS-1;i++) {
        unsigned others=mask&(1u<<i) ? 63u:mask;
        if (!(others>>(i+1))) continue;
        const struct opponent *a=i ? cars_on_track+i-1:0;
        if (!(mask&(1u<<i)) && (a ? (a->lift || a->finish || flights[i].mode)
                                      : (airborne || lift))) continue;
        if (folded(i) || wrecked(i)) continue;
        for (int j=i+1;j<DRIVERS;j++) {
            if (!(others&(1u<<j))) continue;
            const struct opponent *o=cars_on_track+j-1;
            int dx=(a ? a->x:player.x/UNIT)-o->x;
            int dz=(a ? a->z:player.z/UNIT)-o->z;
            if ((unsigned)(dx+174)>348 || (unsigned)(dz+174)>348) continue;
            if (!(mask&(1u<<j)) && (o->lift || o->finish || flights[j].mode)) continue;
            if (folded(j) || wrecked(j)) continue;
            int va=0,vb=0;
            int ha=mask&(1u<<i) ? flight_height(i,&va):10*(a ? a->h:height);
            int hb=mask&(1u<<j) ? flight_height(j,&vb):10*o->h;
            if ((unsigned)(ha-hb+699)>=1399) continue;
            int victim=-1;
            if ((unsigned)(dx+24)<49 && (unsigned)(dz+24)<49) {
                victim=underneath(i,j,va,vb);
                flatten_car(victim);
            }
            air_hit(i,j,dx,dz,(ha+hb)/20);
            if (victim==i) break;
        }
    }
}

static unsigned clear_air_cell[6];
static struct patch approach_patch[6];
static int jump_base[6];
// Sample the same tyres one step apart, independent of sprite visibility.
// The driving line already slopes toward the far deck at the first air node.
static ROM_FN int cpu_peak(int id,const struct opponent *car,int speed) {
    struct flight *f=flights+id;
    const int8_t *box=car_boxes[grid_model(id)];
    int limit=100+kmh(speed)/2;
    int scale=1024+(kmh(speed)*1024+110)/220;
    int c=sin_turn(car->angle+256)>>8,s=sin_turn(car->angle)>>8;
    int dx=f->body.vx/1152/UNIT,dz=f->body.vz/1152/UNIT;
    int total=0,count=0;
    for (int k=0;k<4;k++) {
        int a=box[k>>1],d=box[k==0 || k==3 ? 2:3];
        int x=level->x+car->x+(((a*c-d*s)*scale)>>22);
        int z=level->z+car->z+(((a*s+d*c)*scale)>>22);
        struct patch cache={0};
        int h,prev;
        if ((unsigned)road_probe(level->track,x,car->h+50,z,&h,&cache)>=30 ||
            (unsigned)road_probe(level->track,x-dx,car->h+50,z-dz,&prev,&cache)>=30)
            continue;
        if (magnitude(h-car->h*256)>limit*256 || magnitude(prev-car->h*256)>limit*256) continue;
        total+=h-prev;
        count++;
    }
    cpu_curve[id]=1024;
    if (!count) return ramp_peak(f->duration);
    int up=wheel_impulse(speed,total*4/count);
    return fitted_peak(cpu_curve+id,up,f->origin-road_node(id,f->end)->h,f->duration);
}

static ROM_FN void takeoff(int id,struct opponent *car,int mode) {
    air_impulse&=~(1u<<id);
    struct flight *f=flights+id;
    const struct driving_line *line=level->line;
    unsigned idx=car->phase>>13;
    f->mode=mode;
    f->pending_piece=0;
    f->takeoff=race.ticks;
    f->speed50=f->bounce=0;
    f->origin=car->h;
    int a=car->angle;
    if (mode==GAP_AIR) {
        // The far deck determines the duration, never the heading.
        unsigned last=idx+1;
        while (last<line->count && road_node(id,last)->lift) ++last;
        if (last>=line->count || last<=idx+1 || car->pace<=0) {
            f->mode=0;
            return;
        }
        f->deck=0;
        clear_air_cell[id]=~0u;
        approach_patch[id]=(struct patch){0};
        f->end=last;
        jump_base[id]=-1;
        if (!forks_cpu[id].road) {
            for (unsigned j=0;j<sizeof jump_zones/sizeof *jump_zones;j++) {
                const struct jump_zone *zone=jump_zones+j;
                if (zone->stage==circuit && idx>=zone->first && last<=zone->last) {
                    jump_base[id]=zone->base+idx-zone->first;
                    break;
                }
            }
        }
        unsigned step=road_step(id,car->pace);
        if (!step) { f->mode=0; return; }
        f->duration=((last<<13)-car->phase+step-1)/step;

        f->spin=0;
    } else {
        int road=car->h;
        int mat=ground_at(level->track,level->x+car->x,road+50,level->z+car->z,&road);
        f->deck=(unsigned)(mat-10)<10;
        if ((unsigned)mat<30 && road>car->h) f->y=road*10;
    }
    // pace is Q8 world units per tick. The fixed solver uses Q16 metres
    // and Q20 m/s. Do not feed the steering controller while in the air.
    int v=car->pace*(UNIT*72/16);
    f->body=(struct body){.x=car->x*UNIT,.z=car->z*UNIT,
        .heading=(a&1023)*6434,.yaw_rate=f->spin,
        .vx=(int)(((int64_t)v*sin_turn(a+256))>>20),
        .vz=(int)(((int64_t)v*sin_turn(a))>>20)};
    // Chassis heading and direction of travel diverge during a skid.
    // Preserve the road-frame velocity before advance_field clears it.
    if ((turning_cpu|sliding_cpu)&(1u<<id)) {
        const struct yaw_state *y=yaw_cpu+id;
        int road=(a-(y->angle>>8))&1023;
        int c=sin_turn(road+256),s=sin_turn(road);
        int side=y->velocity*847;
        f->body.vx=wall_mul(c,v)-wall_mul(s,side);
        f->body.vz=wall_mul(s,v)+wall_mul(c,side);
        if (!f->spin) f->body.yaw_rate=y->rate*1810;
        air_impulse|=1u<<id;
    }
    if (mode==GAP_AIR) f->peak=cpu_peak(id,car,v);
    car->lift=1;
}

// Keep the chassis heading separate from its direction of travel, as
// in PC update_motion. Ground AI uses the tangent of the driving line.
static ROM_FN void landing_motion(int id,struct opponent *car,int heading) {
    unsigned bit=1u<<id;
    air_impulse&=~bit;
    if (folded(id)) return;
    const struct body *b=&flights[id].body;
    struct yaw_state *y=yaw_cpu+id;
    int c=sin_turn(heading+256),s=sin_turn(heading);
    int pace=(wall_mul(c,b->vx)+wall_mul(s,b->vz))/13554;
    int side=(wall_mul(c,b->vz)-wall_mul(s,b->vx))/847;
    car->pace=pace<0 ? 0:pace>MAX_PACE ? MAX_PACE:pace;
    y->velocity=bounded(side,49152);
    y->rate=bounded(b->yaw_rate/1810,4608);
    y->angle=(((car->angle-heading+512)&1023)-512)*256;
    y->frac=y->remainder=0;
    if (y->rate || y->angle) turning_cpu|=bit;
    if (y->velocity) sliding_cpu|=bit;
    if (side>12288 || side< -12288) {
        pushed_cpu|=bit;
        outside_cpu[id]=0;
    }
}

// PC contact.c keeps the previous segment until corners 0 and 1 agree
// and the last probe is present. A nearby loop is not a valid shortcut.
static ROM_FN int rejoin_piece(int id,const struct opponent *car,int previous,int target) {
    if (previous==target) return previous;
    int c=sin_turn(car->angle+256)>>8,s=sin_turn(car->angle)>>8;
    int scale=1024+(kmh(car->pace*13554)*1024+110)/220;
    const int8_t *box=car_boxes[grid_model(id)];
    int key=-1;
    for (int k=0;k<3;k++) {
        int a=box[k==2],d=box[2+(k==1)];
        int x=level->x+car->x+(((a*c-d*s)*scale)>>22);
        int z=level->z+car->z+(((a*s+d*c)*scale)>>22);
        if (k==2) return material_at(level->track,x,car->h+50,z)<0 ? previous:target;
        int raw;
        int mat=road_at(level->track,x,car->h+50,z,0,&raw);
        if ((unsigned)mat>=100 || (unsigned)raw>=65535) return previous;
        if (!k) {
            key=raw&2047;
            if (lap_segment(key)!=target) return previous;
        } else if ((raw&2047)!=key) return previous;
    }
    return previous;
}

static ROM_FN void return_to_road(int id,struct opponent *car,unsigned index) {
    struct flight *f=flights+id;
    const struct driving_line *line=level->line;
    const struct drive_node *p=road_node(id,index);
    // Keep both the real touchdown position and the entry direction.
    // Reacquire the local lane only after contact. Never jump across the
    // lap boundary when projecting a landing onto the sampled line.
    int dx=car->x-p->x,dz=car->z-p->z;
    int c=sin_turn(p->heading+256)>>6,s=sin_turn(p->heading)>>6;
    int offset=(dz*c-dx*s)>>14;
    if (offset<p->left) offset=p->left;
    if (offset>p->right) offset=p->right;
    car->offset=car->lane=offset;
    unsigned phase=index<<13;
    int along=(dx*c+dz*s)>>14;
    if (along>0 && index+1<line->count) phase+=(along>31 ? 31:along)*256;
    if (phase>car->phase) car->phase=phase;
    int target=road_node(id,car->phase>>13)->piece;
    car->piece=f->mode==GAP_AIR ? rejoin_piece(id,car,car->piece,target):target;
    car->lift=0;
    if (f->mode==WEATHER_AIR) {
        finish_weather(id);
    }
    if (air_impulse&(1u<<id)) {
        unsigned i=car->phase>>13;
        int heading=road_node(id,i)->heading;
        if (i+1<line->count) {
            int delta=((road_node(id,i+1)->heading-heading+512)&1023)-512;
            heading=(heading+((delta*(int)(car->phase&8191))>>13))&1023;
        }
        landing_motion(id,car,heading);
    }
    f->mode=REJOIN;
}

// One bounded search at touchdown, never a global nearest-road lookup.
// Include height so crossing an underpass cannot award the bridge above it.
static ROM_FN unsigned landing_node(int id,struct opponent *car,unsigned ticks) {
    const struct driving_line *line=level->line;
    unsigned first=car->phase>>13,best=first;
    unsigned last=first+((ticks*road_step(id,car->pace))>>13)+2;
    // A confirmed airborne crossing allows a local search past node zero.
    // A jump beside the finish without that contact must still stop short.
    if (last>=line->count && !(nose_over&(1u<<id))) last=line->count-1;
    if (last>=2u*line->count) last=2u*line->count-1;
    unsigned cost=~0u;
    for (unsigned j=first;j<=last;j++) {
        const struct drive_node *p=j<line->count ? road_node(id,j):line->node+(j-line->count);
        int dx=car->x-p->x,dz=car->z-p->z,dy=car->h-p->h;
        if ((unsigned)(dx+3500)>7000 || (unsigned)(dz+3500)>7000 ||
            (unsigned)(dy+3500)>7000) continue;
        unsigned d=dx*dx+dz*dz+4*dy*dy;
        if (d<cost) { cost=d; best=j; }
    }
    if (best>=line->count) {
        best-=line->count;
        car->phase=0;
        if (PURSUIT) ++car->completed;
        nose_over&=~(1u<<id);
        choose_road(id,0,0);
    }
    return best;
}

static ROM_FN void cpu_sink(int id,struct opponent *car,int pit,int h) {
    struct flight *f=flights+id;
    int x=car->x,z=car->z;
    struct impact *m=impacts+id;
    f->crush_until=0;
    m->x=x; m->z=z; m->h=h+5; m->kind=pit;
    wreck_charge(id);
    nearby_fall(m);
    m->until=race.ticks+SINK_TICKS;
    m->immune=m->until+8;
    storm.blast_until=m->until;
    ++m->hits;
    car->pace=car->lift=f->mode=0;
}

// The SRF mean can be more than a car height off on a sloping deck.
// Only sample its plane during the final approach or a fall.
static ROM_FN int landing_floor(int x,int y,int z,int *h) {
    struct patch cache={0};
    int q;
    int mat=road_probe(level->track,x,y,z,&q,&cache);
    if ((unsigned)mat<20) *h=(q+128)>>8;
    else if (mat>=0) ground_at(level->track,x,y,z,h);
    return mat;
}

static ROM_FN int gap_support(int id,const struct opponent *car);

// A planned node gives a crossing time, not evidence of solid ground.
// Keep the horizontal velocity until an actual impact or a wall. While
// falling, car->h is the shadow floor and f->y is the body's height.
static ROM_FN void gap_fall(int id,struct opponent *car,int t,int mat,int h) {
    struct flight *f=flights+id;
    if (t==f->duration) {
        f->y=10*car->h;
        f->up=-curve_down(cpu_curve[id],f->origin-car->h,t,t);
    } else {
        f->up-=2;
        f->y+=f->up;
        if ((unsigned)mat<20 && f->y<=10*(h+5) && f->y>=10*(h-50)) {
            car->h=h;
            land_body(id,-f->up);
            return_to_road(id,car,f->end);
            return;
        }
    }
    int pit=drop_kind(mat);
    if (pit) {
        // Straddling a lip keeps the last solid floor under the wheels.
        if (f->deck!=-1 || !gap_support(id,car)) {
            f->deck=pit;
            car->h=h;
        }
    } else if (f->deck==-1 && (unsigned)mat<20 && f->y>=10*(h-50)) {
        car->h=h;
    } else if ((unsigned)mat>=80 || f->deck==-1) {
        struct body *b=&f->body;
        b->x-=b->vx/1152; b->z-=b->vz/1152;
        car->x=b->x/UNIT; car->z=b->z/UNIT;
        b->vx=b->vz=0;
    }
    if (f->y<=10*(car->h+5) || t>=f->duration+320) {
        if (f->deck==-1) {
            land_body(id,-f->up);
            return_to_road(id,car,f->end);
        } else cpu_sink(id,car,f->deck,car->h);
        return;
    }
    car->lift=bounded((f->y-10*car->h)*19/distance,66);
    if (!car->lift) car->lift=1;
    flying_cpu|=1u<<id;
}

static ROM_FN int gap_support(int id,const struct opponent *car) {
    struct chassis probe={0};
    contact_plane(&probe,car_boxes[grid_model(id)],level->x+car->x,level->z+car->z,
                  car->h,kmh(car->pace*13554),sin_turn(car->angle+256),
                  sin_turn(car->angle),car->piece,1);
    for (int k=0;k<4;k++)
        if ((probe.supported&(1<<k)) && (unsigned)probe.material[k]<20) return 1;
    return 0;
}

static ROM_FN void outside_impact(int id,int x,int z,int h);

// Storms can carry a car away from its planned node. Probe at the
// body's altitude, independently of the shadow and the route margins.
static ROM_FN int weather_wall(int id,struct body *b,int angle,int velocity) {
    int model=grid_model(id),scale=wall_scale(velocity),y=flights[id].y/10;
    int x=b->x/UNIT,z=b->z/UNIT;
    int c=sin_turn(angle+256)>>8,s=sin_turn(angle)>>8;
    struct wheel w[4];
    int wall=0;
    for (int i=0;i<4;i++) {
        w[i]=wall_corner(wall_box[model],i,level->x+x,y+50,level->z+z,c,s,scale);
        if (!wall) {
            int m=material_at(level->track,w[i].x,y+50,w[i].z);
            wall=m==80 || m==90 || m==91;
        }
    }
    if (!wall) return 0;
    int impact=wall_response(w,b,y,models[model].mass);
    if (impact && id) air_impulse|=1u<<id;
    if (impact>Q20(5)) {
        int dx=x-player.x/UNIT,dz=z-player.z/UNIT;
        if ((unsigned)(dx+600)<1200 && (unsigned)(dz+600)<1200) {
            storm.crunch=1;
            wall_volume(impact,dx*dx+dz*dz);
        }
    }
    return impact;
}

// PC contact.c flags a wall at a corner before phys_walls resolves
// the intersections. Keep the airborne body's world velocity and spin.
static ROM_FN int flight_wall(int id,struct opponent *car,int k,int y) {
    struct flight *f=flights+id;
    struct body *b=&f->body;
    unsigned first=car->phase>>13;
    unsigned offset=((f->end-first)*k+128)>>8;
    unsigned index=first+offset;
    const struct drive_node *p=road_node(id,index);
    unsigned band=(unsigned)(y-p->h+256)>>5;
    int margin=jump_base[id]>=0 && band<32 ? jump_gap[jump_base[id]+offset][band]:
               wall_margin[plan_node(id,index)];
    int model=grid_model(id),scale=wall_scale(car->pace*13554);
    int gap=margin-((wall_radius[model]*scale)>>15)-4;
    int dx=car->x-p->x,dz=car->z-p->z;
    if (gap>0 && dx*dx+dz*dz<gap*gap) return 0;
    int c=sin_turn(car->angle+256)>>8,s=sin_turn(car->angle)>>8;
    struct wheel w[4];
    int wall=0;
    for (int i=0;i<4;i++) {
        w[i]=wall_corner(car_boxes[model],i,level->x+car->x,y+50,level->z+car->z,c,s,scale);
        if (!wall) {
            int m=material_at(level->track,w[i].x,y+50,w[i].z);
            wall=m==80 || m==90 || m==91;
        }
    }
    if (!wall) return 0;
    int impact=wall_response(w,b,y,models[model].mass);
    if (!impact) return 0;
    air_impulse|=1u<<id;
    car->x=b->x/UNIT; car->z=b->z/UNIT;
    int pace=(wall_mul(c*256,b->vx)+wall_mul(s*256,b->vz))/13554;
    car->pace=pace<0 ? 0:pace>MAX_PACE ? MAX_PACE:pace;
    if (impact>Q20(5)) {
        dx=car->x-player.x/UNIT; dz=car->z-player.z/UNIT;
        if ((unsigned)(dx+600)<1200 && (unsigned)(dz+600)<1200) {
            storm.crunch=1;
            wall_volume(impact,dx*dx+dz*dz);
        }
    }
    return impact;
}

// 0x40e6b0 advances the body with neither tyre grip nor acceleration.
// 0x4134e0 inhibits steering and boost. No target lane is sampled in flight.
static ROM_FN void fly_cpu(int id,struct opponent *car) {
    struct flight *f=flights+id;
    struct body *b=&f->body;
    int t=race.ticks-f->takeoff;
    if (f->mode==GAP_AIR) {
        if (b->yaw_rate) {
            b->heading+=b->yaw_rate/72;
            car->angle=(int)(((int64_t)b->heading*683565276+(1LL<<41))>>42)&1023;
        }
        int oldx=b->x,oldz=b->z;
        b->x+=b->vx/(72*16);
        b->z+=b->vz/(72*16);
        car->x=b->x/UNIT;
        car->z=b->z/UNIT;
        const struct drive_node *end=road_node(id,f->end);
        int n=f->duration;
        if (t>n && f->deck) {
            int h=car->h;
            int mat=f->deck==-1 ?
                landing_floor(level->x+car->x,f->y/10+50,level->z+car->z,&h):
                ground_at(level->track,level->x+car->x,f->y/10+50,level->z+car->z,&h);
            gap_fall(id,car,t,mat,h);
            return;
        }
        car->h=f->origin+(end->h-f->origin)*t/n;
        int k=(t*256)/n;
        int lift10=curve_height(cpu_curve[id],t,n);
        int bounced=(b->vx || b->vz) && flight_wall(id,car,k,car->h+lift10/10);
        // Query the destination deck consistently, including after a
        // stop. Switching layers mid-flight can put the lip inside a wall.
        int h=end->h;
        int x=level->x+car->x,z=level->z+car->z;
        int mat=0;
        int approach=k>=192 && 10*car->h+lift10<=10*(end->h+95);
        if (t>=n) mat=landing_floor(x,h+50,z,&h);
        else if (approach) {
            int q;
            mat=road_probe(level->track,x,h+50,z,&q,approach_patch+id);
            if ((unsigned)mat<20) h=(q+128)>>8;
        }
        else if (b->vx || b->vz) {
            unsigned cell=((unsigned)x>>7)|(((unsigned)z>>7)<<16);
            if (clear_air_cell[id]!=cell) {
                if (!gap_wall_cell(level->track,x,z)) clear_air_cell[id]=cell;
                else mat=material_at(level->track,x,h+50,z);
            }
        }
        // PC contact.c:is_wall. Only unconditional walls stop a car
        // above the deck. Keep the vertical clock running over the lip.
        if (mat==80 || mat==90 || mat==91) {
            b->x=oldx; b->z=oldz;
            car->x=b->x/UNIT; car->z=b->z/UNIT;
            if (!bounced) b->vx=b->vz=car->pace=0;
            if (t>=n || approach) {
                h=end->h;
                mat=landing_floor(level->x+car->x,h+50,level->z+car->z,&h);
            }
        }
        if (t<n) {
            // A rising landing strip can intersect the descending arc
            // before the nominal node. Keep the actual impact velocity.
            if (approach && (unsigned)mat<20 && (unsigned)(h-end->h+90)<=180 &&
                10*car->h+lift10<=10*(h+5)) {
                int down=curve_down(cpu_curve[id],f->origin-end->h,t,n);
                if (down>=0) {
                    car->h=h;
                    land_body(id,down);
                    return_to_road(id,car,f->end);
                    return;
                }
            }
            int px=(k*(256-k)*f->peak+8192)>>14;
            car->lift=px>0 ? px:1;
            flying_cpu|=1u<<id;
            return;
        }
        if ((mat<0 || mat==80 || mat==90 || mat==91) && !gap_support(id,car)) {
            outside_impact(id,car->x,car->z,car->h);
            car->pace=car->lift=f->mode=0;
            return;
        }
        if ((mat==110 || mat==131 || (!car->pace && drop_kind(mat))) && !gap_support(id,car)) {
            gap_fall(id,car,t,mat,h);
            return;
        }
        if ((unsigned)mat<20 && end->h>h+5) {
            f->deck=-1; // still over drivable road, no pit selected
            gap_fall(id,car,t,mat,h);
            return;
        }
        if ((unsigned)mat<30 && (unsigned)(h-end->h+90)<=180) car->h=h;
        // The deck corrects position, not the incoming vertical velocity.
        land_body(id,curve_down(cpu_curve[id],f->origin-end->h,t,n));
        return_to_road(id,car,f->end);
        return;
    }
    int roll=impacts[id].kind==BOLT && t<=80 ? t*Q20(.078):0;
    const struct controls free_body={.airborne=1,.roll=roll};
    step_fixed(b,&free_body);
    car->angle=(int)(((int64_t)b->heading*683565276+(1LL<<41))>>42)&1023;
    int bounced=weather_wall(id,b,car->angle,car->pace*13554);
    int x=b->x/UNIT,z=b->z/UNIT;
    int h=car->h;
    int mat=ground_at(level->track,level->x+x,h+50,level->z+z,&h);
    int pit=f->deck ? drop_kind(mat):0;
    if (!pit && (unsigned)mat>=80) {
        b->x=car->x*UNIT; b->z=car->z*UNIT;
        if (!bounced) b->vx=b->vz=car->pace=0;
        h=car->h;
    } else {
        car->x=x;
        car->z=z;
        if (!pit) car->h=h;
    }
    f->up-=2;
    f->y+=f->up;
    if (f->up>0 && f->y<h*10) f->y=h*10;
    if (f->y>=h*10 && t<200) {
        int px=(f->y-car->h*10)*19/distance;
        car->lift=px>66 ? 66:px>0 ? px:1;
        flying_cpu|=1u<<id;
        return;
    }
    if (pit) {
        cpu_sink(id,car,pit,h);
        return;
    }
    land_body(id,-f->up);
    return_to_road(id,car,landing_node(id,car,t));
}

static inline int close_by(int x,int step) {
    return x>step ? step:x< -step ? -step:x;
}

static ROM_FN void steer_back(int id,struct opponent *car,const struct opponent *prev) {
    struct flight *f=flights+id;
    if (f->mode!=REJOIN) {
        int target=car->piece;
        car->piece=rejoin_piece(id,car,prev->piece,target);
        f->pending_piece=car->piece!=target;
        return;
    }
    int dx=car->x-prev->x, dz=car->z-prev->z, dh=car->h-prev->h;
    int da=((car->angle-prev->angle+512)&1023)-512;
    // Follow the moving lane, then spend the remaining steering budget
    // on a single correction. Clipping world axes can reverse a diagonal.
    int heading=road_node(id,car->phase>>13)->heading;
    int c=sin_turn(heading+256)>>6,s=sin_turn(heading)>>6;
    int along=(dx*c+dz*s+8192)>>14,side=(dz*c-dx*s+8192)>>14;
    int speed=car->pace>>8;
    int ahead=close_by(along-speed,8)+speed;
    int across=close_by(side,10);
    if (ahead<0) ahead=0;
    int reached=ahead==along && across==side;
    if (!reached) {
        car->x=prev->x+((ahead*c-across*s+8192)>>14);
        car->z=prev->z+((ahead*s+across*c+8192)>>14);
    }
    car->h=prev->h+close_by(dh,12);
    car->angle=(prev->angle+close_by(da,14))&1023;
    int target=car->piece;
    car->piece=rejoin_piece(id,car,prev->piece,target);
    if (f->speed50 || f->bounce) car->lift=bounce_step(f);
    if (!f->speed50 && !f->bounce && reached && (unsigned)(dh+12)<=24 &&
        (unsigned)(da+14)<=28) {
        // Steering may settle while the front corners still straddle a seam.
        // Resume traffic immediately but wait for contact to credit progress.
        f->pending_piece=car->piece!=target;
        f->mode=0;
    }
}
