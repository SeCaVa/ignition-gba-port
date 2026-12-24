#pragma once
// Driver 0 is the player. Keep eliminated cars in their original slots so
// graphics, obstacle timers and engine voices never change owners.
static struct knockout {
    int alive,out,last,leader;
    unsigned stamp,burst;
    int x,z,h;
} chase;

static ROM_FN int progress_piece(int i) {
    int n=level->course->count;
    if (!i) return race.completed*n+race.segment-
        (!race.quarter && race.segment>n*3/4 ? n : 0);
    const struct opponent *o=cars_on_track+i-1;
    if (o->completed<0) return -1;
    int piece=o->piece;
    if (piece==n-1 && o->phase<256*160) piece=-1;
    if (!piece && o->phase>(level->line->count<<13)-256*160) piece=n;
    return o->completed*n+piece;
}

// Called after projecting the field, so adjacent cars can be separated by
// their actual distance along the road even on the same PLC segment.
static ROM_FN void chase_rank(void) {
    int ahead=0,first=0,last=0;
    for (int i=1;i<DRIVERS;i++) {
        struct opponent *o=cars_on_track+i-1;
        if (o->finish) continue;
        if (o->place==2) {
            ++ahead;
            if (!first || progress_piece(i)>progress_piece(first)) first=i;
        } else if (!last || progress_piece(i)<progress_piece(last)) last=i;
    }
    grid_rank=race.running ? ahead+1 : 1;
    chase.leader=first;
    chase.last=last;
}

// PC race/contact.c, race_knockout. Count after *all* six moves in a tick.
// The approach to the start is not a lap. If several cross together there
// may be no unique laggard, in which case we wait for the next crossing.
static ROM_FN void knockout_tick(void) {
    // After the player has been knocked out only the surviving CPUs count.
    int watching=race.decided;
    if (chase.alive<=1) return;
    int high=watching ? 0:race.completed,leaders=!watching,out=0;
    for (int i=1;i<DRIVERS;i++) {
        const struct opponent *o=cars_on_track+i-1;
        if (o->finish) continue;
        int lap=scored_laps(i);
        if (lap<0) lap=0;
        if (lap>high) { high=lap; leaders=1; }
        else if (lap==high) leaders++;
    }
    if (!high || leaders!=chase.alive-1) return;
    if (watching || race.completed==high) {
        for (int i=1;i<DRIVERS;i++) {
            struct opponent *o=cars_on_track+i-1;
            if (!o->finish && scored_laps(i)<high) { out=i; break; }
        }
        if (!out) return;
    }
    chase.stamp=race.ticks;
    chase.burst++;
    chase.out=out;
    race_order[--chase.alive]=out;
    finish_times[out]=race.ticks;
    if (out) {
        struct opponent *o=cars_on_track+out-1;
        chase.x=o->x; chase.z=o->z; chase.h=o->h;
        o->finish=race.ticks;
        o->scale=0;
        if (watching) {
            if (chase.alive==1) {
                for (int id=1;id<DRIVERS;id++) if (!cars_on_track[id-1].finish) {
                    race_order[0]=id;
                    cars_on_track[id-1].finish=finish_times[id]=race.ticks;
                    cars_on_track[id-1].scale=0;
                    break;
                }
            }
            return;
        }
        if (chase.alive>1) return;
        race_order[0]=0;
        finish_times[0]=race.ticks;
        grid_rank=1;
    } else {
        chase.x=player.x/UNIT; chase.z=player.z/UNIT; chase.h=height;
        grid_rank=chase.alive+1;
        // Keep the unresolved prefix in running order until the next cut.
        int n=0;
        for (int i=1;i<DRIVERS;i++) if (!cars_on_track[i-1].finish) {
            int k=n++;
            while (k && progress_piece(i)>progress_piece(race_order[k-1])) {
                race_order[k]=race_order[k-1];
                --k;
            }
            race_order[k]=i;
        }
        if (chase.alive==1) {
            cars_on_track[race_order[0]-1].finish=finish_times[race_order[0]]=race.ticks;
        }
    }
    for (int i=0;i<DRIVERS-1;i++) cars_on_track[i].scale=0;
    scored=race.decided=1;
}

// Keep the confirmed suffix untouched. PC tv_pick follows the last
// active driver in knockout, instead of the leader used in normal races.
static ROM_FN int spectator_rank(void) {
    int n=0;
    for (int id=1;id<DRIVERS;id++) {
        const struct opponent *o=cars_on_track+id-1;
        if (o->finish) continue;
        int j=n++;
        while (j) {
            const struct opponent *p=cars_on_track+race_order[j-1]-1;
            if (p->completed>o->completed ||
                (p->completed==o->completed && p->phase>=o->phase)) break;
            race_order[j]=race_order[j-1];
            --j;
        }
        race_order[j]=id;
    }
    chase.leader=n ? race_order[0]:0;
    chase.last=n>1 ? race_order[n-1]:0;
    return chase.last;
}
