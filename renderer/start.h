#pragma once
// Semáforo de salida y laurel de llegada del PC (race/hud.c: start_lights()
// y finish_place()). Se dibujan en el mapa de bits ya reducidos a FULL, así
// que no gastan VRAM de objetos. En Espejo se dibujan al revés para que el
// volteo del fondo los deje del derecho.
enum { LIGHT_W=69, LIGHT_H=22, LAUREL_W=59, LAUREL_H=56 };
extern const uint8_t start_lights[4][LIGHT_H][(LIGHT_W+1)/2], lights_lut[4][16];
extern const uint8_t laurels[3][LAUREL_H][(LAUREL_W+1)/2], laurel_lut[3][16];

static ROM_FN void blit_art(const uint8_t *img,const uint8_t *lut,int w,int h,
                            int top,int zoom) {
    int ow=w*zoom*cols/(WIDTH*256), oh=h*zoom*rows/(HEIGHT*256);
    if (ow<=0 || oh<=0) return;
    int stride=(w+1)/2, x0=(cols-ow)/2;
    if (top<0) top=(rows-oh)/2;
    unsigned dx=(w<<16)/ow, dy=(h<<16)/oh, fy=dy/2;
    for (int y=0;y<oh;y++,fy+=dy) {
        int by=top+y;
        if (by<0 || by>=rows) continue;
        const uint8_t *row=img+(fy>>16)*stride;
        unsigned fx=dx/2;
        for (int x=0;x<ow;x++,fx+=dx) {
            int sx=fx>>16;
            if (mirror) sx=w-1-sx;
            int v=(row[sx>>1]>>((sx&1)*4))&15;
            if (!v) continue;
            int bx=x0+x;
            volatile uint16_t *p=back+by*120+(bx>>1);
            *p = bx&1 ? (*p&0x00ff)|(lut[v]<<8) : (*p&0xff00)|lut[v];
        }
    }
}

static ROM_FN void start_art(void) {
    int elapsed=COUNTDOWN-countdown, k=-1;
    if (countdown) k=elapsed<100 ? -1 : elapsed<200 ? 0 : elapsed<300 ? 1 : 2;
    else if (race.running && race.ticks<100 && !FINISHED) k=3;
#ifdef CD_AUDIO
    // view.c lights_on(): parpadea sobre el coche del jugador.
    if (duel && countdown && elapsed>=120 && elapsed<260 && !((elapsed>>4)&1)) {
        int y=rows*screen_y/HEIGHT;
        if (screen_y<45) stamp_fx(cols/2,y+rows*9/HEIGHT,ARROW_PC+1);
        else stamp_fx(cols/2,y-rows*9/HEIGHT,ARROW_PC);
    }
#endif
    // Arriba, entre el reloj y el minimapa, para no tapar la parrilla.
    if (k>=0) blit_art(&start_lights[k][0][0],lights_lut[k],LIGHT_W,LIGHT_H,rows*3/HEIGHT,256);
#ifdef SIX_CARS
    if (duel && FINISHED && (!PURSUIT || grid_rank==1) && grid_rank>=1 && grid_rank<=3 && finish_ticks<FINISH_WAIT) {
        int zoom=finish_ticks>=50 ? 256 : finish_ticks*256/50;
        // En el PC va en el centro y por encima de todo. Aquí el coche es un
        // objeto sobre el fondo, así que se sube para que no lo tape.
        int h=LAUREL_H*zoom*rows/(HEIGHT*256);
        blit_art(&laurels[grid_rank-1][0][0],laurel_lut[grid_rank-1],LAUREL_W,LAUREL_H,
                 rows*35/HEIGHT-h/2,zoom);
    }
#endif
}
