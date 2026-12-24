#pragma once
// The 48-pixel race panel uses tiles 0..47. Five 32x32 4bpp affine
// objects use tiles 48..127. All transfers finish before the next LCD frame.
extern const uint8_t rivals[],clock4[1024],pairs4[2][101][64];
extern const uint16_t clock_banks[7][48],rival_colors[11][16];
// Indicador POS del PC (rótulo y cifra grande), un OBJ 32x32 por puesto.
extern const uint8_t position4[6][512];
extern const uint16_t position_banks[7][16];
struct car_view {
    unsigned start;
    uint16_t tiles;
    uint8_t min_x,min_y;
    int8_t dx,dy;
    uint16_t kx,ky;
};
_Static_assert(sizeof(struct car_view)==16,"Race sprite index");
static unsigned short matrix_x[5],matrix_y[5];
static struct { short x,y; } shade_at[5];
static int wide_driver=-1;
static uint8_t draw_slot[5];
static uint8_t wide_pixels[2048] __attribute__((aligned(4)));
extern const struct car_view rival_frames[11][CAR_ANGLES+FLIP_FRAMES];
static uint8_t field_image[5][512] __attribute__((aligned(4)));
static uint8_t masked_pixels[5][512] __attribute__((aligned(4)));
static const struct car_view *decoded[5];
static unsigned covered_cars;
// Como en el PC, bajo LAP TIME se apilan los tiempos de cada vuelta.
// Las filas 4 y 5 solo muestran rótulos con VAS AL REVES o al empezar.
static int lap_rows=1;
// A car entirely behind the foreground still costs its OBJ cycles.
static ROM_FN int masked_out(int i) {
    const uint32_t *p=(const uint32_t *)masked_pixels[i];
    for (int j=0;j<128;j+=4) if (p[j]|p[j+1]|p[j+2]|p[j+3]) return 0;
    return 1;
}
static inline int squashed(int i) {
    return folded(i+1);
}
// PC squash_mesh (contact.c): 1.2 wide, 1.6 long and a fifth of the height.
// Seen from above the car grows along its heading. Q8 inverse scales.
static ROM_FN void crushed_scale(int heading,int *sx,int *sy) {
    int s=sin_turn(heading+256)>>12;   // Angle 0 points right.
    int side=s*s>>8;
    *sx=*sx*(213-(53*side>>8))>>8;
    *sy=*sy*(192+(92*side>>8))>>8;
}

// PC shadow (world.c): the collision box on the road, pushed away along both
// world axes by the height of the body. One solid 32x32 texture serves the
// six cars. OBJ 56..61 come last, below every car and first to be dropped.
enum { SHADE_OBJ=56, SHADE_MATRIX=8 };
static ROM_FN void car_shade(int i,int model,int x,int y,int heading,int scale,int loft) {
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    const short *m=vehicle_shade[model];
    int c=sin_turn(heading+256)>>6,s=sin_turn(heading)>>6;
    int size=14746/scale;           // Q8 pixels per model unit.
    int up=(5*size>>8)+loft;        // PC phys.c rests the body 5 units up.
    int along=(m[0]*scale)>>8,across=(m[1]*scale)>>8;
    x+=(up*(rotation_x+rotation_z))>>14;
    x+=((m[2]*c-m[3]*s)>>14)*size>>8;
    y+=((up*(rotation_x-rotation_z))>>14)*220>>8;
    y+=(((m[2]*s+m[3]*c)>>14)*220+m[4]*130>>8)*size>>8;
    volatile uint16_t *o=oam+4*(SHADE_OBJ+i),*a=oam+16*(SHADE_MATRIX+i);
    if (x<-32 || x>=272 || y<-32 || y>=192) { o[0]=512; return; }
    int flip=mirror ? -1:1;
    a[3]=flip*((c*along)>>14);
    a[7]=((s*along)>>14)*298>>8;
    a[11]=-flip*((s*across)>>14);
    a[15]=((c*across)>>14)*298>>8;
    o[0]=((y-32)&255)|0x0700;
    o[1]=(((mirror ? 240-x : x)-32)&511)|((SHADE_MATRIX+i)<<9)|(2<<14);
    o[2]=(512+SHADOW_TILE)|(14<<12);
}

