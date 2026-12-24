// Direct Sound A streams CD music, scenery, a rival, road and effects.
// The continuously retuned player engine remains on FIFO B.
#pragma once
#include "rain_voice.h"
struct scene_range { uint16_t actor,actors,voice,voices; };
struct keyframe { int16_t x,y,z,ax,ay,az; };
struct source { unsigned start,size; uint16_t key,count,number,id; };
extern const struct scene_range scenes[7];
extern const struct keyframe motion[];
extern const uint32_t motion_inv[];
// One multiply-high replaces a software division per animated placement.
// The reciprocal rounds down by at most 1/2^32, so one correction suffices.
static inline __attribute__((always_inline)) unsigned motion_frame(unsigned t,unsigned count) {
    unsigned q=(uint64_t)t*motion_inv[count]>>32;
    unsigned r=t-q*count;
    return r>=count ? r-count:r;
}
extern const struct source voices[];
extern const int8_t local_sound[];
extern const uint8_t cd_audio[], stage_music[7];
extern const struct song { unsigned offset,samples; } tracks[7];
extern const int32_t ima_steps[89*16];

// Eight LCD refreshes plus the FIFO's read-ahead. Account for a late
// frame on both sides of the wrap when sizing the mirrored tail.
enum { CD_PERIOD=2048, RING=16384, LEAD=1152, WRAP_LIMIT=1900 };
static ROM_FN void silence(void);
static int8_t mix[RING+WRAP_LIMIT+2*LEAD+32] __attribute__((aligned(4)));
static int32_t decoding[89*16];
static struct stream {
    unsigned base,written,pos,elapsed,missed,rollovers;
    int playing,track,predictor,index,random_cd,muted;
    const int8_t *effect;
    unsigned fxstep,fxpos,fxlen,fx_gain;
    int ambient,gain;
    // Keep the road cursor even when a rival takes the main PCM slot.
    const int8_t *road,*road_last;
    unsigned road_step,road_end,road_gain,road_pos;
    int extra_scene,scene_gain,road_main,last_road_main;
    const int8_t *motor;
    unsigned mlen,mpos,mstep;
    const int8_t *motor_last;
    struct skid_source {
        int x,z;
        unsigned until,slot,surface,start;
    } slides[5];
    unsigned slide_until,slide_owner,slide_start,slide_phase,slide_age;
    struct cpu_motor {
        uint16_t rpm;
        uint8_t high,wait;
    } drivers[5];
} music;

// Use the free-running clock, never advance the simulation RNG.
// Reserve track 8 for the ending. Latch a draw until the next race.
static ROM_FN int draw_cd(void) {
    static unsigned previous;
    unsigned next=2+(cycles()>>5)%(previous ? 5:6);
    if (previous && next>=previous) ++next;
    previous=next;
    return next;
}

static ROM_FN void cd_reset(void) {
    if (music.playing) silence();
    music=(struct stream){.ambient=-1};
}

static int cue_far;
static ROM_FN void cd_fx(int id) {
    // race/phys.c selects COLL/03 for body and wall contacts. Leave
    // COLL/00 available to other IMPACT callers without a contact gain.
    unsigned gain=768;
    if (id==IMPACT && storm.impact_gain) {
        id=BUMP;
        gain=storm.impact_gain;
    } else if (id==LAND && storm.land_gain) gain=storm.land_gain;
    else if (id==SHIFT) gain=624; // 0xd000
    else if (id==CLICK) gain=240; // 0x5000
    cue_far=0;
    const struct pcm *s=&sounds[id];
    music.fx_gain=gain;
    music.fxpos=0;
    music.fxstep=(CD_PERIOD<<16)/s->period;
    music.fxlen=s->length;
    music.effect=wave_bank+s->offset;
    cue_start=cycles();
    cue_length=s->length*s->period;
}

