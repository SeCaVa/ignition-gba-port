// A compact 3x5 instrument font for native-resolution status labels.
#pragma once
#pragma GCC push_options
#pragma GCC optimize ("Os")
static const unsigned short glyphs[128] __attribute__((section(".tracks"))) = {
    ['0']=075557, ['1']=026227, ['2']=071747, ['3']=071717, ['4']=055711,
    ['5']=074717, ['6']=074757, ['7']=071122, ['8']=075757, ['9']=075717,
    ['+']=002720, ['A']=025755, ['B']=065656, ['C']=074447, ['D']=065556, ['E']=074647,
    ['F']=074644, ['G']=074557, ['H']=055755, ['I']=072227, ['K']=055655,
    ['W']=055575, ['.']=000002, [':']=002020, ['J']=071155, ['L']=044447, ['P']=075744, ['Z']=071247,
    ['M']=057555, ['N']=065555, ['O']=025552, ['Q']=075573, ['R']=065655, ['S']=074717,
    ['T']=072222, ['U']=055557, ['V']=055552, ['Y']=055222, ['/']=011244
};

// Native-resolution OBJ layers in the upper 16 KiB of sprite VRAM.
extern const uint8_t clock_art[4096], time_pairs[2][101][128], readout[1000][128];
extern const uint32_t dial_masks[55][2];
extern const uint8_t dials[55][2560], bars[25][512], lights[2][256], shift_speed[11][3];
extern const uint8_t shadows[11][CAR_ANGLES][512];
#ifdef CD_AUDIO
#include "packed.h"
static int chart_ready;
#endif
extern const uint8_t turn_signs[16][256];
extern const uint8_t mirror_signs[16];
static unsigned title_ticks;
static int showing_results, status_changed, loaded_warning;
static unsigned speed, needle;

static uint8_t clock_tiles[4096] __attribute__((aligned(4)));
static uint8_t dial_tiles[4096] __attribute__((aligned(4)));
static uint8_t marker[64] __attribute__((aligned(4)));

// 1D OBJ storage. Put the lights, marker and warnings below the visible
// part of the dial. 384..447 are free for a 4 bpp object window.
enum { LIGHT_TILE=230, MARKER_TILE=246, SIGN_TILE=248, CAR_TILE=256,
       WINDOW_TILE=384, MAP_TILE=448, SHADOW_TILE=480, BAR_TILE=496 };
static uint32_t window_tiles[64*8];
static FAST int window_used;
// LCD centre, then the top-left corner in unscaled background pixels.
static const struct window_pos { int cx,cy,left,top; } window_pos[] __attribute__((section(".tracks"))) = {
    [FULL]   = {114,119,44,47},
    [MEDIUM] = {128,128,45,45},
    [HALF]   = {120,114,28,25}
};

// Tiles of the dial to send to the screen, in 32-byte units.
static uint8_t dial_from=128,dial_to=208;

static void transfer(const void *src, volatile void *dst, unsigned bytes) {
    volatile uint32_t *dma = (volatile uint32_t *)0x040000d4;
    dma[0] = (uint32_t)src;
    dma[1] = (uint32_t)dst;
    dma[2] = 0x84000000 | (bytes>>2);
    __asm__ volatile ("nop; nop" ::: "memory");
}

static inline void pixel(uint8_t *tiles, int x, int y, int color) {
    tiles[(y>>3)*512+(x>>3)*64+(y&7)*8+(x&7)] = color;
}

static ROM_FN void label(uint8_t *tiles,int x,int y,const char *text,int ink) {
    for (;*text;text++,x+=4) {
        unsigned bits = glyphs[(unsigned char)*text];
        for (int j=0;j<5;j++)
            for (int i=0;i<3;i++)
                if (bits & (1u << (14-3*j-i))) {
                    pixel(tiles,x+i+1,y+j+1,230);
                    pixel(tiles,x+i,y+j,ink);
                }
    }
}

#ifdef CD_AUDIO
static ROM_FN
#else
static
#endif
void clock_text(volatile uint8_t *tiles,int y,unsigned ticks) {
    unsigned sec = ticks/72, min = sec/60;
    unsigned cs = ticks%72*100/72;
    volatile uint8_t *row = tiles+y*64;
    transfer(time_pairs[1][min%100],row,128);
    transfer(time_pairs[1][sec%60],row+128,128);
    transfer(time_pairs[0][cs],row+256,128);
}

