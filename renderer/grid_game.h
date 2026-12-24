// Six-car races use independent records after the legacy SRAM slots.
// The legacy load only supplies unlocks. Its checkpoint stays on the cartridge.
#pragma once
#include "grid_drivers.h"
static struct standings cup_table, saved_table;
static uint8_t race_order[DRIVERS], overall[DRIVERS];
// Ticks from the player's finish to each car's (estimated) arrival.
static int arrival[DRIVERS];
static unsigned grid_serial;
static int grid_rank, grid_visible, grid_contacts;
static int grid_offset;
#ifdef CD_AUDIO
static int exhaust_driver;
static int restarts_left, retry_choice, saved_tries=3;
static char driver_name[4]="PL1";
static int result_page;
static int ending_start;
static struct standings before_round;
static int finish_locked,pending_cup;
static ROM_FN int cup_retry(void) {
    return season.league && FINISHED && grid_rank>3;
}
#endif
#ifdef CD_AUDIO
#include "pursuit.h"
#endif

static ROM_FN unsigned record_hash(const uint8_t *data) {
    unsigned h=2166136261u;
    for (int i=0;i<28;i++) h=(h^data[i])*16777619u;
    return h;
}

static ROM_FN void load_grid(void) {
    load_progress();
    unsigned inherited=cleared;
    checkpoint=(struct season){0};
    first_grid(&saved_table);
    const volatile uint8_t *sram=(const volatile uint8_t *)0x0e000040;
    int found=0;
    for (int slot=0;slot<2;slot++) {
        uint8_t b[32];
        for (int j=0;j<32;j++) b[j]=sram[32*slot+j];
        if (b[0]!='I' || b[1]!='G' || b[2]!=2 || b[4]>4 || b[5]>4 ||
            b[5]>b[4]+1 || b[6]>=rounds(b[5]) || b[7]>10 ||
            (!b[5])!=(!b[6]) || (b[3]&1)!=slot) continue;
        unsigned h=record_hash(b);
        int valid=1,sum=0;
        unsigned mask=0;
        for (int j=0;j<4;j++) if (b[28+j]!=(uint8_t)(h>>(8*j))) valid=0;
        for (int i=0;i<DRIVERS;i++) {
            sum+=b[8+i];
            if (b[8+i]<b[6] || b[8+i]>10*b[6] || b[14+i]>=DRIVERS) valid=0;
            else mask|=1u<<b[14+i];
        }
        if (!valid || mask!=63 || sum!=28*b[6]) continue;
        if (found && (uint8_t)(b[3]-grid_serial)>=128) continue;
        grid_serial=b[3];
        hide_map=b[20]&1;
#ifdef CD_AUDIO
        no_obstacles=b[21]&1;
        no_weather=(b[21]>>1)&1;
        manual_box=(b[20]>>1)&1;
        auto_acc=(b[21]>>2)&1;
        for (int j=0;j<3;j++) {
            int c=b[25+j];
            driver_name[j]=((c>='A' && c<='Z') || (c>='0' && c<='9')) ? c : "PL1"[j];
        }
        saved_tries=b[24]<=3 ? 3-b[24] : 3;
        cd_off=(b[21]>>3)&1;
        // The unused nibble is zero on old saves. Store attenuation.
        sfx_level=(b[21]>>4)<=10 ? 10-(b[21]>>4):10;
        chosen_track=b[22]<=CD_RANDOM ? b[22] : 0;
        free_class=b[23]<=3 && b[23]<=b[4] ? b[23] : 0;
#endif
        found=1;
        cleared=b[4]>inherited ? b[4] : inherited;
        checkpoint=(struct season){b[5],b[6],b[7],b[8],b[9]};
        saved_table.rounds=b[6];
        for (int i=0;i<DRIVERS;i++) {
            saved_table.points[i]=b[8+i];
            saved_table.slot[i]=b[14+i];
        }
    }
}