extern const int8_t rolling0[],rolling1[];
extern const unsigned roll_len0,roll_len1;
extern const int8_t ghost_pcm[];
extern const unsigned ghost_len;
extern const int8_t skid_pcm[];
extern const struct skid_clip { uint16_t offset,length,rate,gain; } skid_bank[10];
static int engine_rev;
extern const uint8_t motor_gain[11][2][200];
// PC 0x444fa0, 0x4452c0. Use the main loop when no positional voice
// is active, otherwise overlay the same road PCM after decoding.
static ROM_FN void road_voice(void) {
    music.road=NULL;
    music.road_main=0;
    if (!race.running || wrecked(0) || FINISHED) return;
    unsigned rear=chassis->material[2];
    unsigned k=rear<30 ? rear%10 : 9;
    unsigned v=kmh(player.speed);
    if (v>300) v=300;
    const int8_t *p;
    unsigned gain=0,len=0,step=0;
    p=NULL;
    if (!airborne && !lift && k<2 && v>0) {
        unsigned base=k ? 24576 : 16384;
        gain=(base*v)/25600;
        if (gain>96) gain=96;
        p=k ? rolling1:rolling0;
        len=k ? roll_len1:roll_len0;
        step=(base+100*v)*2; // 16.16 at 8192 Hz, decimated by four
    }
    if (motor_id>=0 && engine_rev>=1 && engine_rev<200) {
        int high=!(motor_id&1);
        unsigned volume=motor_gain[selected][high][engine_rev-1];
        if (volume>gain) {
        const struct pcm *s=&sounds[ENGINE+selected*2+high];
        p=wave_bank+s->offset;
        len=s->length>65535 ? 65535:s->length;
        step=(CD_PERIOD<<16)/motor_period[selected][high][engine_rev];
        gain=volume;
        }
    }
    if (storm.skid && !airborne && !lift) {
        const struct skid_clip *s=skid_bank+storm.skid-1;
        if (s->gain>gain) {
            p=skid_pcm+s->offset;
            len=s->length;
            gain=s->gain;
            // 42bc80: onset, then sustained pitch at 36 Hz. PCM /4.
            step=(s->rate+v*(race.ticks-storm.skid_start<2 ? 100:25))*2;
        }
    }
    if (!gain) return;
    if (music.road_last!=p) {
        music.road_last=p;
        music.road_pos=0;
    }
    music.road=p;
    if (music.gain) {
        music.road_gain=gain;
        music.road_step=step;
        music.road_end=len<<16;
        return;
    }
    music.road_main=1;
    music.motor=p;
    music.mstep=step; music.mlen=len; music.gain=gain;
    music.ambient=-1;
}

#ifdef SIX_CARS
extern const uint16_t engine_index[3][256];
// PC 4134e0. Return zero for requests up to 80 percent, which all
// follow wheel speed. The speed correction stops at 120+60*0.6 km/h.
static ROM_FN int airborne_throttle(int id,unsigned index,unsigned kmh) {
    if (cpu_braking[id]) return 0;
    unsigned node=plan_node(id,index);
    unsigned k=air_rank[node*3+difficulty];
    const uint16_t *cut=air_cut+20*(kmh<156 ? kmh:156);
    if (k>=cut[19]) return 100;
    if (k<cut[0]) return 0;
    unsigned lo=0,hi=19;
    while (hi-lo>1) {
        unsigned mid=(lo+hi)>>1;
        if (k>=cut[mid]) lo=mid;
        else hi=mid;
    }
    return 81+lo;
}
// PC race_gearbox (444e20) and control.c. Keep the five transmissions
// running at 36 Hz even when a locomotive owns the positional voice.
static ROM_FN void rival_engines(unsigned now) {
    for (int i=0;i<5;i++) {
        const struct opponent *o=cars_on_track+i;
        if (o->finish && (!crossed_line(o) || !o->pace)) continue;
        struct cpu_motor *m=music.drivers+i;
        if (wrecked_at(i+1,now)) {
            *m=(struct cpu_motor){0};
            continue;
        }
        unsigned v=(o->pace*3050u)>>16;
        // step_car asks for a gear before race_control computes revs.
        unsigned entry=engine_index[difficulty][v>255 ? 255:v];
        unsigned want=entry>>8;
        if (m->high==want) m->wait=0;
        else if (++m->wait>30) m->high=want;
        unsigned idx=entry&255;
        // 450 units per percent makes both AI anchors exact:
        // 66*450 / {100,135} (g_ai_curves, 492988).
        int rpm=m->rpm;
        if (m->high || idx<=150) {
            // PC control.c free-revs airborne cars only above 80% throttle.
            int throttle=0;
            if (o->lift || flights[i+1].mode==WEATHER_AIR || flights[i+1].mode==GAP_AIR)
                throttle=airborne_throttle(i+1,o->phase>>13,v);
            if (throttle>80)
                rpm+=(throttle*450-rpm)/6;
            else rpm=idx*(m->high ? 220:297);
        }
        if (v<60 && now<music.slides[i].until) rpm+=(45000-rpm)/6;
        m->rpm=rpm;
    }
}
#endif