// "--:--:--" before the green light, as in the PC (race/hud.c).
static ROM_FN void clock_dashes(volatile uint8_t *tiles,int y) {
    volatile uint8_t *row = tiles+y*64;
    transfer(time_pairs[1][100],row,128);
    transfer(time_pairs[1][100],row+128,128);
    transfer(time_pairs[0][100],row+256,128);
}

static inline __attribute__((always_inline)) void sprite(int n,int x,int y,unsigned shape,unsigned size,unsigned tile);
static ROM_FN void map_dot(int n,int x,int y,unsigned tile);
#ifdef SIX_CARS
#include "grid_hud.h"
#endif
static ROM_FN void results(int ink) {
    __builtin_memset(clock_tiles,230,4096);
    __builtin_memset(dial_tiles,230,4096);
#ifdef SIX_CARS
    if (duel) { field_results(ink); return; }
#endif
    const char *title = !duel ? "CONTRARRELOJ" : rival.finish==race.ticks ? "EMPATE" :
                        rival.place==1 ? "HAS GANADO" : "GANA LA CPU";
    label(clock_tiles,6,3,title,ink);
    for (int i=0;i<3;i++) {
        char lap[] = "VUELTA 1";
        lap[7] += i;
        label(clock_tiles,6,12+i*8,lap,race.times[i]==race.best ? ink : 251);
        clock_text(dial_tiles,8+8*i,race.times[i]);
    }
    label(clock_tiles,6,37,"TOTAL",ink);
    clock_text(dial_tiles,32,race.ticks);
    if (season.league) {
        score_round();
        int end=season.round==rounds(season.league);
        char points[]="TU 00  CPU 00";
        points[3]+=season.points/10;
        points[4]+=season.points%10;
        points[11]+=season.cpu/10;
        points[12]+=season.cpu%10;
        label(clock_tiles,6,45,points,ink);
        label(dial_tiles,4,45,save_error ? "ERROR SRAM" :
              reward==1 ? "CAPE THOR" : reward==2 ? "TOKYO BULLET" :
              !end ? "GUARDADO" : season.points>season.cpu ? "CAMPEON" :
              season.points==season.cpu ? "EMPATE" : "DERROTA",ink);
        label(clock_tiles,6,54,end ? "A  MENU" : "A  SIGUIENTE",251);
        label(dial_tiles,4,54,reward && reward<3 && !save_error ? "DESBLOQUEADO" :
              end ? "FIN DE COPA" : "B  MENU",251);
    } else {
#ifdef CD_AUDIO
        if (!duel) {
            label(clock_tiles,6,45,"FANTASMA",ink);
            label(dial_tiles,8,45,save_error ? "ERROR SRAM" : ghost_saved ? "GUARDADO" :
                  race.ticks>(G_MAX-1)*G_STEP ? "FUERA TIEMPO" : "SIN MEJORA",251);
        }
#endif
        label(clock_tiles,6,52,"START  REPETIR",251);
        label(dial_tiles,8,52,"A  MENU",251);
    }
    // Numerals normally show the road through their transparent borders.
    for (int i=512;i<2560;i++) if (!dial_tiles[i]) dial_tiles[i]=230;
}

