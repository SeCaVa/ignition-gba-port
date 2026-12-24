#pragma once
// IGN_WIN 0x435910. The road index is independent of the lap counter.
// Never skip the timing line, even from the last two pieces.
static ROM_FN int return_key(void) {
    int key=side_id ? side_id : race.segment;
    for (int step=0;step<2;step++) {
        if (key>=SIDE_FIRST) {
            const struct waypoint *p=side_points+key-SIDE_FIRST;
            int exit=p->map_z&127;
            key=exit ? p->map_x+exit : key+1;
        } else if (key+1<level->course->count) ++key;
    }
    return key;
}

// PC race_car_fall adds 0.2 in each 72 Hz half step. Keep a positive
// sprite lift until touchdown so ground collisions stay disabled.
static ROM_FN int return_lift(int id) {
    int t=race.ticks-flights[id].start;
    if (t>=50) {
        land_body(id,100);
        return 0;
    }
    int up=250-t*(t+1)/10;
    int px=up*190/distance;
    return px>66 ? 66 : px>0 ? px:1;
}

// PC fx_explode, fx_sink and fx_fall refill the tank and cancel
// propulsion. A manual reposition is not a wreck.
static ROM_FN void wreck_charge(int id) {
    if (id) {
        boosts[id].ready=boosts[id].end=0;
        boosts[id].lit=race.ticks-BOOST_TAIL;
    }
    else { drive.active=0; drive.charge=10000; }
}

static ROM_FN int flight_height(int id,int *down);

// PC wreck_end checks the end of ease_back, 250 above the deck.
// Retry one 36 Hz step later. A released car occupies the slot immediately.
static ROM_FN int return_busy(int id,int x,int z,int deck) {
    if (!duel || !return_due(id)) return 0;
    for (int j=0;j<DRIVERS;j++) {
        if (j==id || wrecked(j)) continue;
        // PC clears the wreck flag before the next effect slot runs.
        if (return_due(j) && !(j ? flights[j].mode==RESPAWN : airborne==RESPAWN)) continue;
        const struct opponent *o=j ? cars_on_track+j-1:0;
        if (o ? (o->finish && !crossed_line(o)) : FINISHED) continue;
        int dx=x-(o ? o->x:player.x/UNIT),dz=z-(o ? o->z:player.z/UNIT);
        if ((unsigned)(dx+119)>=239 || (unsigned)(dz+119)>=239) continue;
        int h=o ? o->h:height;
        int h10=h*10,down;
        if (j ? flights[j].mode==RESPAWN : airborne==RESPAWN) {
            int t=race.ticks-flights[j].start;
            if ((unsigned)t<50) h10+=2500-t*(t+1);
        } else if (j ? (flights[j].mode==WEATHER_AIR || flights[j].mode==GAP_AIR)
                     : (airborne==LOFTED || airborne==1))
            h10=flight_height(j,&down);
        else h10+=flights[j].bounce/5;
        if ((unsigned)(deck*10+2500-h10+1199)>=2399) continue;
        impacts[id].until+=2;
        impacts[id].immune+=2;
        return 1;
    }
    return 0;
}

static ROM_FN void return_player(void) {
    if (airborne!=RESPAWN) {
        int key=return_key();
        const struct waypoint *p=key<SIDE_FIRST ? level->course->points+key :
                                  side_points+key-SIDE_FIRST;
        if (return_busy(0,p->x,p->z,p->height)) return;
        if (return_due(0)) wreck_charge(0);
        // Check the SRF deck at the road centre, then the PC's -20 retry.
        // A missing face must not put the car in the water or on a bridge below.
        // Austria 59 needs the opposite side to stay on the requested piece.
        int h=p->height,raw=-1,found=0;
        for (int retry=0;retry<3;retry++) {
            int x=p->x+(retry==0 ? 0 : retry==1 ? -20 : 20);
            int m=road_at(level->track,level->x+x,p->height+50,level->z+p->z,&h,&raw);
            if ((unsigned)m<30 && (raw&2047)==key && (unsigned)(h-p->height+96)<=192) {
                cross_piece(raw,level->course->count);
                recover();
                player.x=x*UNIT;
                height=h;
                storm.surface=m;
                found=1;
                break;
            }
        }
        if (!found) recover();
        flights[0].start=race.ticks;
        airborne=RESPAWN;
    }
    lift=return_lift(0);
    if (!lift) airborne=0;
}

// The racing line smooths out height changes. Check the actual deck
// before placing a stopped car there, especially on a branch exit.
static ROM_FN int return_deck(const struct drive_node *q,int *deck) {
    int h=q->h;
    int m=ground_at(level->track,level->x+q->x,h+50,level->z+q->z,&h);
    if ((unsigned)m>=30 || (unsigned)(h-q->h+96)>192) return 0;
    *deck=h;
    return 1;
}

static ROM_FN void return_cpu(int id,struct opponent *car) {
    coast_drag[id]=0;
    separation[id]=0;
    struct flight *f=flights+id;
    if (f->mode!=RESPAWN) {
        const struct driving_line *line=level->line;
        int deck=car->h,target=car->piece+2;
        if (target>=level->course->count) target=level->course->count-1;
        // Use the nearest safe node to the centre of the destination.
        // Do not wrap phase or skip an unmarked gap.
        unsigned begin=car->phase>>13,best=~0u,chosen=begin;
        for (unsigned i=begin+1;i<line->count && i<=begin+96;i++) {
            const struct drive_node *q=road_node(id,i);
            if (q->piece!=target || q->lift || q->left>0 || q->right<0) continue;
            const struct waypoint *p=level->course->points+target;
            int dx=q->x-p->x,dz=q->z-p->z;
            if (forks_cpu[id].road) { dx=(int)(i-begin); dz=0; }
            if ((unsigned)(dx+1024)>2048 || (unsigned)(dz+1024)>2048) continue;
            unsigned d=dx*dx+dz*dz;
            if (d>=best || !return_deck(q,&deck)) continue;
            best=d;
            chosen=i;
        }
        // A whole destination piece may be airborne. Restart from the
        // last grounded sample, never across the timing line or a fork.
        if (best==~0u) {
            const struct fork_info *fork=forks_cpu[id].road;
            unsigned floor=begin>96 ? begin-96:0;
            if (fork && begin>=fork->first && fork->first>floor) floor=fork->first;
            for (unsigned i=begin+1;i>floor;) {
                const struct drive_node *q=road_node(id,--i);
                if (q->lift || q->left>0 || q->right<0 || !return_deck(q,&deck)) continue;
                chosen=i;
                break;
            }
        }
        const struct drive_node *q=road_node(id,chosen);
        if (return_busy(id,q->x,q->z,deck)) return;
        if (return_due(id)) wreck_charge(id);
        car->phase=chosen<<13;
        car->x=q->x; car->z=q->z; car->h=deck;
        car->piece=q->piece; car->angle=q->heading;
        car->offset=car->lane=0;
        car->pace=0;
        *f=(struct flight){.mode=RESPAWN,.start=race.ticks};
    }
    car->lift=return_lift(id);
    if (!car->lift) f->mode=REJOIN;
}