static ROM_FN unsigned distance_gain(unsigned d) {
    unsigned root=0;
    for (int b=1024;b;b>>=1)
        if ((root+b)*(root+b)<=d) root+=b;
    return 1500-root;
}

static ROM_FN void closest_source(void) {
    const struct scene_range *scene=scenes+circuit;
    int x=player.x/UNIT,z=player.z/UNIT;
    if (TV_ACTIVE) {
        const struct opponent *o=cars_on_track+tv_driver-1;
        x=o->x;
        z=o->z;
    }
    int best=-1;
    unsigned d=1500*1500;
    int t=(race.ticks+after_finish)/2;
    for (int i=scene->voice;i<scene->voice+scene->voices;i++) {
        const struct source *s=voices+i;
        const struct keyframe *key=motion+s->key+(s->count==1 ? 0 : motion_frame(t,s->count));
        int dx=x-key->x,dz=z-key->z;
        if ((unsigned)(dx+1500)>=3000 || (unsigned)(dz+1500)>=3000) continue;
        unsigned r=dx*dx+dz*dz;
        // A passing locomotive takes precedence over static scenery.
        if (s->number==3 && (circuit==2 || circuit==5)) r/=4;
        if (r<d) { d=r; best=i; }
    }
    int rival_id=-1;
    unsigned scene_d=d;
    music.scene_gain=0;
#ifdef SIX_CARS
    if (race.running && (duel || (ghost_match && ghost_audible && !FINISHED &&
        race.ticks<(unsigned)ghost_time && !wrecked(0)))) {
        if (duel) d=1500*1500;
        for (int i=0;i<(duel ? DRIVERS-1 : 1);i++) {
            const struct opponent *o=cars_on_track+i;
            if ((o->finish && (!crossed_line(o) || !o->pace)) ||
                (duel && wrecked_at(i+1,race.ticks+after_finish))) continue;
            int dx=x-o->x,dz=z-o->z;
            if ((unsigned)(dx+1875)>=3750 || (unsigned)(dz+1875)>=3750) continue;
            unsigned r=dx*dx+dz*dz;
            // 4452c0 scales engine distance by 0.8, unlike the ghost.
            if (duel) r=r*16/25;
            if (r<d) { d=r; rival_id=i; }
        }
    }
#endif
    if (rival_id<0) d=scene_d;
    else if (best>=0) {
        music.extra_scene=best;
        music.scene_gain=distance_gain(scene_d)*144/1500;
    }
    music.ambient=rival_id>=0 ? -1 : best;
    if (circuit==2 && storm.amount && !FINISHED && 2*storm.amount>music.scene_gain) {
        music.extra_scene=RAIN_VOICE;
        music.scene_gain=2*storm.amount;
    }

    music.motor=NULL;
    if (best<0 && rival_id<0) { music.gain=0; return; }
    unsigned attenuation=distance_gain(d);
    music.gain=attenuation*144/1500;
#ifdef SIX_CARS
    if (rival_id>=0) {
        if (!duel) {
            // PC fixed 0x55f0 Hz and peak volume 35000/65536.
            music.gain=attenuation*137/1500;
            music.motor=music.gain ? ghost_pcm : NULL;
            music.mlen=ghost_len;
            music.mstep=(0x55f0*8+1)/3;
            return;
        }
        // One positional PCM channel. Play the louder ENGINE.INF loop.
        unsigned rev=music.drivers[rival_id].rpm/450*2;
        if (!rev) rev=1;
        if (rev>199) rev=199;
        int car=grid_model(rival_id+1);
        unsigned low=motor_gain[car][0][rev-1], loud=motor_gain[car][1][rev-1];
        int high=loud>low;
        music.gain=music.gain*(high ? loud:low)/100;
        const struct pcm *s=&sounds[ENGINE+2*car+high];
        const int8_t *motor=wave_bank+s->offset;
        music.motor=motor;
        music.mlen=s->length<65536 ? s->length : 65535;
        music.mstep=(CD_PERIOD<<16)/motor_period[car][high][rev];
        if (!music.gain) music.motor=NULL;
    }
#endif
}