static ROM_FN void status_labels(int message, int ink) {
    static const char *names[] = {"AUSTRIA","BRASIL","CANADA","CARIBE","ISLANDIA","JAPON","EE. UU."};
    transfer(clock_art+2048,clock_tiles+2048,2048);
#ifdef CD_AUDIO
    if (message==1) {
        int y=duel ? 34:50;
        if (storm.notice&1) { label(clock_tiles,0,y,"RECORD DE VUELTA",ink); y+=8; }
        if (storm.notice&2) label(clock_tiles,0,y,"RECORD DE PISTA",ink);
    }
#endif
    // Sin contador de vueltas ni código de coche: el PC tampoco los muestra.
    if (message==3 && duel) {
        char round[]="N1/5";
        if (season.league) {
            round[0]="NAPE"[season.league-1];
            round[1]+=season.round;
            round[3]='0'+rounds(season.league);
        }
#ifdef SIX_CARS
        label(clock_tiles,0,34,season.league ? round : duel==1 ? "UNICA" : "PRO",ink);
#else
        label(clock_tiles,0,34,season.league ? round : duel==1 ? "DUEL" : "PRO",ink);
#endif
        label(clock_tiles,0,42,names[circuit],251);
    } else if (message==3) {
        label(clock_tiles,0,50,names[circuit],251);
#ifdef CD_AUDIO
        if (ghost_match) label(clock_tiles,0,42,"FANTASMA",ink);
#endif
    }
#ifdef CD_AUDIO
    if (duel) pack_labels(message);
#endif
}

static ROM_FN void instruments(void) {
#ifdef CD_AUDIO
    // The projected field is needed before drawing the first world span.
    if (duel && FINISHED) finish_grid();
#elif defined(SIX_CARS)
    if (duel) project_grid();
#else
    if (duel) show_rival(&rival);
#endif
    const uint8_t *colors = ink_table[circuit];
    if (RESULTS_DUE()) {
#ifdef CD_AUDIO
        if (!PURSUIT) record_finish();
        if (TV_ACTIVE) { chart_ready=0; return; }
        if (!showing_results) prepare_chart();
        chart_ready=1;
#else
#ifdef SIX_CARS
        // Una fila nueva: se vuelve a componer y a subir la tabla.
        if (showing_results && duel && arrived_rows()!=shown_rows) showing_results=0;
#endif
        if (!showing_results) results(colors[0]);
#endif
        return;
    }
    speed = kmh(player.speed);
#ifdef CD_AUDIO
    chart_ready=0;
    prepare_sprite();
    needle=(race.tach*54+500000)/1000000;
#else
    needle = speed*36/shift_speed[selected][drive.gear];
    if (needle>54) needle=54;
#endif

    // This strip is static until the lap, vehicle, circuit or message changes.
    static int previous = -1;
    // Sentido contrario: como en el PC, solo la señal de prohibido (road_sign).
    int message = race.split_ticks ? 2 : title_ticks ? 3 : 0;
#ifdef CD_AUDIO
    // 80 steps of 36 Hz, visible nine out of every sixteen.
    unsigned age=race.ticks+after_finish-storm.notice_at;
    if (storm.notice && age<160 && ((age>>1)&15)<=8) message=1;
#endif
    int status = (circuit<<8) | (selected<<4) | (race.completed<<2) | message;
#ifdef CD_AUDIO
    status |= ghost_match<<28;
    if (message==1) status |= storm.notice<<24;
#endif
#ifdef SIX_CARS
    if (duel) status |= (duel<<12) | (grid_rank<<21);
#else
    if (duel) status |= (duel<<12) | (rival.place<<14);
#endif
    status |= (season.league<<16) | (season.round<<18);
    status_changed = showing_results || status!=previous;
    if (!status_changed) return;
    previous = status;
    status_labels(message,colors[0]);
}

static inline __attribute__((always_inline)) void sprite(int n,int x,int y,unsigned shape,unsigned size,unsigned tile) {
    volatile uint16_t *obj = (volatile uint16_t *)oam_base + 4*n;
    obj[0] = (y&255) | 0x2000 | (shape<<14);
    obj[1] = (x&511) | (size<<14);
    obj[2] = 512+tile;
}

#ifdef CD_AUDIO
static int panel_shift, dial_shift, displaced;

// Use absolute positions. Most of these sprites survive several VBlanks
// without a tile upload, so relative offsets would accumulate.
static ROM_FN void panel_pos(int n,int x,int y,int shift) {
    volatile uint16_t *a=(volatile uint16_t *)oam_base+4*n;
    a[0]=(a[0]&~255)|((y+shift)&255);
    a[1]=(a[1]&~511)|((x+shift)&511);
}

