#pragma once
// Seven time trials plus one spare slot for atomic replacement.
enum { G_BANK=15872, G_HEADER=16, G_MAX=(G_BANK-G_HEADER)/8, G_STEP=16, G_SLOT=G_BANK/4, G_POINTS=(G_SLOT-G_HEADER)/8 };
struct ghost_point { int16_t x,z,h; uint16_t pose; };
_Static_assert(sizeof(struct ghost_point)==8,"ghost format");
// The diagnostic mailbox ends at 0x02007ffc. Tour builds use the same
// scratch space, so recording is only enabled after the normal boot.
#define G_BUFFER ((struct ghost_point *)0x02003000)
#define G_SAVE ((volatile uint8_t *)0x0e000400)
static int ghost_on,ghost_match,ghost_bank,ghost_serial,ghost_time,ghost_saved;
static unsigned ghost_target;
static unsigned ghost_key;
static int ghost_slots[7],ghost_legacy,ghost_step;
static int ghost_audible;
_Static_assert(G_SLOT*8+1024==32768,"SRAM layout");
static ROM_FN int ghost_stride(unsigned t) {
    return 1+(t-1)/((G_POINTS-1)*G_STEP);
}

static ROM_FN unsigned ghost_hash(const volatile uint8_t *p,int n) {
    unsigned h=2166136261u;
    for (int j=1;j<12+n*8;j++) h=(h^p[j])*16777619u;
    return h;
}
static ROM_FN unsigned ghost_word(const volatile uint8_t *s) {
    unsigned v=0;
    for (int j=0;j<4;j++) v|=(unsigned)s[j]<<(8*j);
    return v;
}
static ROM_FN void ghost_load(void) {
    ghost_on=1;
    ghost_legacy=0;
    for (int i=0;i<7;i++) ghost_slots[i]=-1;
    // Do not mix stale v1 records with a successfully migrated directory.
    for (int version=2;version>=1;version--) {
        int found=0;
        for (int i=0;i<8;i+=version==2 ? 1:4) {
            const volatile uint8_t *p=G_SAVE+i*G_SLOT;
            if (p[0]!='G' || p[1]!=version || p[3]!='T' || p[4]>=7 || p[5]>=11) continue;
            unsigned t=ghost_word(p+8);
            if (!t || t>(G_MAX-1)*G_STEP) continue;
            int step=version==2 ? ghost_stride(t)*G_STEP:G_STEP;
            int n=(t+step-1)/step+1;
            if (ghost_hash(p,n)!=ghost_word(p+12+8*n)) continue;
            int prev=version==1 ? ghost_legacy-1:ghost_slots[p[4]];
            if (prev>=0 && (uint8_t)(p[2]-G_SAVE[prev*G_SLOT+2])>=128) continue;
            if (version==1) {
                if (prev>=0) ghost_slots[G_SAVE[prev*G_SLOT+4]]=-1;
                ghost_legacy=i+1;
            }
            ghost_slots[p[4]]=i;
            found=1;
        }
        if (found) break;
    }
}
// PC keeps one ghost per track whatever the car, class or options.
// Only the circuit and the mirror change the route.
static ROM_FN unsigned ghost_id(void) {
    return circuit | (selected<<8) | (field_class<<16) | (!!mirror<<24) |
           (!!no_weather<<25) | (!!no_obstacles<<26) | (!!auto_acc<<27) | (manual_box<<28);
}
static ROM_FN void ghost_capture(int i) {
    int up=lift>126 ? 63 : lift>0 ? (lift+1)/2 : 0;
    // A replay can use a different camera. Record the true elevation
    // for ballistic motion. Legacy pixel offsets still decode as before.
    int altitude=height;
    if (airborne==1 || airborne==LOFTED) {
        altitude=body_altitude(0);
        up=0;
    }
    G_BUFFER[i]=(struct ghost_point){player.x/UNIT,player.z/UNIT,altitude,
                                      (direction()&1023)|(up<<10)};
}
static ROM_FN void ghost_start(void) {
    ghost_audible=0;
    ghost_saved=0;
    ghost_bank=ghost_on && (unsigned)circuit<7 ? ghost_slots[circuit]:-1;
    ghost_time=ghost_serial=0;
    if (ghost_bank>=0) {
        const volatile uint8_t *p=G_SAVE+G_SLOT*ghost_bank;
        ghost_time=ghost_word(p+8);
        ghost_key=ghost_word(p+4);
        ghost_serial=p[2];
        ghost_step=ghost_legacy ? G_STEP:G_STEP*ghost_stride(ghost_time);
    }
    ghost_match=ghost_on && !duel && ghost_bank>=0 && !((ghost_key^ghost_id())&0x010000ff);
    ghost_target=ghost_match ? ghost_time : 0;
    if (!duel) save_error=0;
    if (ghost_on && !duel) ghost_capture(0);
}
// Copy from the recording buffer or a non-overlapping legacy SRAM bank.
// Always include the actual finish point, even on a partial final interval.
static ROM_FN int ghost_write(int bank,unsigned key,unsigned t,int serial,
                              const volatile uint8_t *data) {
    unsigned stride=ghost_stride(t), last=(t+G_STEP-1)/G_STEP;
    int n=(last+stride-1)/stride+1;
    volatile uint8_t *p=G_SAVE+G_SLOT*bank;
    p[0]=0;
    p[1]=2; p[2]=serial; p[3]='T';
    for (int j=0;j<4;j++) { p[4+j]=key>>(8*j); p[8+j]=t>>(8*j); }
    if (p[1]!=2 || p[2]!=(uint8_t)serial || p[3]!='T' ||
        ghost_word(p+4)!=key || ghost_word(p+8)!=t) return 0;
    unsigned h=ghost_hash(p,0);
    for (int k=0;k<n;k++) {
        unsigned src=k==n-1 ? last:k*stride;
        for (int j=0;j<8;j++) {
            uint8_t b=data[8*src+j];
            p[12+8*k+j]=b;
            h=(h^b)*16777619u;
        }
    }
    for (int j=0;j<4;j++) p[12+8*n+j]=h>>(8*j);
    if (ghost_word(p+12+8*n)!=h || ghost_hash(p,n)!=h) return 0;
    p[0]='G';
    return p[0]=='G';
}
static ROM_FN void ghost_commit(void) {
    unsigned t=race.ticks;
    if (!ghost_on || duel || circuit>=7 || !t || t>(G_MAX-1)*G_STEP ||
        (ghost_match && t>=(unsigned)ghost_time)) return;
    if (ghost_legacy) {
        int old=ghost_legacy-1, dst=old^4;
        const volatile uint8_t *p=G_SAVE+G_SLOT*old;
        if (!ghost_write(dst,ghost_word(p+4),ghost_word(p+8),p[2],p+12)) {
            save_error=1; return;
        }
        ghost_slots[p[4]]=dst;
        ghost_legacy=0;
        if (ghost_bank==old) {
            ghost_bank=dst;
            ghost_step=G_STEP*ghost_stride(ghost_time);
        }
    }
    unsigned used=0;
    for (int i=0;i<7;i++) if (ghost_slots[i]>=0) used|=1u<<ghost_slots[i];
    int bank=0;
    while (used&(1u<<bank)) bank++;
    ghost_capture((t+G_STEP-1)/G_STEP);
    unsigned key=ghost_id();
    if (!ghost_write(bank,key,t,ghost_serial+1,(const uint8_t *)G_BUFFER)) {
        save_error=1; return;
    }
    ghost_saved=1; ghost_slots[circuit]=ghost_bank=bank;
    ghost_serial=(uint8_t)(ghost_serial+1);
    ghost_time=t; ghost_key=key; ghost_step=G_STEP*ghost_stride(t);
}
static ROM_FN void ghost_project(void) {
    ghost_audible=0;
    struct opponent *o=cars_on_track;
    o->scale=0;
    if (!race.running || FINISHED || race.ticks>=(unsigned)ghost_time) return;
    // ceil(2^21 / stride) is exact after truncation for ticks/16 <= 1981.
    // Avoid a second software divide per replay frame on ARM7.
    static const unsigned inverse[]={0,2097152,1048576,699051,524288,419431};
    unsigned k=((race.ticks/G_STEP)*inverse[ghost_step/G_STEP])>>21;
    const volatile uint8_t *p=G_SAVE+G_SLOT*ghost_bank+12+8*k;
    struct ghost_point pair[2];
    for (int i=0;i<16;i++) ((uint8_t *)pair)[i]=p[i];
    struct ghost_point a=pair[0],b=pair[1];
    int dt=ghost_time-k*ghost_step;
    if (dt>ghost_step) dt=ghost_step;
    int f=(race.ticks-k*ghost_step)*256/dt;
    // Hide the teleport across a recovery, including changes of deck.
    int dx=b.x-a.x,dz=b.z-a.z;
    if (dx>600 || dx< -600 || dz>600 || dz< -600) return;
    o->x=a.x+((dx*f)>>8);
    o->z=a.z+((dz*f)>>8);
    o->h=a.h+(((b.h-a.h)*f)>>8);
    o->angle=(a.pose+(((((b.pose-a.pose+512)&1023)-512)*f)>>8))&1023;
    o->lift=(((a.pose>>10)*(256-f)+(b.pose>>10)*f)>>7);
    o->finish=0;
    ghost_audible=1;
    show_rival(o);
}