// IMA codes are high nibble first. Each table entry packs the signed
// prediction delta and the next step table offset. The generator verifies
// with audioop that no sample needs predictor saturation.
// One specialised loop per combination of ambient sound and effect. Each
// run stops at the end of the song, of the ambient loop or of the effect,
// so the loop body tests nothing else and keeps its state in registers.
#define MIX_LOOP(AMB,FX) \
    for (int8_t *stop=out+run;out<stop;out++) { \
        unsigned code=data[pos>>1]; \
        code=(pos++&1) ? code&15 : code>>4; \
        int word=table[index+code]; \
        index=word&2047; \
        sample+=word>>11; \
        int value=sample>>9; \
        if (AMB) { value+=(motor[mp>>16] * gain)>>8; mp+=mstep; } \
        if (FX) { value+=effect[fx>>16]*fx_gain/1024; fx+=fxstep; } \
        if (value>127) value=127; \
        if (value< -128) value=-128; \
        *out=value; \
    }
static __attribute__((noinline,optimize("O2")))
void mix_samples(int8_t *out,unsigned n,int gain,int fx_gain) {
    const struct song *song=tracks+music.track-2;
    const uint8_t *data=cd_audio+song->offset;
    const unsigned total=song->samples;
    const int looping=music.track!=8;
    const int32_t *table=decoding;
    int sample=music.predictor,index=music.index;
    unsigned pos=music.pos, fx=music.fxpos;
    const unsigned fxstep=music.fxstep, fxlen=music.fxlen;
    const int8_t *effect=music.effect;
    const int8_t *motor=music.motor;
    unsigned mstep=music.mstep, mend=music.mlen<<16;
    unsigned mp=music.mpos;
    if (motor && mp>=mend) mp=0;
    if (gain && !motor) {
        const struct source *s=voices+music.ambient;
        motor=local_sound+s->start;
        mp=(music.elapsed%s->size)<<16;
        mstep=65536;
        mend=s->size<<16;
    }
    music.elapsed+=n;
    while (n) {
        if (pos>=total) {
            if (!looping) {
                __builtin_memset(out,0,n);
                break;
            }
            pos=sample=index=0;
        }
        unsigned run=total-pos<n ? total-pos : n;
        // Most runs fit entirely in their PCM loops. ARM7 has no divider.
        if (motor && (uint64_t)mstep*run>mend-mp) {
            unsigned k=(mend-mp-1)/mstep+1; // Rounded up; mp<mend here.
            if (k<run) run=k;
        }
        int on=(fx>>16)<fxlen;
        if (on && (uint64_t)fxstep*run+fx>((uint64_t)fxlen<<16)) {
            uint64_t left=((uint64_t)fxlen<<16)-fx;
            uint64_t k=(left+fxstep-1)/fxstep;
            if (k<run) run=k;
        }
        if (motor && gain) {
            if (on) MIX_LOOP(1,1) else MIX_LOOP(1,0)
            if (mp>=mend) mp-=mend;
        } else {
            if (on) MIX_LOOP(0,1) else MIX_LOOP(0,0)
        }
        n-=run;
    }
    music.fxpos=fx;
    if (music.motor) music.mpos=mp;
    if ((fx>>16)>=fxlen) music.fxlen=0;
    music.pos=pos;
    music.index=index;
    music.predictor=sample;
}
#undef MIX_LOOP

// PC 42bc80 starts the rear voice using material % 10, then compares
// material % 9 on successive updates. One sample of the AI spans 5 ticks.
static ROM_FN void slide_source(int i,unsigned m,int x,int z) {
    struct skid_source *r=music.slides+i;
    unsigned surface=m%9;
    if (!r->until || race.ticks>r->until || r->surface!=surface) {
        r->slot=race.ticks<=r->until && r->until ? surface:m%10;
        r->start=race.ticks;
    }
    r->surface=surface;
    r->x=x; r->z=z;
    music.slide_until=r->until=race.ticks+5;
}

extern __attribute__((long_call)) unsigned overlay_pcm(int8_t *out,unsigned n,
    const int8_t *pcm,unsigned pos,unsigned step,unsigned end,int gain);