static ROM_FN void shake_panels(void) {
    displaced=panel_shift|dial_shift;
    if (!duel) panel_pos(0,3,3,panel_shift);
    else if (!PURSUIT) {
        for (int j=0;j<12;j++) panel_pos(24+j,3+32*(j&1),3+8*(j>>1),panel_shift);
        panel_pos(41,4,124,panel_shift);
    }
    panel_pos(1,220,146,dial_shift);
    panel_pos(3,174,118,dial_shift);
    panel_pos(42,174,150,dial_shift);
    panel_pos(43,206,150,dial_shift);
    panel_pos(2,225,120,panel_shift);
    panel_pos(52,231,136,panel_shift);
    panel_pos(5,228,90,panel_shift);
    panel_pos(6,228,80,panel_shift);
    if (!PURSUIT && !hide_map) {
        panel_pos(10,174,2,panel_shift);
        // Dots are projected from scratch each frame, after mirroring.
        for (int n=9;n<=23;n=n==9 ? 15:n+2) {
            if (n>9 && !duel) break;
            volatile uint16_t *a=(volatile uint16_t *)oam_base+4*n;
            if (a[0]!=512) panel_pos(n,a[1]&511,a[0]&255,panel_shift);
        }
    }
    if (REG16(oam_base+64)!=512) panel_pos(8,112,0,panel_shift);
}
#endif

// Puntos del minimapa (64 px desde x=174). En Espejo se reflejan dentro del mapa.
static ROM_FN void map_dot(int n,int x,int y,unsigned tile) {
    if (PURSUIT || hide_map) { REG16(oam_base+8*n)=512; return; }
    sprite(n,mirror ? 404-x : x,y,0,0,tile);
    if (mirror) REG16(oam_base+8*n+2) |= 1<<12;
}

// Both affine matrices share the top-down camera zoom. The shadow is
// a half-resolution 4 bpp mask in palette bank 14, blended onto BG2.
#ifdef CD_AUDIO
static ROM_FN
#else
static
#endif
void vehicle_sprites(int x, int y) {
    volatile uint16_t *oam = (volatile uint16_t *)oam_base;
    unsigned base = distance*256/760, scale=base;
    int rise=lift,shade_x=3,shade_y=3,loft=0;
#ifdef CD_AUDIO
    // Project the vertical displacement at the player's actual depth.
    // Keep the shadow anchored to the road and preserve the camera framing.
    if ((airborne==1 || airborne==LOFTED || skimming()) && !FINISHED) {
        int dy=height-body_altitude(0);
        int px=player.x/UNIT-camera_x,pz=player.z/UNIT-camera_z;
        int z=(pz*rotation_x-px*rotation_z)>>14;
        int ground=distance+((-pitch_s*z)>>8);
        int depth=distance+((pitch_c*dy-pitch_s*z)>>8);
        if (ground>=300 && dy<=0) {
            if (depth<300) depth=300;
            rise=(pitch_c*z*306/256)/ground-((pitch_s*dy+pitch_c*z)*306/256)/depth;
            if (rise>66) rise=66;
            scale=(base*depth+ground/2)/ground;
            if (scale<160) scale=160;
            // PC world.c: the sun is low, so the shadow moves away along
            // both world axes by the height of the car.
            int up=-dy*306/ground;
            if (up>40) up=40;
            loft=up;
            shade_x+=(up*(rotation_x+rotation_z)*(mirror ? -1:1))>>14;
            shade_y+=(up*(rotation_x-rotation_z)>>14)*pitch_c>>8;
        }
    }
#endif
#ifdef CD_AUDIO
    if (!menu_demo_on) car_shade(0,selected,x,y,direction()-yaw,base/2,loft);
#endif
    scale=scale*vehicle_zoom[selected]>>8;
    base=base*vehicle_zoom[selected]>>8;
    oam[3] = oam[15] = scale;
    if (mirror) { oam[3] = -scale; x = 240-x; }
#ifdef CD_AUDIO
    oam[11]=0;
    if (folded(0)) {
        int sx=scale,sy=scale;
        crushed_scale(direction()-yaw,&sx,&sy);
        oam[3]=mirror ? -sx:sx;
        oam[15]=sy;
    }
    else if (!flip_pose(0)) {
        int k=chassis[0].stretch;
        int sy=scale-((int)scale*k>>8);
        oam[11]=(sy*chassis[0].shear*(mirror ? 1:-1))>>8;
        oam[15]=sy;
    }
#endif
    oam[19] = oam[31] = base/2;
    if (mirror) oam[19] = -(base/2);
    oam[4*4] = ((y-64-rise)&255) | 0x2300;
    oam[4*4+1] = ((x-64)&511) | (3<<14);
    oam[4*4+2] = 512+CAR_TILE;
    oam[4*7] = ((y-32+shade_y)&255) | 0x0700;
    oam[4*7+1] = ((x-32+shade_x)&511) | (1<<9) | (2<<14);
    oam[4*7+2] = (512+SHADOW_TILE) | (14<<12);
#ifdef CD_AUDIO
    // The menu demo draws its objects by software, without rotation.
    if (!menu_demo_on) oam[4*7]=512;
    if ((cheats&WHEELS) && !menu_demo_on) oam[4*SHADE_OBJ]=512;
#endif
}