static ROM_FN void prepare_opponent(int i) {
    struct opponent *o=cars_on_track+i;
    shade_at[i].x=o->screen_x;
    shade_at[i].y=o->screen_y+o->lift;
    const struct car_view *view=&rival_frames[duel ? grid_model(i+1) : (ghost_key>>8)&15][o->frame];
    int sx=(o->scale*view->kx+128)>>8,sy=(o->scale*view->ky+128)>>8;
    if (duel && squashed(i)) crushed_scale(o->angle-yaw,&sx,&sy);
    else if (duel) {
        lean_opponent(i,o);
        const struct chassis *b=rival_chassis+i;
        // Apply the tilt before computing the occlusion masks. Keep their
        // scanlines horizontal and move the roof sideways by at most 2 px.
        sy-=(sy*b->stretch)>>8;
        o->screen_x+=b->shear/22;
    }
    if (duel && !menu_demo_on) {
        if (cheats&TALL) sy=(sy*5+4)>>3;
        if (cheats&FLAT) sy*=2;
    }
    if (sx<view->min_x || sy<view->min_y) {
        // A very close truck can exceed the 64-pixel double-size box.
        // Borrow the unused foreground window when the player is in the open.
        if (wide_driver<0) wide_driver=i;
        int divisor=wide_driver==i ? 2 : 1;
        if (sx<view->min_x/divisor) sx=view->min_x/divisor;
        if (sy<view->min_y/divisor) sy=view->min_y/divisor;
    }
    matrix_x[i]=sx;
    matrix_y[i]=sy;
    if (view->dx) o->screen_x+=view->dx*256/sx;
    if (view->dy) o->screen_y+=view->dy*256/sy;
    if (decoded[i]==view) return;
    decoded[i]=view;
    // Copy each run of occupied tiles with one DMA and clear the gaps
    // the same way: libc memcpy per 32-byte tile was a visible cost.
    static const uint32_t zero=0;
    const uint8_t *p=rivals+view->start;
    unsigned bits=view->tiles;
    uint8_t *out=field_image[i];
    volatile uint32_t *dma=(volatile uint32_t *)0x040000d4;
    for (int j=0;j<16;) {
        int set=bits>>j&1, k=j+1;
        while (k<16 && (bits>>k&1)==set) k++;
        dma[0]=set ? (uint32_t)p : (uint32_t)&zero;
        dma[1]=(uint32_t)(out+32*j);
        dma[2]=(set ? 0x84000000 : 0x85000000) | (8*(k-j));
        __asm__ volatile ("nop; nop" ::: "memory");
        if (set) p+=32*(k-j);
        j=k;
    }
}

// Before the green light the PC shows "--:--:--" (race/hud.c, race_hud).
static ROM_FN void dashes4(volatile uint8_t *row) {
    transfer(pairs4[1][100],row,64);
    transfer(pairs4[1][100],row+64,64);
    transfer(pairs4[0][100],row+128,64);
}

static ROM_FN void timer4(volatile uint8_t *row,unsigned ticks) {
    unsigned sec=ticks/72;
    transfer(pairs4[1][sec/60%100],row,64);
    transfer(pairs4[1][sec%60],row+64,64);
    transfer(pairs4[0][ticks%72*100/72],row+128,64);
}

static ROM_FN void pack_labels(int message) {
    // At most three label inks. Keep the split digits in their own bank.
    lap_rows=message!=1 && message!=3;
    if (lap_rows) return;
    uint8_t *out=clock_tiles+3072;
    const uint8_t *in=clock_tiles+2048;
    for (int i=0;i<512;i++) {
        int a=in[2*i],b=in[2*i+1];
        a=!a ? 0 : a==230 ? 1 : a==251 ? 2 : 3;
        b=!b ? 0 : b==230 ? 1 : b==251 ? 2 : 3;
        out[i]=a|(b<<4);
    }
}

