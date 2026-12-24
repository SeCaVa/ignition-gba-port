#pragma once
extern const uint8_t ch_icons[2048],ch_digits[7][256],ch_blasts[10][128];
extern const uint8_t ch_msg[13][384],ch_banks[128],ch_results[],podium_art[];
#define chart_data ((const uint8_t *)unpack_buffer)
extern const uint16_t menu_palette[256];

// Reuse the two timers, the POS backing tiles and the minimap. No new
// dynamic buffer is needed in EWRAM or in the triple-buffer IRQ.
static ROM_FN void badge(int n,int x,int y,int shape,int size,int tile,int bank) {
    volatile uint16_t *a=(volatile uint16_t *)oam_base+4*n;
    a[0]=(y&255)|(shape<<14);
    a[1]=(x&511)|(size<<14);
    a[2]=(512+tile)|(bank<<12);
}

static ROM_FN int bar_y(int i) {
    if (!race.running || race.ticks<100 || (!i && !race.quarter && race.segment>level->course->count*3/4)) return 113;
    int piece=i ? cars_on_track[i-1].piece : race.segment;
    return 113-104*piece/level->course->count;
}

static ROM_FN void chase_panel(volatile uint8_t *vram,int init) {
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    if (init) {
        oam[0]=512;
        transfer(ch_banks,(void *)0x05000220,128);
        for (int i=0;i<6;i++) transfer(ch_icons+128*grid_model(i),vram+128*i,128);
        transfer(ch_icons+11*128,vram+24*32,640);
        for (int i=0;i<4;i++) badge(30+i,6,-3+32*i,2,1,28+4*i,1);
        transfer(ch_digits[6],vram+456*32,256);
        transfer(ch_msg[0],vram+208*32,384);
    }
    for (int i=0;i<6;i++) {
        if (FINISHED || (i && cars_on_track[i-1].finish)) oam[4*(24+i)]=512;
        else badge(24+i,2,bar_y(i)-8,0,1,4*i,1);
    }
    if (FINISHED) oam[4*34]=512;
    else badge(34,16,bar_y(chase.leader)-8,0,1,24,1);
    unsigned dt=race.ticks+after_finish-chase.stamp;
    if (chase.out>=0 && dt<60) {
        // PC f60c runs from 1 to 10 in steps of 0.3 at 36 Hz.
        transfer(ch_blasts[(10+3*(dt>>1))/10],vram+44*32,128);
        badge(35,2,bar_y(chase.out)-8,0,1,44,3);
    } else oam[4*35]=512;

    transfer(ch_digits[grid_rank-1],vram+448*32,256);
    badge(41,4,125,2,2,448,2);
    if (!FINISHED) {
        transfer(ch_digits[chase.alive-1],vram+464*32,256);
        badge(44,19,125,2,2,456,2);
        badge(45,34,125,2,2,464,2);
    } else oam[4*44]=oam[4*45]=512;
    int warning=!FINISHED && grid_rank==chase.alive;
    int message=chase.out>=0 && dt<160;
    if (message) {
        transfer(ch_msg[chase.out ? 1+grid_model(chase.out) : 12],vram+220*32,128);
        transfer(ch_msg[chase.out ? 1+grid_model(chase.out) : 12]+128,vram+472*32,256);
    }
    for (int i=0;i<3;i++) {
        if (warning) badge(46+i,72+32*i,message ? 142 : 150,1,1,208+4*i,4);
        else oam[4*(46+i)]=512;
        if (message && ((dt>>1)&15)<=8) badge(49+i,72+32*i,150,1,1,i ? 468+4*i : 220,4);
        else oam[4*(49+i)]=512;
    }
}