static ROM_FN void foreground_window(volatile uint8_t *vram) {
    volatile uint16_t *oam = (volatile uint16_t *)oam_base;
    if (!window_used) {
        oam[4*11] = 512;
        return;
    }
    // OBJ window 11 uses matrix 2 at the same scale as BG2. Inside
    // the mask BG2 remains visible, but both vehicle OBJs are hidden.
    transfer(window_tiles,vram+32*WINDOW_TILE,sizeof(window_tiles));
    const struct window_pos *pos = &window_pos[reduced];
    oam[35] = mirror ? -modes[reduced].pa : modes[reduced].pa;
    oam[39] = oam[43] = 0;
    oam[47] = modes[reduced].pd;
    oam[4*11] = (pos->cy-64) | 0x0b00;
    oam[4*11+1] = ((mirror ? 240-pos->cx : pos->cx)-64) | (2<<9) | (3<<14);
    oam[4*11+2] = 512+WINDOW_TILE;
    REG16(0x0400004a) = 0x043f;
}

// Original 14x14 road warnings, centred in a 16x16 OBJ. Keep the
// previous tile while blinking and only transfer when the sign changes.
static ROM_FN void road_sign(volatile uint8_t *vram) {
    int reversing = race.wrong_way>25 && race.backwards;
    int warning = reversing ? 16 : race.hint;
    if (!reversing && (race.sign_ticks&8))
        warning = 0;
    if (!warning || !race.running || FINISHED) {
        REG16(oam_base+8*8) = 512;
        return;
    }
    if (mirror && !reversing) warning=mirror_signs[warning-1];
    if (warning!=loaded_warning) {
        transfer(turn_signs[warning-1],vram+32*SIGN_TILE,256);
        loaded_warning = warning;
    }
    sprite(8,112,0,0,1,SIGN_TILE);
}

// Only initialization and stage changes need these palette and map transfers.
static ROM_FN void load_hud(int initial) {
    volatile uint8_t *vram = (volatile uint8_t *)obj_base;
    if (initial) {
        transfer(clock_art,vram,2048);
        transfer(clock_art+3584,vram+3584,512);
        volatile uint16_t *oam = (volatile uint16_t *)oam_base;
        oam[7] = oam[11] = oam[23] = oam[27] = 0;
        // The visible part of the dial starts at y=118. Only the first
        // 40 lines contain art. Clear the next tile row for y=158..159.
        REG16(0x04000050) = 1<<10;
        REG16(0x04000052) = 6 | (10<<8);
        sprite(0,3,3,0,3,0);
        sprite(1,220,146,1,0,224);
        // La palanca del PC ocupa las teselas 228-237. La luz empieza en 238.
#ifdef CD_AUDIO
        sprite(2,225,120,0,1,228);
        sprite(22,231,136,0,0,236);
#else
        sprite(2,229,132,1,0,228);
#endif
        // Cuadrante en 64x32 + dos 32x8: su sexta fila de tiles queda
        // libre para el indicador POS.
        sprite(3,174,118,1,3,128);
        sprite(18,174,150,1,1,192);
        sprite(20,206,150,1,1,200);
        oam[4*16]=512;
        sprite(5,228,90,2,2,BAR_TILE);
        oam[4*10] = 2 | (1<<14);
        oam[4*10+1] = 174 | (3<<14);
        oam[4*10+2] = (512+MAP_TILE) | (1<<12);
        showing_results = 0;
    }
    transfer(level->palette,(void *)0x05000000,512);
    transfer(level->palette,(void *)0x05000200,512);
    // Bank 1 is unused by the 8 bpp car and panel. Reuse their
    // original outline and road colours for the compact map.
    REG16(0x05000222) = level->palette[230];
    REG16(0x05000224) = level->palette[251];
    transfer(level->chart,vram+32*MAP_TILE,1024);
    int player_ink=ink_table[circuit][0];
#ifdef CD_AUDIO
    if (duel) player_ink=67;
#endif
    for (int y=0;y<5;y++)
        for (int x=0;x<5;x++)
            marker[y*8+x] = x && y && x<4 && y<4 ? player_ink : 230;
    transfer(marker,vram+32*MARKER_TILE,64);
}


