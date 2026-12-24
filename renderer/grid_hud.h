// Results occupy the same two 64 x 64 objects as the lap timer panel.
static ROM_FN void score_row(uint8_t *tiles,int row,int id,int value,int ink) {
    char text[]="1  ABC    00";
    text[0]+=row;
    const char *code=models[grid_model(id)].code;
    for (int i=0;i<3;i++) text[i+3]=code[i];
    text[10]+=value/10;
    text[11]+=value%10;
    label(tiles,6,10+7*row,text,id ? 251 : ink);
}

// Como en el PC (race/results.c), cada fila sale cuando llega su coche.
// Los rivales que aún corren llegan a su hora estimada, pero sin hacer
// esperar más de un segundo por coche desde que salen los resultados.
static ROM_FN int arrived_rows(void) {
    int rows=0,behind=0;
    for (int i=0;i<DRIVERS;i++) {
#ifdef CD_AUDIO
        if (!finish_locked && !finish_times[race_order[i]]) break;
#endif
        int due=arrival[race_order[i]];
        if (due>0) {
            int cap=FINISH_WAIT+72*++behind;
            if (due>cap) due=cap;
        }
        if (due>after_finish) break;
        rows++;
    }
    return rows;
}
static int shown_rows;

static ROM_FN void field_results(int ink) {
    label(clock_tiles,6,2,"RESULTADO PTS",ink);
    shown_rows=arrived_rows();
    for (int i=0;i<shown_rows;i++)
        score_row(clock_tiles,i,race_order[i],place_points[i],ink);
    if (season.league) {
        int end=season.round==rounds(season.league);
        label(dial_tiles,6,2,!end ? "PUNTUACION" : !overall[0] ? "ORO" : !overall[1] ? "PLATA" : !overall[2] ? "BRONCE" : "FIN DE COPA",ink);
        for (int i=0;i<DRIVERS;i++)
            score_row(dial_tiles,i,overall[i],cup_table.points[overall[i]],ink);
        label(clock_tiles,5,55,!end ? "A  SIGUIENTE" :
              !reward || save_error ? "A  MENU" : reward==1 ? "A  MENU   BAN" :
              reward==2 ? "A  MENU   MON" : reward==3 ? "A  MENU   VEG" : "A  MENU   IGN",251);
        label(dial_tiles,5,55,save_error ? "ERROR SRAM" :
            reward==1 ? "CAPE THOR" : reward==2 ? "TOKYO BULLET" : reward==3 ? "MODO ESPEJO" :
            reward==4 ? "TODO ABIERTO" :
            end ? (overall[0] ? "DERROTA" : "VICTORIA") : "B  MENU",ink);
    } else {
        label(dial_tiles,6,2,"TIEMPOS",ink);
        for (int i=0;i<3;i++) clock_text(dial_tiles,8+i*8,race.times[i]);
        label(dial_tiles,6,34,"TOTAL",ink);
        clock_text(dial_tiles,40,race.ticks);
        for (int i=512;i<3072;i++) if (!dial_tiles[i]) dial_tiles[i]=230;
        label(clock_tiles,5,55,"START REPETIR",251);
        label(dial_tiles,6,55,"A  MENU",251);
    }
}

#ifdef CD_AUDIO
#include "pursuit_hud.h"
#include "field_sprites.h"
#else
// Four 16x16 OBJs replace the old 32x32 CPU. The fifth uses eight tiles
// directly below the dial. Move the dial down two pixels to hide row six.
extern const uint8_t rivals[11][CAR_ANGLES][256];
static ROM_FN void field_objects(volatile uint8_t *vram,int init) {
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    static const uint8_t *last[DRIVERS-1];
    if (init) sprite(3,174,120,0,3,128);
    for (int i=0;i<DRIVERS-1;i++) {
        struct opponent *o=cars_on_track+i;
        int n=14+2*i;
        if (init) last[i]=NULL;
        if (o->finish) oam[4*(n+1)]=512;
        else {
            const struct course *course=level->course;
            int x=((o->x-course->center_x)*course->scale)>>20;
            int z=((o->z-course->center_z)*course->scale)>>20;
            sprite(n+1,212+x,13+z,0,0,210);
        }
        if (!o->scale) { oam[4*n]=512; continue; }
        int tile=i==4 ? 212 : 96+8*i;
        const uint8_t *img=rivals[grid_model(i+1)][o->frame];
        if (last[i]!=img) {
            transfer(img,vram+tile*32,256);
            last[i]=img;
        }
        int matrix=3+i;
        int scale=o->scale*3/8;
        if (scale<128) scale=128;
        oam[16*matrix+3]=oam[16*matrix+15]=scale;
        oam[16*matrix+7]=oam[16*matrix+11]=0;
        oam[4*n]=((o->screen_y-16)&255) | 0x2300;
        oam[4*n+1]=((o->screen_x-16)&511) | (matrix<<9) | (1<<14);
        oam[4*n+2]=512+tile;
    }
}
#endif
