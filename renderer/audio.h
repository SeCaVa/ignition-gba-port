#pragma once
// FIFO A (DMA1 + timer 0): opening, UI and events.
// FIFO B (DMA2 + timer 1): engine; changing the reload preserves phase.
struct pcm { uint32_t offset,length,period; };
extern const struct pcm sounds[];
extern const int8_t wave_bank[];
extern const uint16_t motor_period[11][2][200];
enum cue { SIGNATURE, FILM, ACCEPT, FLIP, CANCEL, SKID, IMPACT, LAND,
           READY, BUMP, SHIFT, TURBO, ENGINE=TURBO+11,
           RED_BEEP=ENGINE+22, GREEN_BEEP, CHEER, EXPLOSION, THUNDER, SPLASH, TORNADO_HIT, CRUSH,
           RECOVER, HALO, CLICK, RUMBLE };
static uint32_t cue_start, cue_length, motor_time, motor_pos, motor_div;
static int motor_id=-1, wall_hit;
enum { MIX=0x730c };
#ifdef CD_AUDIO
#include "cd_sound.h"
#endif
#ifdef CD_AUDIO
// The two scaled loops occupy the start of the unpack workspace in races.
// At 64 kHz one VBlank period is 1072 samples plus FIFO read-ahead.
enum { MOTOR_TAIL=1792 };
static const int8_t *motor_pcm[2];
static volatile int scaled_playing;
static ROM_FN void scale_pcm(int8_t *dst,const int8_t *src,unsigned n) {
    int gain=(sfx_level*4096+5)/10;
    for (unsigned j=0;j<n;j++) {
        int x=src[j]*gain;
        dst[j]=(x+2048-(x<0))>>12;
    }
}
static ROM_FN void prepare_volume(void) {
    if (menu_demo_on) return;
    scaled_playing=0;
    sprite_index=-1;
    __builtin_memset(cached_view,0,sizeof(cached_view));
    volume_slots=0;
    if (!sfx_level || sfx_level==10) return;
    int8_t *p=(int8_t *)unpack_buffer;
    for (int i=0;i<2;i++) {
        const struct pcm *s=sounds+ENGINE+2*selected+i;
        motor_pcm[i]=p;
        scale_pcm(p,wave_bank+s->offset,s->length+MOTOR_TAIL);
        p+=s->length+MOTOR_TAIL;
    }
    volume_slots=(p-(int8_t *)unpack_buffer+4607)/4608;
}
// Refresh the DMA source independently of frame rendering for short tails.
static ROM_FN void volume_wrap(void) {
    unsigned length=sounds[ENGINE+motor_id].length;
    unsigned now=cycles(), elapsed=now-motor_time;
    if (elapsed<(length-motor_pos)*motor_div) return;
    motor_pos+=elapsed/motor_div;
    motor_time=now;
    while (motor_pos>=length) motor_pos-=length;
    volatile uint32_t *dma=(volatile uint32_t *)0x040000c8;
    dma[2]=0;
    dma[0]=(uint32_t)(motor_pcm[motor_id&1]+(motor_pos&~3u));
    dma[2]=0xb6400004;
}
#endif

static ROM_FN void silence(void) {
#ifdef CD_AUDIO
    scaled_playing=0;
    if (music.muted) transfer(ima_steps,decoding,16*sizeof(int32_t));
    music.playing=music.fxlen=music.gain=0;
#endif
    REG16(0x04000102)=REG16(0x04000106)=0;
    REG16(0x040000c6)=REG16(0x040000d2)=0;
    REG16(0x04000082)=MIX|0x8800;
    motor_id=-1;
    cue_length=0;
}

static ROM_FN void audio_init(void) {
#ifdef CD_AUDIO
    transfer(ima_steps,decoding,sizeof(decoding));
#endif
    REG16(0x04000084)=128;
    silence();
}