// Extra mono voice on FIFO A. Leave the CD, engine, train and one-shot
// cursors alone. Only pay for the PCM pass while a rear axle is sliding.
static ROM_FN void mix_slide(int8_t *out,unsigned count) {
    unsigned best=0,owner=0;
    int x=player.x/UNIT,z=player.z/UNIT;
    for (int i=0;i<5;i++) {
        const struct skid_source *r=music.slides+i;
        if (race.ticks>=r->until ||
            (cars_on_track[i].finish && (!crossed_line(cars_on_track+i) || !cars_on_track[i].pace)) ||
            cars_on_track[i].lift || flights[i+1].mode || wrecked(i+1)) continue;
        unsigned gain=skid_bank[r->slot].gain;
        if (!gain) continue;
        // 43e710: 1 - (0.8 * distance) / 1500. Reserve half the
        // original level for headroom over the other PCM voices.
        int dx=r->x-x,dz=r->z-z;
        if ((unsigned)(dx+1875)>=3750 || (unsigned)(dz+1875)>=3750) continue;
        unsigned d=dx*dx+dz*dz,root=0;
        if (d>=1875*1875) continue;
        for (unsigned b=1024;b;b>>=1)
            if ((root+b)*(root+b)<=d) root+=b;
        gain=gain*(1875-root)/3750;
        if (gain>best) { best=gain; owner=i; }
    }
    best=(best*sfx_level+5)/10;
    if (!best) return;
    const struct skid_source *r=music.slides+owner;
    const struct skid_clip *s=skid_bank+r->slot;
    const int8_t *pcm=skid_pcm+s->offset;
    unsigned end=s->length<<16;
    if (music.slide_owner!=owner+1 || music.slide_start!=r->start) {
        music.slide_owner=owner+1;
        music.slide_start=r->start;
        music.slide_phase=0;
        music.slide_age=(race.ticks-r->start)*8192/72;
    }
    unsigned v=(cars_on_track[owner].pace*3050)>>16;
    unsigned pos=music.slide_phase;
    // At 8192 Hz the first 36 Hz control interval spans 228 samples.
    while (count) {
        unsigned n=count,step;
        if (music.slide_age<228) {
            step=(s->rate+v*100)*2;
            if (n>228-music.slide_age) n=228-music.slide_age;
        } else step=(skid_bank[r->surface].rate+v*25)*2;
        music.slide_age+=n;
        count-=n;
        pos=overlay_pcm(out,n,pcm,pos,step,end,best);
        out+=n;
    }
    music.slide_phase=pos;
}

extern __attribute__((long_call)) unsigned overlay_both(int8_t *out,unsigned n,
    const int8_t *pcm,unsigned pos,unsigned step,unsigned end,int gain,
    const int8_t *scene,const int8_t *stop,const int8_t *base,int volume);

static ROM_FN void overlay_road(int8_t *out,unsigned n) {
    int gain=(music.road_gain*sfx_level+5)/10;
    if (music.scene_gain) {
        const struct source *s=voices+music.extra_scene;
        const int8_t *base=local_sound+s->start;
        music.road_pos=overlay_both(out,n,music.road,music.road_pos,music.road_step,
            music.road_end,gain,base+(music.elapsed-n)%s->size,base+s->size,base,
            (music.scene_gain*sfx_level+5)/10);
    } else {
        music.road_pos=overlay_pcm(out,n,music.road,music.road_pos,music.road_step,
                                    music.road_end,gain);
    }
}

static ROM_FN void overlay_scene(int8_t *out,unsigned n) {
    const struct source *s=voices+music.extra_scene;
    const int8_t *pcm=local_sound+s->start;
    unsigned pos=(music.elapsed-n)%s->size;
    int gain=(music.scene_gain*sfx_level+5)/10;
    overlay_pcm(out,n,pcm,pos<<16,65536,s->size<<16,gain);
}

static ROM_FN void fill_audio(int8_t *out,unsigned n) {
    mix_samples(out,n,(music.gain*(int)sfx_level+5)/10,(music.fx_gain*sfx_level+5)/10);
    if (music.road) {
        if (music.road_main) music.road_pos=music.mpos;
        else overlay_road(out,n);
    }
    if (music.scene_gain && (!music.road || music.road_main)) overlay_scene(out,n);
    if (race.ticks<music.slide_until && duel && race.running && !FINISHED)
        mix_slide(out,n);
}

