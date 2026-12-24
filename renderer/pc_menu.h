#pragma once
extern const uint8_t pc_letters[96][10][8],pc_thumbs[] __attribute__((aligned(4)));

static ROM_FN void pc_text(volatile uint8_t *page,int x,int y,const char *s) {
    for (;*s;s++,x+=8) if (*s!=' ') {
        const uint8_t (*img)[8]=pc_letters[*s-32];
        for (int j=0;j<10;j++) transfer(img[j],page+(y+j)*240+x,8);
    }
}

static ROM_FN void time_page(volatile uint8_t *page,int n) {
    int ai=0,local=0;
    for (int i=0;i<5;i++) {
        const struct mark *def=&pc_records[n][ai];
        unsigned t=personal[n][local];
        char initials[4];
        const char *name;
        if (!t || t>=def->ticks) { t=def->ticks; name=def->initials; ai++; }
        else name=mark_name(initials,mark_codes[n][local++]);
        char buf[]="00:00:00";
        unsigned pairs[]={t/4320,t/72%60,t%72*100/72};
        for (int j=0;j<3;j++) {
            buf[3*j]+=pairs[j]/10;
            buf[3*j+1]+=pairs[j]%10;
        }
        pc_text(page,72,50+19*i,name);
        pc_text(page,128,50+19*i,buf);
    }
}

static ROM_FN int neighbour(int car,int dir) {
    do car=(car+dir+11)%11; while (!car_open(car));
    return car;
}

// May run inside slide_irq. Use word stores for both VRAM and EWRAM,
// without touching DMA3 or the interrupted compositor's scratch space.
static ROM_FN void thumb_copy(volatile uint32_t *dst,unsigned frame) {
    const uint16_t *index=(const uint16_t *)(pc_thumbs+1728);
    const uint32_t *pool=(const uint32_t *)(index+11*48*48);
    index+=frame*48;
    for (unsigned j=0;j<48;j++,dst+=4) {
        const uint32_t *p=pool+4*index[j];
        uint32_t a=p[0],b=p[1],c=p[2],d=p[3];
        dst[0]=a; dst[1]=b; dst[2]=c; dst[3]=d;
    }
}

static ROM_FN void car_neighbours(volatile uint8_t *page,int car,int left,int right) {
    uint8_t *spare=(uint8_t *)(unpack_buffer+9600);
    for (int side=0;side<2;side++) {
        int model=neighbour(car,side ? 1:-1);
        int angle=side ? right:left;
        transfer(pc_thumbs+864*side,spare,864);
        thumb_copy((uint32_t *)(spare+864),model*48+angle);
        for (int y=0;y<24;y++) {
            uint8_t *dst=spare+y*36+2;
            const uint8_t *src=spare+864+(y>>3)*256+(y&7)*8;
            for (int x=0;x<32;x++) {
                uint8_t c=src[(x>>3)*64+(x&7)];
                if (c) dst[x]=c;
            }
            transfer(spare+y*36,page+(100+y)*240+(side ? 176 : 28),36);
        }
    }
}

#ifdef MENU_DEMO
extern const struct slide_assets {
    uint8_t blank[44][136], card[11][4096], strip[60][184];
} garage_slide __attribute__((aligned(4)));

// Scratch in the ghost recorder's region, used only in the attract demo.
// Redirect demo OBJ writes until the last frame has been composited.
struct slide_state {
    unsigned tick,keys,model[4],phase[4],callback;
    int dir;
    uint16_t ime,ie,disp;
};
#define slide (*(volatile struct slide_state *)0x02007600)
#define slide_oam ((volatile uint16_t *)0x07000000)
static ROM_FN void slide_matrix(int i,int pa,int pd) {
    volatile uint16_t *p=slide_oam+16*i;
    p[3]=pa; p[7]=p[11]=0; p[15]=pd;
}

