#pragma once
// The compositor temporarily occupies mix_samples in IWRAM. A single
// stream decoder in ROM feeds FIFO B instead. UI clicks stay on FIFO A.
// The race mixer is idle, so the two modes can share the same ring.
static struct {
    unsigned base,written,pos,missed;
    int track,predictor,index,random_cd,quiet;
} menu_cd;

static ROM_FN void menu_refill(unsigned start,unsigned end) {
    const struct song *song=tracks+menu_cd.track-2;
    const uint8_t *data=cd_audio+song->offset;
    unsigned pos=menu_cd.pos;
    int sample=menu_cd.predictor,index=menu_cd.index;
    for (unsigned j=start;j<end;j++) {
        if (pos>=song->samples) pos=sample=index=0;
        unsigned code=data[pos>>1];
        code=(pos++&1) ? code&15 : code>>4;
        int word=decoding[index+code];
        index=word&2047;
        sample+=word>>11;
        if (sample>32767) sample=32767;
        if (sample< -32768) sample=-32768;
        mix[j]=sample>>menu_cd.quiet;
    }
    menu_cd.pos=pos;
    menu_cd.predictor=sample;
    menu_cd.index=index;
    menu_cd.written=end;
}

// PC toggle_pause only stops the effects. The CD plays on through the pause
// menu, from the same sample and at the level of the race.
static ROM_FN void pause_song(int resume) {
    if (!resume) {
        menu_cd.track=music.muted ? 0:music.track;
        menu_cd.pos=music.pos;
        menu_cd.predictor=music.predictor;
        menu_cd.index=music.index;
        menu_cd.random_cd=music.random_cd;
        menu_cd.written=0;
    } else if (menu_cd.track) {
        music.track=menu_cd.track;
        music.pos=menu_cd.pos;
        music.predictor=menu_cd.predictor;
        music.index=menu_cd.index;
        music.random_cd=menu_cd.random_cd;
    }
}

static ROM_FN void menu_song(int usual) {
    menu_cd.quiet=usual==7 ? 10:9;
    enum { AHEAD=2*LEAD };
    volatile uint32_t *dma=(volatile uint32_t *)0x040000c8;
    if (chosen_track!=CD_RANDOM || !menu_cd.track) menu_cd.random_cd=0;
    if (cd_off) {
        if (menu_cd.track) {
            REG16(0x04000106)=0;
            dma[2]=0;
            REG16(0x04000082)=MIX|0x8000;
            menu_cd.track=0;
        }
        return;
    }
    if (chosen_track==CD_RANDOM && !menu_cd.random_cd) menu_cd.random_cd=draw_cd();
    int track=menu_cd.random_cd ? menu_cd.random_cd : chosen_track ? 1+chosen_track : usual;
    unsigned read=(cycles()-menu_cd.base)/CD_PERIOD;
    if (menu_cd.track!=track || read+32>menu_cd.written) {
        REG16(0x04000106)=0;
        dma[2]=0;
        REG16(0x04000082)=MIX|0x8000;
        if (menu_cd.track==track) menu_cd.missed+=menu_cd.written!=0;
        else menu_cd.pos=menu_cd.predictor=menu_cd.index=0;
        menu_cd.track=track;
        menu_refill(0,AHEAD);
        dma[0]=(uint32_t)mix;
        dma[1]=0x040000a4;
        dma[2]=0xb6400004;
        REG16(0x04000104)=-CD_PERIOD;
        menu_cd.base=cycles();
        REG16(0x04000106)=128;
        return;
    }
    if (read>=RING) {
        unsigned phase=read&15;
        if ((phase>=3 && phase<=10) || read>=RING+WRAP_LIMIT) {
            dma[2]=0;
            read-=RING;
            dma[0]=(uint32_t)(mix+(read&~15u)+32);
            dma[2]=0xb6400004;
            menu_cd.base+=RING*CD_PERIOD;
            menu_cd.written-=RING;
        }
    }
    if (menu_cd.written<read+AHEAD) {
        unsigned first=menu_cd.written>RING ? menu_cd.written : RING;
        menu_refill(menu_cd.written,read+AHEAD);
        if (menu_cd.written>first)
            __builtin_memcpy(mix+first-RING,mix+first,menu_cd.written-first);
    }
}