// PC camera.c advances the visible width by 10 of 320 pixels per step.
// WIN0 masks only the unrevealed part of the current OBJ row, so the
// underlying course keeps running and no tile data needs to be recopied.
static unsigned chart_window;
static ROM_FN int reveal_rows(int count,int reverse) {
    int t=after_finish-FINISH_WAIT;
    if (t<0) return 0;
    int row=t/64;
    if (row>=count) return count;
    int y=22+20*(reverse ? 5-row : row);
    int x=(t%64)*240/64;
    REG16(0x04000040)=(x<<8)|240;
    REG16(0x04000044)=(y<<8)|(y+16);
    REG16(0x04000048)=0x002f;
    REG16(0x0400004a)=0x043f;
    chart_window=0x2000;
    return row+1;
}

static ROM_FN void result_strip(int obj,int x,int y,int pieces,int tile) {
    for (int j=0;j<pieces;j++) sprite(obj+j,x+32*j,y,1,2,tile+16*j);
}

// The table unfolds from sixth to first. Use native palette OBJ graphics
// over the live course, with no championship points or lap time column.
static ROM_FN void chase_table(volatile uint8_t *vram) {
    int rows=reveal_rows(chase.alive<=1 || finish_locked ? DRIVERS:DRIVERS-chase.alive,1);
    if (!showing_results) {
        for (int n=0;n<=52;n++) REG16(oam_base+8*n)=512;
        transfer(menu_palette,(void *)0x05000200,512);
        transfer(chart_data,vram,8*512);
        result_strip(0,72,3,3,0);
        result_strip(3,40,142,5,48);
        shown_rows=0;
        showing_results=1;
    }
    while (shown_rows<rows) {
        int i=5-shown_rows++,id=race_order[i],model=grid_model(id);
        int tile=128+48*i;
        const uint8_t *r=chart_data+8*512;
        transfer(r+i*512,vram+tile*32,512);
        transfer(r+(6+(id ? model : 11))*512,vram+(tile+16)*32,512);
        transfer(r+(18+model)*512,vram+(tile+32)*32,512);
        result_strip(8+3*i,86,22+i*20,2,tile);
        result_strip(10+3*i,(i&1) ? 148 : 59,22+i*20,1,tile+32);
    }
}

// PC championship sequence: times, round points, standings or retry.
static ROM_FN int cup_table_active(void) {
    return !season.league || (result_page<2 || (result_page==2 && !cup_retry()));
}

// 8bpp OBJ strips are stored as independent 32x16 blocks.
static ROM_FN void cup_panel(volatile uint8_t *dst,const char *s,int count,int width) {
    extern const uint8_t pc_letters[96][10][8];
    const uint8_t *base=width==96 ? chart_data+32768+4*2048 : chart_data+(38+16+(width==32 ? 2:0))*512;
    transfer(base,clock_tiles,width*16);
    for (int i=0;i<count;i++) if (s[i]!=' ') {
        for (int y=3;y<13;y++) for (int x=0;x<6;x++) {
            int u=(width-count*6)/2+i*6+x;
            int k=(u>>5)*512+(y>>3)*256+((u&31)>>3)*64+(y&7)*8+(u&7);
            clock_tiles[k]=pc_letters[s[i]-32][y-3][x*8/6];
        }
    }
    transfer(clock_tiles,dst,width*16);
}

static ROM_FN void chart_time(volatile uint8_t *dst,unsigned t) {
    if (!t) { cup_panel(dst,"EN PISTA",8,64); return; }
    char buf[8];
    for (int j=0;j<3;j++) {
        unsigned v=!j ? t/4320%100 : j==1 ? t/72%60 : t%72*100/72;
        buf[3*j]='0'+v/10;
        buf[3*j+1]='0'+v%10;
        if (j<2) buf[3*j+2]=':';
    }
    cup_panel(dst,buf,8,64);
}

static ROM_FN void cup_value(volatile uint8_t *dst,int i,int id) {
    if (result_page) {
        int p=result_page==1 ? place_points[i] : cup_table.points[id];
        char digits[2]={'0'+p/10,'0'+p%10};
        cup_panel(dst,digits+(p<10),2-(p<10),64);
    } else {
        chart_time(dst,finish_times[id]);
    }
}

