#pragma once

// PC league order, independent of the order of the packed stage directory.
static const uint8_t itinerary[7] __attribute__((section(".tracks")))={2,6,3,1,0,4,5};
// s_championship at 0x4984a0: each league visits the tracks in its own order.
static const uint8_t cup_route[4][7] __attribute__((section(".tracks")))={
    {2,6,3,1,0,0,0},{1,3,2,0,6,4,0},{0,1,4,6,2,3,5},{4,2,0,5,3,6,1}};
static const char save_type[] __attribute__((section(".tracks"),used,aligned(4)))="SRAM_V113";
struct season {
    uint8_t league,round,car,points,cpu;
};
static struct season season,checkpoint;
static unsigned cleared,serial;
#ifdef CD_AUDIO
enum { ALL_CARS=1, ALL_TRACKS=2, TALL=4, FLAT=8, WHEELS=16, SPIN=32, LOW_CAM=64, KONAMI=128 };
static unsigned cheats;
#endif
static int scored,reward,save_error;

// Copas del PC: Novato 5, Amateur 6, Pro 7 y Modo Espejo 7 (se abre al ganar Pro).
static inline int rounds(int league) { return league>=4 ? 7 : 4+league; }

// Como en el PC, cada copa ganada abre un coche: Novato BAN, Amateur MON,
// Pro VEG y Espejo IGN (frontend: locked = 10, 9, 6, 1).
static ROM_FN int car_open(int car) {
#ifdef CD_AUDIO
    if (cheats&ALL_CARS) return 1;
#endif
    return !((car==1 && cleared<1) || (car==6 && cleared<2) ||
             (car==9 && cleared<3) || (car==10 && cleared<4));
}

static ROM_FN int available(int stage) {
#ifdef CD_AUDIO
    if (cheats&ALL_TRACKS) return (unsigned)stage<STAGE_COUNT;
#endif
    return stage>=0 && stage<STAGE_COUNT &&
        (stage==4 ? cleared>=1 : stage==5 ? cleared>=2 : 1);
}

// Two alternating 16-byte slots. Write the signature last so an interrupted
// write cannot invalidate the previous checkpoint. The SRAM bus is byte-only.
static ROM_FN unsigned checksum(const uint8_t *data) {
    unsigned h=2166136261u;
    for (int j=0;j<12;j++) h=(h^data[j])*16777619u;
    return h;
}

static ROM_FN void load_progress(void) {
    volatile const uint8_t *sram=(volatile const uint8_t *)0x0e000000;
    uint8_t b[16];
    int found=0;
    checkpoint=(struct season){0};
    serial=cleared=0;
    for (int slot=0;slot<2;slot++) {
        for (int j=0;j<16;j++) b[j]=sram[16*slot+j];
        if (b[0]!='I' || b[1]!='G' || b[2]!=1 || b[4]>4) continue;
        unsigned h=checksum(b);
        int valid=1;
        for (int j=0;j<4;j++) if (b[12+j]!=(uint8_t)(h>>(8*j))) valid=0;
        struct season c={b[5],b[6],b[7],b[8],b[9]};
        if (!valid || c.league>4 || c.league>b[4]+1 || c.car>10 ||
            c.round>=rounds(c.league) || c.points+c.cpu!=2*c.round ||
            (c.league==0)!=(c.round==0)) continue;
        if (found && (uint8_t)(b[3]-serial)>=128) continue;
        serial=b[3];
        cleared=b[4];
        checkpoint=c;
        found=1;
    }
}

static ROM_FN void save_progress(void) {
    serial=(serial+1)&255;
    volatile uint8_t *sram=(volatile uint8_t *)0x0e000000+16*(serial&1);
    uint8_t b[16]={'I','G',1,serial,cleared,checkpoint.league,checkpoint.round,
                   checkpoint.car,checkpoint.points,checkpoint.cpu,0,0};
    unsigned h=checksum(b);
    for (int i=0;i<4;i++) b[12+i]=h>>(8*i);
    sram[0]=0;
    for (int j=1;j<16;j++) sram[j]=b[j];
    sram[0]=b[0];
    save_error=0;
    for (int j=0;j<16;j++) if (sram[j]!=b[j]) save_error=1;
}