static ROM_FN void field_panel(volatile uint8_t *vram,int init) {
    if (PURSUIT) { chase_panel(vram,init); return; }
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    if (init) {
        transfer(clock4,vram,1024);
        transfer(clock_banks[circuit],(void *)0x05000240,96);
        // No 8 bpp art uses bank 1. The map shares the two inks of bank 4.
        transfer(position_banks[circuit],(void *)0x05000220,32);
        oam[4*10+2]=(512+MAP_TILE)|(4<<12);
        // The player marker and the lap label share bank 4, entry 3.
        // The original yellow index varies between courses and some
        // old indices now belong to the five vehicle palettes.
        REG16(0x05000286)=level->palette[ink_table[circuit][0]];
        // Keep the text above all racers, including those near the map.
        oam[0]=oam[4*12]=oam[4*13]=512;
        for (int j=0;j<12;j++) {
            int row=j>>1,n=24+j;
            int bank=row>=4 ? 4 : 2+(row&1);
            oam[4*n]=(3+8*row)|(1<<14);
            oam[4*n+1]=(3+32*(j&1))|(1<<14);
            oam[4*n+2]=(512+4*j)|(bank<<12);
        }
    }
    int c=race.completed;
    unsigned now=race.ticks-race.lap_start;
    if (!race.running) {
        dashes4(vram+256);
        dashes4(vram+768);
    } else {
        timer4(vram+256,race.ticks);
        timer4(vram+768,c ? race.times[0] : now);
    }
    if (status_changed || init) {
        if (lap_rows) {
            volatile uint16_t *row=(volatile uint16_t *)(vram+1024);
            for (int i=0;i<256;i++) row[i]=0;
            if (c>=2) timer4(vram+1024,race.times[1]);
            if (c>=3) timer4(vram+1280,race.times[2]);
        } else transfer(clock_tiles+3072,vram+1024,512);
        for (int j=8;j<12;j++) oam[4*(24+j)+2]=(512+4*j)|((lap_rows ? 3 : 4)<<12);
        // La fila 5 del cuadrante (tiles 208-223) queda bajo la pantalla.
        transfer(position4[grid_rank-1],vram+32*208,512);
        // Before the cars: with six of them and the foreground window a line
        // runs out of OBJ cycles and the last entries are the ones dropped.
        oam[4*16]=124;
        oam[4*16+1]=4|(2<<14);
        oam[4*16+2]=(512+208)|(1<<12);
    }
    if (lap_rows && c && c<3) timer4(vram+768+256*c,now);
}

static ROM_FN void field_objects(volatile uint8_t *vram,int init) {
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    static const struct car_view *last[5];
    static int palette_car=-1;
    for (int i=0;i<5;i++) {
        struct opponent *o=cars_on_track+i;
        int n=36+draw_slot[i],marker_id=15+2*i;
        if (init || palette_car!=selected)
            transfer(rival_colors[grid_model(i+1)],(void *)(0x050002a0+32*i),32);
        if (init) last[i]=NULL;
        if (PURSUIT || o->finish || TV_ACTIVE) oam[4*marker_id]=512;
        else {
            const struct course *course=level->course;
            int x=((o->x-course->center_x)*course->scale)>>20;
            int z=((o->z-course->center_z)*course->scale)>>20;
            map_dot(marker_id,212+x,13+z,210);
        }
        if (!o->scale || (covered_cars&(1u<<i) && masked_out(i))) { oam[4*n]=oam[4*(SHADE_OBJ+1+i)]=512; last[i]=NULL; continue; }
        if (!duel || menu_demo_on || (cheats&WHEELS) || covered_cars&(1u<<i)) oam[4*(SHADE_OBJ+1+i)]=512;
        else car_shade(i+1,grid_model(i+1),shade_at[i].x,shade_at[i].y,o->angle-yaw,o->scale,2*o->lift);
        int tile=48+16*i,sx=matrix_x[i],sy=matrix_y[i];
        int wide=i==wide_driver && !window_used;
        if (wide) {
            const uint8_t *pixels=covered_cars&(1u<<i) ? masked_pixels[i] : field_image[i];
            for (int j=0;j<4;j++) transfer(pixels+j*128,wide_pixels+576+j*256,128);
            tile=WINDOW_TILE;
            transfer(wide_pixels,vram+tile*32,2048);
        } else if (covered_cars&(1u<<i)) {
            obj_dirty|=COPY_RIVALS;
            transfer(masked_pixels[i],vram+tile*32,512);
            last[i]=NULL;
        } else if (last[i]!=decoded[i]) {
            obj_dirty|=COPY_RIVALS;
            transfer(field_image[i],vram+tile*32,512);
            last[i]=decoded[i];
        }
        if (i==wide_driver && !wide) {
            if (sx<decoded[i]->min_x) sx=decoded[i]->min_x;
            if (sy<decoded[i]->min_y) sy=decoded[i]->min_y;
        }
        int matrix=3+i,half=wide ? 64 : 32;
        oam[16*matrix+3]=mirror ? -sx : sx;
        oam[16*matrix+15]=sy;
        oam[16*matrix+7]=oam[16*matrix+11]=0;
        oam[4*n]=((o->screen_y-half)&255)|0x0300;
        oam[4*n+1]=(((mirror ? 240-o->screen_x : o->screen_x)-half)&511)|(matrix<<9)|((2+wide)<<14);
        oam[4*n+2]=(512+tile)|((5+i)<<12);
    }
    palette_car=selected;
}