static ROM_FN void save_grid(void) {
#ifdef CD_AUDIO
    // Unlocks, any resulting cup checkpoint and settings stay in RAM.
    if (cheats&(ALL_CARS|ALL_TRACKS)) return;
#endif
    grid_serial=(grid_serial+1)&255;
    volatile uint8_t *sram=(volatile uint8_t *)0x0e000040+32*(grid_serial&1);
    uint8_t b[32]={'I','G',2,grid_serial,cleared,checkpoint.league,
                   checkpoint.round,checkpoint.car};
    b[20]=hide_map;
#ifdef CD_AUDIO
    b[20]|=manual_box<<1;
    b[21]=no_obstacles|(no_weather<<1)|(auto_acc<<2)|(cd_off<<3)|((10-sfx_level)<<4);
    b[22]=chosen_track;
    b[23]=free_class;
    b[24]=3-saved_tries;
    for (int j=0;j<3;j++) b[25+j]=driver_name[j];
#endif
    for (int i=0;i<DRIVERS;i++) {
        b[8+i]=saved_table.points[i];
        b[14+i]=saved_table.slot[i];
    }
    unsigned h=record_hash(b);
    for (int i=0;i<4;i++) b[28+i]=h>>(8*i);
    sram[0]=0;
    for (int j=1;j<32;j++) sram[j]=b[j];
    sram[0]=b[0];
    save_error=0;
    for (int i=0;i<32;i++) if (sram[i]!=b[i]) save_error=1;
}

#ifdef CD_AUDIO
// PC 4225d0 swaps six random pairs when a single race is repeated.
static int shuffle_grid;
static ROM_FN void mix_grid(void) {
    unsigned r=cycles()*1664525u+1013904223u;
    for (int i=0;i<DRIVERS;i++) {
        int a=((r>>16)*DRIVERS)>>16;
        r=r*1664525u+1013904223u;
        int b=((r>>16)*DRIVERS)>>16;
        r=r*1664525u+1013904223u;
        uint8_t t=cup_table.slot[a];
        cup_table.slot[a]=cup_table.slot[b];
        cup_table.slot[b]=t;
    }
}
#endif

static ROM_FN void start_grid(void) {
#ifdef CD_AUDIO
    int mix=shuffle_grid && !season.league;
    shuffle_grid=0;
    if (mix) mix_grid();
    else
#endif
    if (season.league && season.round) cup_table=saved_table;
    else first_grid(&cup_table);
    reward=save_error=grid_contacts=0;
#ifdef CD_AUDIO
    retry_choice=0;
    result_page=0;
    before_round=cup_table;
    finish_locked=pending_cup=0;
    if (PURSUIT) chase=(struct knockout){.alive=DRIVERS,.out=-1};
#endif
    if (!setup_field(&cup_table)) { duel=0; return; }
#ifdef CD_AUDIO
    exhaust_driver=0;
    for (int id=1;id<DRIVERS;id++) if (grid_model(id)==8) exhaust_driver=id;
#endif
    player.x=origins[0].x*UNIT;
    player.z=origins[0].z*UNIT;
    height=origins[0].h;
    grid_rank=cup_table.slot[0]+1;
    grid_offset=180*((int)cup_table.slot[0]/2-1);
    distance=1130;
    for (int i=0;i<DRIVERS;i++) race_order[i]=overall[i]=i;
}

static ROM_FN void close_cup(void) {
    if (!overall[0] && season.league==cleared+1) {
        cleared=season.league;
        reward=cleared;
#ifdef CD_AUDIO
        free_class=cleared>3 ? 3 : cleared;
#endif
    }
    checkpoint=(struct season){0};
    first_grid(&saved_table);
    save_grid();
}

#ifdef CD_AUDIO
static ROM_FN void close_field(void) {
    if (finish_cam==3) finish_cam=0;
    tv_driver=0;
    finish_locked=1;
    if (pending_cup) { pending_cup=0; close_cup(); }
}
#endif