static ROM_FN void draw_cup_table(volatile uint8_t *vram) {
    int rows=result_page ? DRIVERS : reveal_rows(arrived_rows(),0);
    if (!showing_results) {
        const uint8_t *cup=chart_data+38*512;
        int next=result_page==2 && season.round<rounds(season.league);
        for (int n=0;n<=52;n++) REG16(oam_base+8*n)=512;
        transfer(menu_palette,(void *)0x05000200,512);
        transfer(result_page ? cup+(result_page-1)*1536 : chart_data,vram,1536);
        int hint=result_page==1 && cup_retry() ? 19 : next ? 11:6;
        transfer(season.league ? cup+hint*512 : chart_data+36096+8*2048,vram+1536,2560);
        result_strip(0,72,3,3,0);
        result_strip(3,40,142,5,48);
        shown_rows=0;
        showing_results=1;
    }
    while (shown_rows<rows) {
        int i=shown_rows++,id=result_page==2 ? overall[i] : race_order[i];
        int model=grid_model(id),tile=128+64*i,obj=8+5*i,y=22+20*i;
        const uint8_t *r=chart_data+8*512;
        volatile uint8_t *dst=vram+tile*32;
        const uint8_t *compact=chart_data+62*512;
        transfer(compact+(11+i)*256,dst,256);
        transfer(compact+model*256,dst+1792,256);
        if (id) transfer(r+(6+model)*512,dst+256,512);
        else cup_panel(dst+256,driver_name,3,32);
        cup_value(dst+768,i,id);
        sprite(obj,62,y,0,1,tile);
        result_strip(obj+1,79,y,3,tile+8);
        sprite(obj+4,(i&1) ? 177:44,y,0,1,tile+56);
    }
}

// The finished race no longer needs the car cache. Reuse it for one
// results page at a time, before VBlank, and invalidate every car slot.
static ROM_FN int cup_medal(void) {
    for (int i=0;i<3;i++) if (!overall[i]) return i;
    return 3;
}

static ROM_FN void prepare_chart(void) {
    int bank=PURSUIT || cup_table_active() ? 0 : cup_retry() ? 1 : 2;
    sprite_index=-1;
    __builtin_memset(cached_view,0,sizeof(cached_view));
    unpack_block(ch_results,bank,unpack_buffer);
    if (!season.league && !PURSUIT) unpack_block(ch_results,3,(uint8_t *)unpack_buffer+36096);
    if (bank) unpack_block(ch_results,4,(uint8_t *)unpack_buffer+32768);
    if (bank==2 && cup_medal()<3)
        unpack_block(podium_art+512,3*(season.league-1)+cup_medal(),clock_tiles);
}

static ROM_FN void cup_banner(volatile uint8_t *vram,int slot,int y,int panel) {
    transfer(chart_data+panel*2048,vram+slot*2048,2048);
    result_strip(slot*4,56,y,4,slot*64);
}

// PC stage 7 advances at 36 Hz. Reposition OAM only after the first
// upload. Affine matrix 31 is free while the driving HUD is hidden.
static ROM_FN void ending_motion(void) {
    int t=(after_finish-ending_start)>>1;
    volatile uint16_t *oam=(volatile uint16_t *)oam_base;
    if (cup_retry()) {
        if (restarts_left) return;
        int y=t>=16 ? 47 : ((79*sin_turn((t*163+5)/10))>>20)-32;
        for (int j=0;j<3;j++) sprite(24+j,72+j*32,y,0,2,384+32*j);
    } else if (cup_medal()<3) {
        if (!t) { oam[96]=512; return; }
        if (t>=25) { sprite(24,18,8,0,3,384); return; }
        oam[31*16+3]=oam[31*16+15]=6400/t;
        oam[31*16+7]=oam[31*16+11]=0;
        oam[96]=0x2100|8;
        oam[97]=18|(31<<9)|(3<<14);
        oam[98]=512+384;
    }
}