static ROM_FN void play_cue(int id) {
#ifdef CD_AUDIO
    if (music.playing) { cd_fx(id); return; }
#endif
    const struct pcm *s=&sounds[id];
    volatile uint32_t *dma=(volatile uint32_t *)0x040000bc;
    dma[2]=0;
    REG16(0x04000102)=0;
    REG16(0x04000082)=MIX|0x0800;
    const int8_t *pcm=wave_bank+s->offset;
#ifdef CD_AUDIO
    if (id>=ACCEPT && id<=CANCEL && sfx_level!=10) {
        cue_length=0;
        if (!sfx_level) return;
        // Last four slots are unused by the reduced-volume menu demo.
        int8_t *buf=(int8_t *)(unpack_buffer+12*1152);
        sprite_index=-1;
        __builtin_memset(cached_view+12,0,4*sizeof(*cached_view));
        scale_pcm(buf,pcm,s->length);
        __builtin_memset(buf+s->length,0,8000);
        pcm=buf;
    }
#endif
    dma[0]=(uint32_t)pcm;
    dma[1]=0x040000a0;
    dma[2]=0xb6400004;
    REG16(0x04000100)=-s->period;
    REG16(0x04000102)=128;
    cue_start=cycles();
    cue_length=s->length*s->period;
}

static ROM_FN void update_cue(void) {
    if (cue_length && cycles()-cue_start>=cue_length) {
#ifdef CD_AUDIO
        if (music.playing) { cue_length=0; return; }
#endif
        REG16(0x04000102)=0;
        REG16(0x040000c6)=0;
        REG16(0x04000082)=MIX|0x0800;
        cue_length=0;
    }
}

static ROM_FN void engine_tick(int car,int rpm) {
    volatile uint32_t *dma=(volatile uint32_t *)0x040000c8;
    unsigned now=cycles();
    int high=rpm>100 || (rpm>83 && motor_id==car*2+1);
    int id=2*car+high;
    const struct pcm *s=&sounds[ENGINE+id];
    const int8_t *pcm=wave_bank+s->offset;
#ifdef CD_AUDIO
    if (!sfx_level) { motor_id=id; return; }
    if (volume_slots) pcm=motor_pcm[high];
#endif
    int period=motor_period[car][high][rpm];
    if (id!=motor_id) {
        dma[2]=0;
        REG16(0x04000106)=0;
        REG16(0x04000082)=MIX|0x8000;
        motor_pos=0;
    } else {
        motor_pos+=(now-motor_time)/motor_div;
    }
    motor_time=now;
    motor_div=period;
    if (id!=motor_id || motor_pos>=s->length) {
        // Each sample has a repeated tail beyond the loop point. This
        // covers the interval up to the next rendered frame, even at 64 kHz.
        while (motor_pos>=s->length) motor_pos-=s->length;
        dma[2]=0;
        dma[0]=(uint32_t)(pcm+(motor_pos&~3u));
        dma[1]=0x040000a4;
        dma[2]=0xb6400004;
    }
    REG16(0x04000104)=-period;
    if (motor_id!=id) REG16(0x04000106)=128;
    motor_id=id;
}

#ifdef CD_AUDIO
// PC fx_sink and the wreck burst use COLL/05 at 0x10000 and COLL/04
// at 0xe000. Keep one nearby CPU fall until the next audio update.
static ROM_FN void nearby_fall(const struct impact *m) {
    int x=m->x-player.x/UNIT,z=m->z-player.z/UNIT;
    if ((unsigned)(x+1500)>=3000 || (unsigned)(z+1500)>=3000) return;
    unsigned d=x*x+z*z;
    if (d>=1500*1500) return;
    unsigned gain=(m->kind==131 ? 768:672)*distance_gain(d)/1500;
    if (gain>storm.fall_gain) {
        storm.fall_gain=gain;
        storm.fall_cue=m->kind==131 ? SPLASH:EXPLOSION;
    }
}
static ROM_FN void play_fall(int local) {
    int water=impacts[0].kind==131;
    unsigned gain=local ? (water ? 768:672):storm.fall_gain;
    play_cue(local ? (water ? SPLASH:EXPLOSION):storm.fall_cue);
    if (music.playing) music.fx_gain=gain;
}
#endif