// Provisional order for a driver who skips the remaining arrivals.
static ROM_FN void finish_grid(void) {
    if (scored) return;
    uint32_t times[DRIVERS];
    unsigned length=level->line->count<<13;
    finish_times[0]=race.ticks;
    times[0]=race.ticks;
    for (int i=1;i<DRIVERS;i++) {
        const struct opponent *o=cars_on_track+i-1;
        times[i]=o->finish ? o->finish : race.ticks+1+(3-o->completed)*length-o->phase;
    }
    if (!finish_order(times,race_order)) return;
    for (int i=0;i<DRIVERS;i++) arrival[i]=(int)(times[i]-race.ticks);
    for (int i=0;i<DRIVERS;i++) if (!race_order[i]) grid_rank=i+1;
    scored=1;
    if (!season.league) return;
#ifdef CD_AUDIO
    // PC race/misc.c, stage 3. A fourth to sixth place never commits a round.
    if (cup_retry()) { retry_choice=!restarts_left; return; }
    saved_tries=3;
#endif
    if (!award_round(&cup_table,season.round,race_order)) { save_error=1; return; }
    championship_order(&cup_table,overall);
    season.round=cup_table.rounds;
    season.points=cup_table.points[0];
    season.cpu=cup_table.points[1];
    if (season.round==rounds(season.league)) {
#ifdef CD_AUDIO
        // A trailing driver could still win the cup. Never grant a
        // permanent unlock until even their best possible score is safe.
        for (int i=grid_rank;i<DRIVERS;i++) {
            if (before_round.points[race_order[i]]+place_points[grid_rank]>season.points) {
                pending_cup=1;
                return;
            }
        }
#endif
        close_cup();
        return;
    } else {
        checkpoint=season;
        saved_table=cup_table;
    }
    save_grid();
}

#ifdef CD_AUDIO
// The driver's clock is immutable. Only the field consumes the additional
// ticks, including traffic, airborne cars and recovery from collisions.
#ifndef RENDER_TOUR
static ROM_FN void spectator_effects(void);
#endif
static ROM_FN void run_finishers(void) {
    finish_grid();
    if (!scored || finish_locked) return;
    if (after_finish>=29999 || (PURSUIT && chase.alive<=1)) { close_field(); return; }
    unsigned finish=race.ticks;
    race.ticks=finish+after_finish;
    int arrivals=advance_field(&before_round);
    if (PURSUIT) {
        int alive=chase.alive;
        knockout_tick();
        arrivals=alive-chase.alive;
        if (!(after_finish&1) || arrivals) spectator_rank();
    }
#ifndef RENDER_TOUR
    spectator_effects();
#endif
    race.ticks=finish;
    if (!PURSUIT && arrivals>0) {
        // Move each new finisher in front of those still driving. Their
        // provisional order remains stable until they actually cross.
        int changed=0;
        for (int i=grid_rank;i<DRIVERS;i++) {
            int id=race_order[i];
            unsigned stamp=finish_times[id];
            if (!stamp) continue;
            arrival[id]=stamp-finish;
            int j=i;
            while (j>grid_rank && !finish_times[race_order[j-1]]) {
                race_order[j]=race_order[j-1];
                --j;
            }
            race_order[j]=id;
            changed|=j!=i;
        }
        if (changed && season.league && !cup_retry()) {
            cup_table=before_round;
            if (!award_round(&cup_table,before_round.rounds,race_order)) { save_error=1; return; }
            championship_order(&cup_table,overall);
            season.cpu=cup_table.points[1];
            if (season.round<rounds(season.league)) {
                checkpoint=season;
                saved_table=cup_table;
                save_grid();
            }
        }
    }
    if ((after_finish&1) && !arrivals) return;
    int pick=PURSUIT ? chase.last:0;
    if (!PURSUIT) for (int i=1;i<DRIVERS;i++) {
        const struct opponent *o=cars_on_track+i-1;
        if (o->finish) continue;
        const struct opponent *p=pick ? cars_on_track+pick-1 : o;
        if (!pick || o->completed>p->completed ||
            (o->completed==p->completed && o->phase>p->phase)) pick=i;
    }
    if (!pick) {
        close_field();
        return;
    }
    if (pick==tv_driver) tv_delay=0;
    else if (!tv_driver || cars_on_track[tv_driver-1].finish || ++tv_delay>20) {
        tv_driver=pick;
        tv_delay=0;
        tv=(struct tv_motion){.heading=((cars_on_track[pick-1].angle+768)&1023)*256};
    }
    // PC 43c910, rear heading in Q8, height and boom in Q3.
    // A finish on an odd physics tick can switch subjects between steps.
    const struct opponent *car=cars_on_track+tv_driver-1;
    tv_yaw=((tv.heading+128)>>8)&1023;
    if (after_finish&1) return;
    int delta=(((car->angle+768)*256-tv.heading+131072)&262143)-131072;
    tv.heading=(tv.heading+((delta+4)>>3))&262143;
    tv_yaw=((tv.heading+128)>>8)&1023;
    unsigned link=camera_tracks[circuit*256+car->piece];
    int slope=link>>10;
    int tilt=(slope>10 ? slope-10 : -slope)*200;
    int step=(car->pace+4)>>3;
    if (tv.tilt<tilt) tv.tilt+=step;
    if (tv.tilt>tilt) tv.tilt-=step;
    int wave=sin_turn(2*(tv_yaw-768-(int)(link&1023))+256);
    int swing=((Q20(1)-wave)*800)>>20;
    // pitch in sixteenths of a tenth of a degree
    // At 0x43c910 the start timer is negative once racing (1/10).
    // The extra 15-degree reset term eases out after the wreck (cam+30).
    if (wrecked_at(tv_driver,finish+after_finish))
        tv.reset_pitch+=(2400-tv.reset_pitch)/30;
    else tv.reset_pitch-= (tv.reset_pitch+49)/50;
    tv.pitch+=(3*swing+tv.rise-tv.pitch)/10;
    tv.rise+=(swing-tv.tilt-tv.rise)/10;
    tv.pull+=(swing-tv.pull)/10;
}
#endif

