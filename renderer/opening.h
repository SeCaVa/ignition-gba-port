#pragma once
extern const uint32_t movie[];
// Fotogramas de la intro: debe coincidir con FILM_FRAMES de opening_assets.py
// (build_cd.py lo comprueba).
enum { FILM_FRAMES=214 };
extern const uint8_t signatures[];
static uint32_t film_pixels[9000];

// VBlank-driven credit fades. Start skips everything, A or B skips only
// the current sequence. A held key cannot activate the next screen.
static ROM_FN void opening(void) {
    volatile uint16_t *state=(volatile uint16_t *)0x020000e0;
    unsigned previous=0;
    volatile uint8_t *video=(volatile uint8_t *)0x06000000;
    transfer(signatures,(void *)0x05000000,32);
    transfer(signatures+32,video,38400);
    transfer(signatures+32+38400,video+0xa000,38400);
    REG16(0x04000020)=REG16(0x04000026)=256;
    REG16(0x04000050)=0xc4;
    REG16(0x04000054)=16;
    REG16(0x04000000)=0x404;
    play_cue(SIGNATURE);
    for (int i=0;i<590;i++) {
        menu_refresh();
        state[0]=i<292 ? 1 : 2;
        state[1]=i;
        unsigned keys=~REG16(0x04000130)&11;
        unsigned press=keys&~previous;
        previous=keys;
        if (press&8) return;
        if (press) break;
        int n=i<32 ? 16-i/2 : i<270 ? 0 : i<286 ? i-270 :
              i<292 ? 16 : i<308 ? 308-i : i<558 ? 0 : (i-558)/2;
        REG16(0x04000054)=n;
        if (i==292) REG16(0x04000000)=0x414;
    }
    REG16(0x04000054)=16;
    silence();
    state[0]=3;
    state[1]=0;
    // Like the PC transition, fade from black to white in 0.8 seconds.
    REG16(0x04000000)=4;
    for (int i=1;i<=48;i++) {
        menu_refresh();
        unsigned keys=~REG16(0x04000130)&11;
        if (keys&~previous) return;
        previous=keys;
        REG16(0x05000000)=(i*31/48)*1057;
    }
    const uint32_t *p=movie;
    const uint32_t *palette=NULL;
    unsigned start=cycles();
    play_cue(FILM);
    // The film begins with the audio at tick 28.8, ending at tick 1278
    // on the PC's 36 Hz clock. Use one absolute deadline for each frame.
    unsigned deadline=1115267;
    REG16(0x04000026)=240;
    REG16(0x04000050)=0x84;
    for (int i=0;i<FILM_FRAMES;i++) {
#ifdef CD_AUDIO
        unpack_block(movie,i,unpack_buffer);
        p=unpack_buffer;
#endif
        if (*p==0xffffffffu) {
            palette=p+1;
            p+=129;
        }
        while (*p) {
            unsigned header=*p++;
            unsigned len=header>>16;
            uint32_t *dest=film_pixels+(header&65535);
            if (len>=12) {
                transfer(p,dest,len*4);
                p+=len;
            } else {
                do *dest++=*p++; while (--len);
            }
        }
        p++;
        transfer(film_pixels,video+(i&1)*0xa000,36000);
        do {
            menu_refresh();
            unsigned keys=~REG16(0x04000130)&11;
            if (keys&~previous) return;
            previous=keys;
        } while (cycles()-start<deadline);
        if (palette) {
            transfer(palette,(void *)0x05000000,512);
            palette=NULL;
        }
        REG16(0x04000054)=i<12 ? (12-i)*4/3 : i>=FILM_FRAMES-12 ? (i-FILM_FRAMES+13)*4/3 : 0;
        REG16(0x04000000)=0x404|((i&1)<<4);
        state[1]=i+1;
        deadline+=1115267;
    }
    // Keep the last frame visible until the menu is ready to fade in.
    for (int i=0;i<12;i++) {
        menu_refresh();
        if (~REG16(0x04000130)&11) return;
    }
    page_image(0,video);
    menu_refresh();
    transfer(menu_palette,(void *)0x05000000,512);
    REG16(0x04000026)=256;
    REG16(0x04000000)=0x404;
    for (int i=0;i<48;i++) {
        menu_refresh();
        if (~REG16(0x04000130)&11) return;
        REG16(0x04000054)=15-i/3;
    }
    state[0]=4;
}

static ROM_FN void boot_sequences(void) {
    opening();
    silence();
    // Keep the finished menu on screen. Forced blank would flash white.
    if (REG16(0x020000e0)!=4) {
        REG16(0x04000000)=4;
        REG16(0x05000000)=0;
    }
    REG16(0x04000050)=REG16(0x04000054)=0;
    REG16(0x020000e0)=0;
}