#ifdef CD_AUDIO
// PC ai.c calls race_control for every driver, so a rival's turbo sounds
// like the player's, attenuated with distance as in sound.c.
static ROM_FN unsigned rival_gain(int id,unsigned volume) {
    const struct opponent *o=cars_on_track+id-1;
    int dx=o->x-player.x/UNIT,dz=o->z-player.z/UNIT;
    if ((unsigned)(dx+1875)>=3750 || (unsigned)(dz+1875)>=3750) return 0;
    unsigned d=(dx*dx+dz*dz)*16/25;
    return d<1500*1500 ? volume*distance_gain(d)/1500 : 0;
}
static ROM_FN int distant_cue(unsigned *gain) {
    static int lit[6];
    static uint8_t halo;
    int cue=-1;
    unsigned best=0;
    for (int id=0;id<6;id++) {
        // PC wreck_halos plays DIV/03 twenty 36 Hz steps before the return.
        unsigned bit=1u<<id;
        int left=(int)impacts[id].until-(int)race.ticks;
        if (!race.running || !wrecked(id) || left>40) halo&=~bit;
        else if (!(halo&bit)) {
            halo|=bit;
            unsigned g=id ? rival_gain(id,672) : 672;
            if (g>best) { best=g; cue=HALO; }
        }
        if (!id || !duel) continue;
        if (boosts[id].lit==lit[id]) continue;
        lit[id]=boosts[id].lit;
        if (!race.running || race.ticks>=boosts[id].end) continue;
        unsigned g=rival_gain(id,768);
        if (g>best) { best=g; cue=TURBO+grid_model(id); }
    }
    *gain=best;
    return cue;
}
// PC control.c repeats the click every 30 steps while the key is held.
static ROM_FN int boost_click(void) {
    static unsigned next;
    if (!race.running || next>race.ticks+60) next=0;
    if (!drive.boost_key || drive.active || drive.charge<=2000 || drive.charge>=10000 ||
        race.ticks<next) return 0;
    next=race.ticks+60;
    return 1;
}
#endif