static ROM_FN void draw_cup_end(volatile uint8_t *vram) {
    if (showing_results) { ending_motion(); return; }
    const uint8_t *extra=chart_data+32768;
    for (int n=0;n<=52;n++) REG16(oam_base+8*n)=512;
    if (cup_retry()) {
        transfer(menu_palette,(void *)0x05000200,512);
        cup_banner(vram,0,8,restarts_left ? grid_rank-4 : 3);
        cup_banner(vram,1,29,4+restarts_left);
        if (restarts_left) {
            transfer(extra+12*2048,vram+12288,256);
            for (int i=0;i<restarts_left;i++)
                sprite(24+i,112+(2*i+1-restarts_left)*10,48,0,1,384);
            cup_banner(vram,2,68,8+!retry_choice);
            transfer(extra+11*2048,vram+10240,2048);
            result_strip(20,56,110,4,320);
        } else transfer(extra+12*2048+256,vram+12288,3072);
        cup_banner(vram,3,88,10+retry_choice);
        cup_banner(vram,4,137,12);
    } else {
        int medal=cup_medal(), league=season.league-1;
        transfer(podium_art,(void *)0x05000200,512);
        if (medal<3) transfer(clock_tiles,vram+12288,4096);
        int x=medal<3 ? 100:72;
        transfer(chart_data+medal*2048,vram,1536);
        transfer(extra+league*2048,vram+1536,1536);
        int points=cup_table.points[0];
        char score[]="00 PUNTOS";
        score[0]+=points/10;
        score[1]+=points%10;
        cup_panel(vram+3072,score+(points<10),9-(points<10),96);
        transfer(extra+5*2048,vram+4608,1536);
        for (int j=0;j<3;j++) result_strip(j*3,x,12+j*20,3,48*j);
        result_strip(9,72,140,3,144);
        if (reward && !save_error) {
            cup_banner(vram,3,77,5+reward);
            cup_banner(vram,4,96,9+reward);
        } else cup_banner(vram,3,88,save_error ? 14 : medal ? 5:4);
        if (!save_error) {
            transfer(extra+(medal ? 10 : 6+league)*2048,vram+10240,2048);
            result_strip(20,56,115,4,320);
        }
    }
    showing_results=1;
    ending_motion();
}

// The PC orders the old ghost ahead on ties. Its time must survive
// ghost_commit replacing the SRAM record with the new personal best.
static ROM_FN void draw_lap_chart(volatile uint8_t *vram) {
    if (showing_results) return;
    for (int n=0;n<=52;n++) REG16(oam_base+8*n)=512;
    transfer(menu_palette,(void *)0x05000200,512);
    const uint8_t *solo=chart_data+36096;
    transfer(solo+(duel ? 7:6)*2048,vram,2048);
    result_strip(0,56,3,4,0);
    transfer(duel ? solo+8*2048 : chart_data+1536,vram+2048,2560);
    result_strip(4,40,142,5,64);
    int pair=!duel && ghost_target;
    for (int i=0;i<4+pair;i++) {
        int tile=144+64*i;
        volatile uint8_t *dst=vram+tile*32;
        unsigned ticks;
        if (i<=pair) {
            int ghost=pair && i==(ghost_target>race.ticks);
            cup_panel(dst,ghost ? "FANTASMA" : driver_name,ghost ? 8:3,64);
            ticks=ghost ? ghost_target : race.ticks;
        } else {
            int lap=i-1-pair;
            char label[]="VUELTA 1";
            label[7]+=lap;
            cup_panel(dst,label,8,64);
            ticks=race.times[lap];
        }
        chart_time(dst+1024,ticks);
        result_strip(9+4*i,56,22+i*19+(i>pair ? 4:0),4,tile);
    }
    if (!duel) {
        int status=save_error ? 3 : ghost_saved ? 0 :
            !ghost_on || (cheats&(ALL_CARS|ALL_TRACKS)) ? 4 :
            race.ticks>(G_MAX-1)*G_STEP ? 2 : 1;
        transfer(solo+status*2048,vram+14848,1536);
        result_strip(29,72,122,3,464);
    }
    showing_results=1;
}
#undef chart_data
