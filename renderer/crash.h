#pragma once
// PC drivers misjudge some bends and ledges. crash_sites lists the places
// and how many of 256 passes end there, measured in the PC races.
// The rest is the port's own physics: skid, wall response, fall, recovery.
static ROM_FN void plan_crash(int id,unsigned index,int lap) {
    struct fork_state *state=forks_cpu+id;
    unsigned road=state->road ? 1+(state->road-cpu_forks[circuit]):0;
    const struct crash_site *p=crash_sites+crash_base[circuit];
    const struct crash_site *end=crash_sites+crash_base[circuit+1];
    while (p<end && p->node<index) ++p;
    for (;p<end && p->node==index;p++) {
        if (lap<0 || slips[id].kind || (p->road!=road && p->road!=ANY_ROAD)) continue;
        // The player's position makes the draw differ from race to race.
        unsigned seed=1+id+7*field_models[id]+83*(lap+1)+619*index+1777*circuit+player.x+player.z;
        seed=214013u*seed+2531011u;
        seed=214013u*seed+2531011u;
        if (((seed>>16)&255)>=p->rate[field_class]) continue;
        slips[id]=(struct slip){.kind=p->kind,.side=p->side};
        // escape_queue then runs on every tick.
        blocked[id]=1;
    }
    if (p<end && p->node<state->next) state->next=p->node;
}

// Two seconds against a hillside with no lane to follow back to.
static ROM_FN int lost_cpu(int id,const struct opponent *o) {
    struct slip *s=slips+id;
    if (o->pace>=537 || (unsigned)(o->offset+200)<=400) return s->lost=0;
    if (s->lost<144) ++s->lost;
    return s->lost==144;
}

static ROM_FN void drop_off(int id) {
    struct flight *f=flights+id;
    // Clear the kerb, then fall with the speed and heading of the skid.
    yaw_cpu[id].velocity=slips[id].side*14336;
    sliding_cpu|=1u<<id;
    impacts[id].kind=0;
    f->spin=0;
    f->y=rival.h*10;
    f->up=20;
    takeoff(id,&rival,WEATHER_AIR);
    f->deck=1;
    f->body.x+=f->body.vx/1152;
    f->body.z+=f->body.vz/1152;
}

// One tick of a car out of control. Returns the speed cap, or -1 when the
// driver is ready to back away from the wall.
static ROM_FN int slip_cpu(int id,int cap) {
    struct slip *s=slips+id;
    struct yaw_state *y=yaw_cpu+id;
    unsigned bit=1u<<id;
    int t=s->hit ? blocked[id]:s->wide;
    if (flights[id].mode || rival.lift || race.ticks<impacts[id].until) {
        s->kind=blocked[id]=0;
        return cap;
    }
    if (s->kind==OFF_BACK) {
        // Return to the lane at walking pace instead of snapping to it.
        const struct drive_node *a=road_node(id,rival.phase>>13);
        if (t>=194 || (rival.offset>=a->left && rival.offset<=a->right)) s->kind=0;
        else pushed_cpu|=bit;
        return -1;
    }
    if (!s->hit) {
        if (t<=12 || (t<100 && y->velocity*s->side>0)) {
            // The nose points past the bend and the car runs wide, at about
            // the same rate for a slow car as for a fast one.
            int wide=rival.pace<3000 ? 14336:8192;
            y->angle=s->side*(t*512<wide ? t*512:wide);
            y->rate=0;
            turning_cpu|=bit;
            pushed_cpu|=bit;
            s->wide=t+1;
            return cap;
        }
        const struct drive_node *a=road_node(id,rival.phase>>13);
        int over=s->side<0 ? rival.offset<a->left:rival.offset>a->right;
        if (over && s->kind==OFF_EDGE) {
            drop_off(id);
            s->kind=blocked[id]=0;
            return cap;
        }
        s->hit=1;
        rival.pace>>=1;
        boosts[id].end=race.ticks;
        boosts[id].lit=race.ticks-BOOST_TAIL;
    }
    // The second blow stops the car within three quarters of a second.
    // PC drivers back away a second and a half after the first one.
    if (++s->hit<108) {
        pushed_cpu|=bit;
        int pace=rival.pace-40;
        // A car that has stopped does not slide sideways back to its lane.
        if (pace<=537) rival.lane=rival.offset;
        return pace>0 ? pace:0;
    }
    if (rival.pace>537) {
        // Another car has pushed it along. It just drives on.
        s->kind=blocked[id]=0;
        return cap;
    }
    s->kind=OFF_BACK;
    blocked[id]=86;
    return -1;
}