// The bottom 16 lines of the clock are spare in duel mode. Split the
// upper 48 lines into one 64x32 and two 32x16 OBJs so a 32x32 car can
// occupy the reclaimed kilobyte. OBJ matrix 3 is independent of BG2.
#ifndef SIX_CARS
extern const uint8_t rivals[2][CAR_ANGLES][1024];
#endif

static ROM_FN void race_overlay(volatile uint8_t *vram,int init) {
    static const uint8_t *last;
    // The player marker relies on zero padding outside its 5x5 square.
    static uint8_t cpu_marker[64] __attribute__((aligned(4)));
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    if (init) {
        last=NULL;
#ifndef CD_AUDIO
        sprite(0,3,3,1,3,0);
        sprite(12,3,35,1,2,64);
        sprite(13,35,35,1,2,80);
#endif
        // Only rows 0 and 1 of tile 210 are on the dial at the bottom
        // of the screen. Keep both empty when building the CPU marker.
        for(int i=0;i<64;i++) {
            int x=i&7, y=i>>3;
            cpu_marker[i]=x>=1 && x<=5 && y>=2 && y<=6 ?
                (x==1 || y==2 || x==5 || y==6 ? 230 : ink_table[circuit][1]) : 0;
        }
        transfer(cpu_marker,vram+32*210,64);
    }
#ifdef CD_AUDIO
    field_panel(vram,init);
#else
    if (status_changed || init) {
        for (int half=0;half<2;half++)
            for (int row=0;row<2;row++)
                transfer(clock_tiles+2048+row*512+half*256,
                         vram+2048+half*512+row*256,256);
    }
#endif
#ifdef SIX_CARS
    field_objects(vram,init);
#else
    if (rival.finish) oam[4*15]=512;
    else {
        const struct course *course=level->course;
        int x=((rival.x-course->center_x)*course->scale)>>20;
        int z=((rival.z-course->center_z)*course->scale)>>20;
        map_dot(15,212+x,13+z,210);
    }
    if (!rival.scale) {
        oam[4*14]=512;
        return;
    }
    const uint8_t *img=rivals[selected==7][rival.frame];
    if (last!=img) {
        transfer(img,vram+3072,1024);
        last=img;
    }
    oam[51]=oam[63]=rival.scale;
    if (mirror) oam[51]=-rival.scale;
    oam[55]=oam[59]=0;
    oam[4*14]=((rival.screen_y-32)&255) | 0x2300;
    oam[4*14+1]=(((mirror ? 240-rival.screen_x : rival.screen_x)-32)&511) | (3<<9) | (2<<14);
    oam[4*14+2]=512+96;
#endif
}

static inline int lamp_frame(void) {
    // Boost can start between two lamp ticks while the counter is still
    // in the 0..14 range. Only the two lamp frames exist in ROM.
    if (drive.active || drive.charge<2000) return race.lamp==1;
    return drive.charge>=10000 && race.lamp<7;
}

// Solo se guarda en VRAM el fotograma visible del piloto del turbo.
static ROM_FN void draw_light(volatile uint8_t *vram,int light) {
    transfer(lights[light],vram+32*(LIGHT_TILE+8),256);
    sprite(6,228,80,0,1,LIGHT_TILE+8);
}

