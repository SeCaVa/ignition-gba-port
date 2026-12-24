#pragma once
// Separate from both championship formats. Each board has two alternating
// records at 0x100..0x2bf. A power cut leaves the old slot valid.
struct mark { uint16_t ticks; char initials[4]; };
extern const struct mark pc_records[14][5];
static uint16_t personal[14][5];
static uint8_t mark_serial[14];
// 28 parallel ten-byte slots at 704..983. Each is protected by the
// matching time slot's checksum. Ghost data starts at 1024.
static uint16_t mark_codes[14][5];
static ROM_FN unsigned initials_code(void) {
    unsigned code=0;
    for (int j=0;j<3;j++) {
        int c=driver_name[j];
        code=36*code+(c>='A' ? c-'A':c-'0'+26);
    }
    return code+1;
}

static ROM_FN const char *mark_name(char *text,unsigned code) {
    if (!code || code>46656) return "PL1";
    --code;
    text[3]=0;
    for (int i=2;i>=0;i--) {
        unsigned c=code%36;
        text[i]=c<26 ? 'A'+c : '0'+c-26;
        code/=36;
    }
    return text;
}
static int recorded;

static ROM_FN unsigned mark_crc(const uint8_t *p) {
    unsigned h=2166136261u;
    for (int j=0;j<14;j++) h=(h^p[j])*16777619u;
    if (p[1]==2) {
        const volatile uint8_t *names=(volatile uint8_t *)0x0e0002c0+20*p[2]+10*(p[3]&1);
        for (int j=0;j<10;j++) h=(h^names[j])*16777619u;
    }
    return (h^(h>>16))&65535;
}

static ROM_FN void load_records(void) {
    for (int n=0;n<14;n++) {
        int found=0;
        for (int slot=0;slot<2;slot++) {
            const volatile uint8_t *s=(const volatile uint8_t *)0x0e000100+32*n+16*slot;
            uint8_t b[16];
            for (int j=0;j<16;j++) b[j]=s[j];
            if (b[0]!='T' || (b[1]!=1 && b[1]!=2) || b[2]!=n || (b[3]&1)!=slot ||
                mark_crc(b)!=(b[14]|b[15]<<8)) continue;
            if (found && (uint8_t)(b[3]-mark_serial[n])>=128) continue;
            found=1;
            mark_serial[n]=b[3];
            const volatile uint8_t *names=(volatile uint8_t *)0x0e0002c0+20*n+10*slot;
            for (int i=0;i<5;i++) {
                personal[n][i]=b[4+2*i]|b[5+2*i]<<8;
                mark_codes[n][i]=b[1]==2 ? names[2*i]|names[2*i+1]<<8 : 0;
            }
        }
    }
}

static ROM_FN void add_mark(int n,unsigned ticks) {
    if (!ticks || ticks>=pc_records[n][4].ticks) return;
    uint16_t *list=personal[n];
    int k=0;
    while (k<5 && list[k] && list[k]<ticks) ++k;
    if (k==5 || list[k]==ticks) return;
    for (int i=4;i>k;i--) {
        list[i]=list[i-1];
        mark_codes[n][i]=mark_codes[n][i-1];
    }
    mark_codes[n][k]=initials_code();
    if (driver_name[0]=='P' && driver_name[1]=='L' && driver_name[2]=='1') mark_codes[n][k]=0;
    list[k]=ticks;
    uint8_t b[16]={'T',1,n,++mark_serial[n]};
    for (int i=0;i<5;i++) { b[4+2*i]=list[i]; b[5+2*i]=list[i]>>8; }
    volatile uint8_t *s=(volatile uint8_t *)0x0e000100+32*n+16*(b[3]&1);
    s[0]=0;
    for (int i=0;i<5;i++) if (mark_codes[n][i]) b[1]=2;
    if (b[1]==2) {
        volatile uint8_t *names=(volatile uint8_t *)0x0e0002c0+20*n+10*(b[3]&1);
        for (int i=0;i<5;i++) {
            names[2*i]=mark_codes[n][i];
            names[2*i+1]=mark_codes[n][i]>>8;
            if ((names[2*i]|names[2*i+1]<<8)!=mark_codes[n][i]) { save_error=1; return; }
        }
    }
    unsigned h=mark_crc(b);
    b[14]=h; b[15]=h>>8;
    for (int j=1;j<16;j++) s[j]=b[j];
    s[0]=b[0];
    for (int j=0;j<16;j++) if (s[j]!=b[j]) save_error=1;
}

// PC contact.c, lap_done. The lap beats the best one so far, or the third
// lap closes a race under the record. Runs before race.best changes.
static ROM_FN void check_records(void) {
    if (PURSUIT || (cheats&(ALL_CARS|ALL_TRACKS))) return;
    int i=0;
    while (circuit!=itinerary[i]) ++i;
    unsigned best[2];
    for (int j=0;j<2;j++) {
        best[j]=pc_records[2*i+j][0].ticks;
        if (personal[2*i+j][0] && personal[2*i+j][0]<best[j]) best[j]=personal[2*i+j][0];
    }
    if (race.best && race.best<best[1]) best[1]=race.best;
    storm.notice=(race.split<best[1]) | (race.completed==2 && race.ticks<best[0])<<1;
    storm.notice_at=race.ticks;
}

static ROM_FN void record_finish(void) {
    if (recorded || PURSUIT || race.completed!=3 || !race.best) return;
    recorded=1;
    if (cheats&(ALL_CARS|ALL_TRACKS)) return;
    if (!duel) ghost_commit();
    for (int i=0;i<7;i++) if (circuit==itinerary[i]) {
        add_mark(2*i,race.ticks);
        // PC results.c stores the three laps, whatever the place.
        for (int j=0;j<3;j++) add_mark(2*i+1,race.times[j]);
    }
}