// PC fe_4be87c advances 27/400 per 36 Hz tick. Sample at GBA VBlank.
// No DMA here: the interrupted compositor may be programming DMA3.
static ROM_FN void slide_draw(unsigned tick) {
    int s=(sin_turn((tick*256+12)/25)+2048)>>12;
    int dir=slide.dir;
    for (int i=0;i<4;i++) {
        unsigned a=slide.phase[i];
        unsigned b=tick ? (a+(i==1 ? 423:236))%48000:a;
        slide.phase[i]=b;
        if (!tick || a/1000!=b/1000) {
            volatile uint32_t *dst=(volatile uint32_t *)(0x06014000+i*1024);
            thumb_copy(dst,slide.model[i]*48+b/1000);
        }
        int k=i<2 ? 256-s:s;
        int inner=i==1 || i==2;
        int w=(inner ? 32:0)+((32*k+128)>>8);
        int h=(inner ? 24:0)+((24*k+128)>>8);
        volatile uint16_t *o=slide_oam+i*4;
        if (h<2) { o[0]=512; continue; }
        int dx=inner ? (74*(256-k)+128)>>8:74;
        slide_matrix(i,8192/w,6144/h);
        o[0]=0x2300|(80+h/6);
        o[1]=0x8000|(i<<9)|((88+(i<2 ? -dir:dir)*dx)&511);
        o[2]=512+i*32;
    }
    int scale=tick<10 ? 10-tick:tick<20 ? tick-10:10;
    int half=(34*scale+5)/10;
    if (scale) slide_matrix(4,16384/(2*half),81920/(44*scale));
    for (int i=0;i<2;i++) {
        volatile uint16_t *o=slide_oam+16+i*4;
        o[0]=scale ? 0x6300|30:512;
        o[1]=0xc800|((56+(i ? half:-half))&511);
        o[2]=640+(tick>=10 ? 128:0)+64*i;
    }
}
static ROM_FN void slide_irq(void) {
    slide.keys|=~REG16(0x04000130)&1023;
    if (slide.tick<25) slide_draw(++slide.tick);
    REG16(0x04000202)=1;
    REG16(0x03007ff8)|=1;
}
static ROM_FN void slide_begin(int car,int dir,const unsigned *phase) {
    slide.ime=REG16(0x04000208);
    REG16(0x04000208)=0;
    slide.ie=REG16(0x04000200);
    slide.disp=REG16(0x04000004);
    slide.callback=*(volatile uint32_t *)0x03007ffc;
    transfer((const void *)obj_base,(void *)0x02003000,16384);
    transfer((const void *)oam_base,(void *)0x02007000,1024);
    transfer((const void *)0x05000200,(void *)0x02007400,512);
    obj_base=0x02003000;
    oam_base=0x02007000;
    transfer(menu_palette,(void *)0x05000200,512);
    for (int i=0;i<128;i++) slide_oam[4*i]=512;
    int old=neighbour(car,-dir);
    int ring[]={neighbour(old,-dir),old,car,neighbour(car,dir)};
    for (int i=0;i<4;i++) {
        slide.model[i]=ring[i];
        slide.phase[i]=phase[ring[i]];
        for (int j=768;j<1024;j+=2) REG16(0x06014000+i*1024+j)=0;
    }
    transfer(garage_slide.card[old],(void *)0x06015000,4096);
    transfer(garage_slide.card[car],(void *)0x06016000,4096);
    slide.tick=slide.keys=0;
    slide.dir=dir;
    slide_draw(0);
}
static ROM_FN void slide_enable(void) {
    *(volatile uint32_t *)0x03007ffc=(uint32_t)slide_irq;
    REG16(0x04000004)|=8;
    REG16(0x04000200)=1;
    REG16(0x04000202)=1;
    REG16(0x04000208)=1;
}
static ROM_FN void slide_end(void) {
    REG16(0x04000208)=0;
    REG16(0x04000000)&=~0x1000;
    *(volatile uint32_t *)0x03007ffc=slide.callback;
    REG16(0x04000004)=slide.disp;
    REG16(0x04000200)=slide.ie;
    REG16(0x04000208)=slide.ime;
    transfer((const void *)obj_base,(void *)0x06014000,16384);
    transfer((const void *)oam_base,(void *)0x07000000,1024);
    transfer((const void *)0x02007400,(void *)0x05000200,512);
    obj_base=0x06014000;
    oam_base=0x07000000;
}
#endif