static ROM_FN void race_audio(void) {
    static int gear,boost,air,charge,slip;
    static unsigned hits;
#ifdef CD_AUDIO
    static int over;
#endif
    update_cue();
    if (FINISHED) {
#ifdef CD_AUDIO
        // PC keeps the engine and the field audible until the results.
        int crossed=!over,rolling=!RESULTS_DUE() && !PURSUIT && motor_id>=0;
        over=1;
        if (rolling) {
            unsigned ime=REG16(0x04000208);
            REG16(0x04000208)=0;
            int rev=(race.revs/10000)*2;
            engine_rev=rev<1 ? 1 : rev>199 ? 199:rev;
            engine_tick(selected,engine_rev);
            scaled_playing=volume_slots!=0;
            REG16(0x04000208)=ime;
        } else
#endif
        if (motor_id>=0) silence();
#ifdef CD_AUDIO
        cd_pump();
        cd_report();
        // PC hud.c cheers on the first step after the line.
        if (crossed && duel && !PURSUIT && grid_rank<=3) play_cue(CHEER);
        else if (PURSUIT && chase.burst) { play_cue(EXPLOSION); chase.burst=0; }
        else if (storm.touchdown==2) play_cue(CRUSH);
        else if (storm.crunch) play_cue(IMPACT);
        else if (storm.fall_gain) play_fall(0);
        else if (!cue_length && storm.touchdown) play_cue(LAND);
        storm.fall_gain=storm.land_gain=storm.impact_gain=storm.crunch=storm.touchdown=storm.spring=0;
#endif
        return;
    }
#ifdef CD_AUDIO
    over=0;
    // PC race/sound.c truncates the percentage before doubling it.
    int rpm=(race.revs/10000)*2;
    if (rpm<1) rpm=1;
    if (rpm>199) rpm=199;
    engine_rev=rpm;
#else
    static int rpm;
    int rev=(int)speed*(drive.gear==2 ? 1 : 2);
    if (drive.active) rev+=26;
    if (rev>199) rev=199;
    if (!race.running || motor_id<0) rpm=rev;
    rpm+=(rev-rpm)/3;
#endif
    if (!race.running || motor_id<0) {
        gear=drive.gear;
        hits=rival.contacts;
        charge=drive.charge;
        boost=air=slip=0;
    }
#ifdef CD_AUDIO
    if (volume_slots) {
        unsigned ime=REG16(0x04000208);
        REG16(0x04000208)=0;
        engine_tick(selected,rpm);
        scaled_playing=1;
        REG16(0x04000208)=ime;
    } else
#endif
    engine_tick(selected,rpm);
    int sliding=player.slipping && speed>35 && (drive.brake ||
                player.lateral>Q20(3) || player.lateral< -Q20(3));
#ifdef CD_AUDIO
    unsigned far_gain;
    int far=distant_cue(&far_gain),click=boost_click();
    // The player's own cues may replace a rival's horn halfway through.
    int idle=!cue_length || cue_far;
    if (PURSUIT && chase.burst) {
        chase.burst=0;
        int dx=player.x/UNIT-chase.x,dz=player.z/UNIT-chase.z;
        if ((unsigned)(dx+1400)<2800 && (unsigned)(dz+1400)<2800) play_cue(EXPLOSION);
    }
    else if (wall_hit && wrecked(0) && impacts[0].kind!=304) play_fall(1);
    else if (storm.boom) { play_cue(THUNDER); storm.boom=0; }
    else if (wall_hit && airborne==LOFTED && impacts[0].kind==TWISTER) play_cue(TORNADO_HIT);
    else if (storm.touchdown==2) play_cue(CRUSH);
    else if (storm.spring) play_cue(RECOVER);
    else if (storm.crunch) play_cue(IMPACT);
    else if (storm.clatter) { play_cue(BUMP); storm.clatter=0; }
    else
#endif
    if (drive.active && !boost) play_cue(TURBO+selected);
    else if (wall_hit) play_cue(IMPACT);
#ifdef CD_AUDIO
    else if (storm.touchdown==3) play_cue(LAND);
#else
    else if (air && !airborne) play_cue(LAND);
#endif
    else if (duel && hits!=rival.contacts) play_cue(BUMP);
#ifdef CD_AUDIO
    else if (storm.fall_gain) play_fall(0);
    else if (idle && storm.touchdown) play_cue(LAND);
    else if (idle && charge<10000 && drive.charge==10000) play_cue(READY);
    else if (idle && click) play_cue(CLICK);
    else if (idle && gear!=drive.gear) play_cue(SHIFT);
    else if ((!cue_length || (far==HALO && idle)) && far>=0) {
        play_cue(far);
        if (music.playing) music.fx_gain=far_gain;
        cue_far=1;
    }
    else if (!cue_length && storm.rumble) play_cue(RUMBLE);
#else
    else if (!cue_length && charge<10000 && drive.charge==10000) play_cue(READY);
#endif
#ifndef CD_AUDIO
    else if (!cue_length && sliding && !slip && !airborne) play_cue(SKID);
    else if (!cue_length && gear!=drive.gear) play_cue(SHIFT);
#endif
    wall_hit=0;
    gear=drive.gear;
    charge=drive.charge;
    slip=sliding;
    boost=drive.active;
    air=airborne;
    hits=rival.contacts;
#ifdef CD_AUDIO
    storm.fall_gain=storm.land_gain=storm.impact_gain=storm.crunch=storm.touchdown=0;
    storm.spring=storm.rumble=0;
    cd_pump();
    cd_report();
#endif
}