static ROM_FN void cd_pump(void) {
    // Championship music continues through the tables. The PC starts
    // the non-looping CD finale only on entry to the trophy screen.
    int finale=FINISHED && season.league && result_page==3 && !cup_retry();
    if (chosen_track!=CD_RANDOM) music.random_cd=0;
    else if (!music.random_cd) music.random_cd=draw_cd();
    int track=finale ? 8 : music.random_cd ? music.random_cd :
              chosen_track ? chosen_track+1 : stage_music[circuit];
    volatile uint32_t *dma=(volatile uint32_t *)0x040000bc;
    if (music.track!=track || music.muted!=cd_off) {
        music.muted=cd_off;
        music.track=track;
        music.playing=music.pos=music.index=music.predictor=music.fxlen=0;
    }
    if (!FIELD_LIVE) {
        music.ambient=-1; music.gain=music.scene_gain=0; music.motor=music.road=NULL;
    }
    else { closest_source(); road_voice(); }
    if (music.motor && (music.motor_last!=music.motor || music.last_road_main!=music.road_main)) {
        music.mpos=music.road_main ? music.road_pos:0;
        music.last_road_main=music.road_main;
        music.motor_last=music.motor;
    }
    unsigned read=(cycles()-music.base)/CD_PERIOD;
    if (music.playing && read+32>music.written) {
        music.missed++;
        music.playing=0;
    }
    if (!music.playing) {
        // With predictor and index reset, a zero first row holds the
        // decoder at silence. Keep all other voices and the hot loop intact.
        // Restore the row on every unmuted start, including after a reset.
        if (music.muted) __builtin_memset(decoding,0,16*sizeof(int32_t));
        else transfer(ima_steps,decoding,16*sizeof(int32_t));
        REG16(0x04000102)=0;
        dma[2]=0;
        REG16(0x04000082)=MIX|0x0800;
        cue_length=0;
        music.written=LEAD;
        fill_audio(mix,LEAD);
        dma[0]=(uint32_t)mix;
        dma[1]=0x040000a0;
        dma[2]=0xb6400004;
        REG16(0x04000100)=-CD_PERIOD;
        music.base=cycles();
        REG16(0x04000102)=128;
        music.playing=1;
        return;
    }
    if (read>=RING) {
        // Avoid retargeting the DMA during a 16-sample refill. If the
        // LCD and FIFO clocks align, use the extra tail until they drift.
        unsigned phase=read&15;
        if ((phase<3 || phase>10) && read<RING+WRAP_LIMIT) goto fill;
        // DMA reads two 16-byte bursts ahead. The decoded tail continues
        // past the boundary while we wait for the next finished frame.
        dma[2]=0;
        read-=RING;
        dma[0]=(uint32_t)(mix+(read&~15u)+32);
        dma[2]=0xb6400004;
        music.base+=RING*CD_PERIOD;
        music.written-=RING;
        music.rollovers++;
    }
fill:
    if (music.written<read+LEAD) {
        fill_audio(mix+music.written,read+LEAD-music.written);
        // Mirror the tail before DMA wraps back to the start.
        if (read+LEAD>RING) {
            unsigned first=music.written>RING ? music.written : RING;
            __builtin_memcpy(mix+(first-RING),mix+first,read+LEAD-first);
        }
        music.written=read+LEAD;
    }
}

// A frame with several close cars behind scenery can outlast the normal
// audio service interval. Refill during the depth pass only when needed.
static ROM_FN void cd_during_render(void) {
    if (music.playing && FIELD_LIVE &&
        (cycles()-music.base)/CD_PERIOD+LEAD/2>=music.written) cd_pump();
}

static ROM_FN void cd_report(void) {
    volatile unsigned *out=(volatile unsigned *)0x02000200;
    out[0]=music.muted ? 0:music.track;
    out[1]=music.pos;
    out[2]=music.missed;
    out[3]=music.rollovers;
    out[4]=music.ambient<0 ? 0 : 400+voices[music.ambient].number;
    out[5]=music.gain;
    out[6]=music.fxlen;
    out[7]=music.elapsed;
}