// Marcha como la palanca del PC: R, LO o HI.
#ifdef CD_AUDIO
extern const uint8_t gear_art[9][320];
static inline int gear_frame(void) { return race.lever>>1; }
#else
static ROM_FN void draw_gear(volatile uint8_t *vram) {
    static const char *const gears[] = {"R","LO","HI"};
    __builtin_memset(dial_tiles,0,128);
    label(dial_tiles,0,0,gears[drive.gear],251);
    transfer(dial_tiles,vram+7296,128);
}
#endif

// Una vez por fotograma: va en ROM para dejar la IWRAM a la escena y la física.
// La demo del menú usa el panel: al entrar y al salir se vuelve a cargar todo.
static int force_hud;
static ROM_FN void overlay(void) {
    // 'level' always points to the same IWRAM slot across stage changes.
    static const struct stage *loaded;
    static int loaded_mode;
    static const uint8_t *last_car;
    static int charge = -1, last_needle = -1, last_gear = -1, last_light = -1;
    volatile uint8_t *vram = (volatile uint8_t *)obj_base;
#ifdef CD_AUDIO
    // commit_triple waits for the previous IRQ before writing this state.
    obj_dirty=window_used || wide_driver>=0 ? COPY_WINDOW:0;
#endif
    if (force_hud) { loaded = NULL; force_hud = 0; }
    if (RESULTS_DUE()) {
        window_used = 0;
#ifdef CD_AUDIO
        // A final simulation tick while waiting for VBlank can make
        // RESULTS_DUE true after instruments prepared the driving HUD.
        chart_window=0;
        if (TV_ACTIVE) {
            loaded=NULL;
            for (int n=0;n<=61;n++) REG16(oam_base+8*n)=512;
            field_objects(vram,1);
            showing_results=0;
            return;
        }
        if (!chart_ready) return;
        loaded=NULL;
        loaded_warning=0;
        if (PURSUIT) chase_table(vram);
        else if (!duel || (!season.league && result_page==2)) draw_lap_chart(vram);
        else if (cup_table_active()) draw_cup_table(vram);
        else draw_cup_end(vram);
#else
        if (showing_results) return;
        transfer(clock_tiles,vram,4096);
        transfer(dial_tiles,vram+4096,4096);
        // Results overwrite the marker, lights and signs below the dial.
        // Restore these even on a restart of the same course.
        loaded = NULL;
        loaded_warning = 0;
        showing_results = 1;
        sprite(0,56,48,0,3,0);
        sprite(1,120,48,0,3,128);
        for (int n=2;n<=61;n++) REG16(oam_base+8*n)=512;
#endif
        return;
    }
    int init = loaded!=&stages[circuit] || loaded_mode!=duel;
    if (init) {
#ifdef CD_AUDIO
        obj_dirty=15;
#endif
        if (loaded_mode!=duel) {
            loaded=NULL;
            loaded_mode=duel;
            for (int n=12;n<=61;n++) REG16(oam_base+8*n)=512;
        }
        if (!loaded) last_needle = last_gear = last_light = -1;
        load_hud(!loaded);
        loaded = &stages[circuit];
    }
    // El minimapa se refleja con el volteo horizontal del objeto.
    REG16(oam_base+8*10) = (PURSUIT || hide_map) ? 512 : 2 | (1<<14);
    REG16(oam_base+8*10+2) = 174 | (3<<14) | (mirror<<12);
    if (duel) race_overlay(vram,init);
    else {
        // Contrarreloj: vueltas apiladas en y=24/32/40 y rótulos en y=50.
        int c=race.completed;
        unsigned now=race.ticks-race.lap_start;
        if (race.running) clock_text(vram,8,race.ticks);
        else clock_dashes(vram,8);
        if (status_changed) {
            transfer(clock_art+2048,vram+2048,1024);
            transfer(clock_tiles+3072,vram+3072,1024);
            if (c>=2) clock_text(vram,32,race.times[1]);
        }
        if (race.running) clock_text(vram,24,c ? race.times[0] : now);
        else clock_dashes(vram,24);
        if (c) clock_text(vram,c<3 ? 24+8*c:40,c<3 ? now:race.times[2]);
    }
    if (last_needle!=needle) {
#ifdef CD_AUDIO
        obj_dirty|=COPY_DIAL;
#endif
        // Neighbouring needles share all but a few of the forty tiles.
        dial_from=128; dial_to=208;
        if (init || last_needle<0) transfer(dials[needle],vram+4096,2560);
        else {
            const uint32_t *a=dial_masks[last_needle],*b=dial_masks[needle];
            int first=40,last=0;
            for (int j=0;j<2;j++)
                for (unsigned bits=a[j]|b[j];bits;bits&=bits-1) {
                    int t=32*j+__builtin_ctz(bits);
                    if (t<first) first=t;
                    last=t+1;
                    transfer(dials[needle]+64*t,vram+4096+64*t,64);
                }
            dial_from=128+2*first; dial_to=128+2*last;
        }
        last_needle = needle;
    }
    // The last two tile rows of the 64x64 dial are below the screen.
    // Reuse them for independent 16x8 and 8x8 LCD and gear sprites.
    transfer(readout[speed%1000],vram+7168,128);
#ifdef CD_AUDIO
    int gear=gear_frame();
    if (last_gear!=gear) {
        last_gear=gear;
        transfer(gear_art[gear],vram+228*32,320);
    }
#else
    if (last_gear!=drive.gear) {
        last_gear = drive.gear;
        draw_gear(vram);
    }
#endif
    int next_charge = drive.charge*24/10000;
    if (charge!=next_charge) {
        charge = next_charge;
        transfer(bars[charge],vram+32*BAR_TILE,512);
    }
    unsigned frame = ((direction()-yaw+512/CAR_ANGLES)&1023)/(1024/CAR_ANGLES);
#ifdef CD_AUDIO
    extern const uint8_t enf_glow[8][128][2][128];
    static int displayed=-1,last_glow=-1;
    int changed=displayed!=sprite_index;
    if (changed) {
        obj_dirty|=COPY_CAR;
        transfer(sprite_pixels,vram+32*CAR_TILE,4096);
        transfer(sprite_pixels+1024,vram+32*SHADOW_TILE,512);
        displayed=sprite_index;
    }
    // Affine OBJ coordinates keep the pulse attached to the roof through
    // turns, zoom, mirror and foreground masks. Restore the unlit tiles.
    int glow=-1;
    if (selected==3 && drive.active && !airborne && sprite_index<11*CAR_ANGLES && !window_used && !FINISHED)
        glow=((10000-drive.charge)/500)&7;
    if ((changed && glow>=0) || (!changed && glow!=last_glow)) {
        obj_dirty|=COPY_CAR;
        for (int j=0;j<2;j++) {
            int offset=((3+j)*8+3)*64;
            const uint8_t *src=glow<0 ? (const uint8_t *)sprite_pixels+offset :
                                  enf_glow[glow][sprite_index&127][j];
            transfer(src,vram+32*CAR_TILE+offset,128);
        }
    }
    last_glow=glow;
#else
    const uint8_t *car = cars[selected][frame];
    if (last_car!=car) {
        transfer(car,vram+32*CAR_TILE,4096);
        transfer(shadows[selected][frame],vram+32*SHADOW_TILE,512);
        last_car = car;
    }
#endif
    int light = lamp_frame();
    if (last_light!=light) {
        last_light = light;
        draw_light(vram,light);
    }
    const struct course *course = level->course;
    int x = ((player.x/UNIT-course->center_x)*course->scale)>>20;
    int z = ((player.z/UNIT-course->center_z)*course->scale)>>20;
    map_dot(9,213+x,15+z,MARKER_TILE);
    vehicle_sprites(screen_x*3/2,screen_y*3/2);
#ifdef CD_AUDIO
    if ((wrecked(0) && !tumble_frame(0)) || (PURSUIT && FINISHED && grid_rank>1))
        REG16(oam_base+4*8)=REG16(oam_base+7*8)=REG16(oam_base+SHADE_OBJ*8)=512;
#endif
    foreground_window(vram);
    road_sign(vram);
#ifdef CD_AUDIO
    if (displaced|panel_shift|dial_shift) shake_panels();
#endif
}

#pragma GCC pop_options