#ifdef CD_AUDIO
static int rival_altitude[5];
static ROM_FN int flight_height(int id,int *down);
static ROM_FN int body_altitude(int id) {
    int down;
    if (!id && !airborne) return (flights[0].y+5)/10;
    int h10=flight_height(id,&down);
    return (h10+(h10<0 ? -5:5))/10;
}
// Up to 25 units over a crest the PC car still drives, but rides high.
static ROM_FN int skimming(void) {
    return !airborne && !lift && race.ticks-chassis->ride<2 &&
           chassis->supported==15 && flights[0].y>10*height+20;
}
static ROM_FN void project_driver(int i,struct opponent *car) {
    int mode=flights[i+1].mode;
    int altitude=car->h,pixels=car->lift;
    // The flight solver tracks the body above the shadow in tenths.
    // Apply the camera transform once, including depth and perspective.
    if (pixels && (mode==GAP_AIR || mode==WEATHER_AIR)) {
        altitude=body_altitude(i+1);
        pixels=0;
    }
    rival_altitude[i]=altitude+3*pixels;
    project_body(car,altitude,pixels);
}
#endif

static ROM_FN void project_grid(void) {
    if (FINISHED) {
        finish_grid();
#ifdef CD_AUDIO
        if (!FIELD_LIVE) return;
#else
        return;
#endif
    }
    int ahead=0;
    grid_contacts=grid_visible=0;
    for (int i=0;i<DRIVERS-1;i++) {
        struct opponent *car=cars_on_track+i;
#ifdef CD_AUDIO
        project_driver(i,car);
#else
        show_rival(car);
#endif
#ifdef CD_AUDIO
        if (wrecked(i+1) && !tumble_frame(i+1)) car->scale=0;
        int flip=flip_pose(i+1);
        if (flip) car->frame=CAR_ANGLES+flip-1;
#endif
        ahead+=car->place==2;
        grid_visible+=car->scale!=0;
        grid_contacts+=car->contacts;
    }
    if (race.running && !FINISHED) grid_rank=1+ahead;
#ifdef CD_AUDIO
    if (PURSUIT && !FINISHED) chase_rank();
#endif
    rival.contacts=grid_contacts;
}

static ROM_FN void report_grid(void) {
    volatile int *out=(volatile int *)0x02000080;
    out[0]=duel;
    out[1]=grid_rank;
    out[2]=cars_on_track[0].completed;
    out[3]=cars_on_track[0].finish;
    out[6]=grid_visible;
    out[7]=grid_contacts;
    volatile int *p=(volatile int *)0x02000100;
    for (int i=0;i<DRIVERS;i++) {
        p[i]=cup_table.slot[i];
        p[6+i]=cup_table.points[i];
        p[12+i]=race_order[i];
        p[18+i]=overall[i];
        p[24+i]=finish_times[i];
        p[30+i]=grid_model(i);
    }
    p[36]=season.league;
    p[37]=season.round;
    p[38]=cleared;
    p[39]=save_error;
    p[40]=reward;
    p[41]=scored;
#ifdef CD_AUDIO
    p[42]=PURSUIT ? chase.alive : 0;
    p[43]=chase.out;
    p[44]=chase.last;
    p[45]=chase.leader;
    p[46]=FINISHED;
    for (int i=1;i<DRIVERS;i++) p[46+i]=cars_on_track[i-1].completed;
#endif
}
