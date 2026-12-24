#pragma once
// Both the menus and the race use two Mode 4 pages. Leave OBJ VRAM, the
// object palette and the cached HUD intact when the player opens Pause.
extern const uint16_t menu_palette[256];
extern const uint8_t menu_pages[36+STAGE_COUNT+79][38400];
#ifdef CD_AUDIO
extern const uint8_t garage_views[] __attribute__((aligned(4)));
#else
extern const uint8_t garage_views[11][48][60][112];
#endif
extern const uint8_t menu_patches[];

// Rectángulos x,y,w,h + píxeles sobre una página de copa (ver menu_assets.py).
static ROM_FN void apply_patch(volatile uint8_t *base,int n) {
    const uint8_t *p=menu_patches+(menu_patches[2*n]|menu_patches[2*n+1]<<8);
    for (;p[3];) {
        int x=p[0],y=p[1],w=p[2],h=p[3];
        p+=4;
        for (int j=0;j<h;j++)
            for (int i=0;i<w;i++,p++) {
                int px=x+i;
                volatile uint16_t *d=(volatile uint16_t *)(base+(y+j)*240+(px&~1));
                *d = px&1 ? (*d&0xff)|(*p<<8) : (*d&0xff00)|*p;
            }
    }
}

static ROM_FN void page_image(int image,volatile uint8_t *base) {
#ifdef CD_AUDIO
    extern const uint32_t menu_index[][2];
    extern const uint8_t menu_delta[];
    unpack_block(menu_pages,menu_index[image][0],unpack_buffer);
    const uint8_t *p0=menu_delta+menu_index[image][1];
    const uint8_t *end=menu_delta+menu_index[image+1][1];
    while (p0<end) {
        unsigned off=p0[0]+256*p0[1], n=p0[2]+256*p0[3];
        p0+=4;
        __builtin_memcpy((uint8_t *)unpack_buffer+off,p0,n);
        p0+=n;
    }
    // Con la demo, la página se queda en el búfer y se compone en cada fotograma.
    if (base==(volatile uint8_t *)unpack_buffer) return;
#ifdef MENU_DEMO
    // Sin demo (Controles desde la pausa) el fondo de la página es negro.
    if (image<4 || image>7) {
        uint8_t *p=(uint8_t *)unpack_buffer;
        for (int i=0;i<38400;i++)
            if (p[i]==menu_keys[0] || p[i]==menu_keys[1]) p[i]=menu_dim[0];
    }
#endif
    transfer(unpack_buffer,base,38400);
#else
    transfer(menu_pages[image],base,38400);
#endif
}

enum menu_screen { MAIN_MENU=1, TRACK_MENU, CAR_MENU, HELP_MENU, PAUSE_MENU, LEAGUE_MENU, SPEED_MENU,
    MODE_MENU,OPTIONS_MENU,TIMES_MENU };
#ifdef CD_AUDIO
#include "pc_menu.h"
#endif
static int restore_palette;

static ROM_FN void menu_refresh(void) {
    while (REG16(0x04000006)>=160) {}
    while (REG16(0x04000006)<160) {}
}

static ROM_FN void turntable(volatile uint8_t *base,int model,int angle) {
#ifdef CD_AUDIO
    // Independent rotations, even after changing car. The LZ4 dictionary
    // and its output share the old 6720-byte slot before demo_class.
    enum { FRAME=112*60, CROP=72*45 };
    _Static_assert(2*CROP<=FRAME,"garage scratch overflow");
    uint8_t *spare=(uint8_t *)(menu_demo_on ? unpack_buffer+9600 : unpack_buffer);
    transfer(garage_views+FRAME,spare,CROP);
    unpack_block(garage_views+FRAME+CROP,model*48+angle,spare+CROP);
    for (int row=0; row<60; ++row)
        transfer(garage_views+112*row,base+240*(84+row)+64,112);
    for (int row=0; row<45; ++row)
        transfer(spare+CROP+72*row,base+240*(91+row)+84,72);
#else
    const uint8_t (*view)[112]=garage_views[model][angle];
    for (int row=0; row<60; ++row)
        transfer(view[row],base+240*(84+row)+64,112);
#endif
}

// Texto 3x5 ampliado al doble sobre la página Mode 4 (escrituras de 16 bits).
static ROM_FN void page_text(volatile uint8_t *base,int x,int y,const char *text) {
    static int ink;
    if (!ink) {
        int best=-1;
        for (int i=1;i<256;i++) {
            unsigned c=menu_palette[i];
            int l=(c&31)+(c>>5&31)+(c>>10&31);
            if (l>best) { best=l; ink=i; }
        }
    }
    for (;*text;text++,x+=8) {
        unsigned bits=glyphs[(unsigned char)*text];
        for (int j=0;j<5;j++)
            for (int i=0;i<3;i++)
                if (bits & (1u << (14-3*j-i)))
                    for (int d=0;d<4;d++) {
                        int px=x+2*i+(d&1), py=y+2*j+(d>>1);
                        volatile uint16_t *p=(volatile uint16_t *)(base+py*240+(px&~1));
                        *p = px&1 ? (*p&0xff)|(ink<<8) : (*p&0xff00)|ink;
                    }
    }
}

#ifndef CD_AUDIO
static int restarts_left;
#else
static ROM_FN void spend_retry(void) {
    if (restarts_left<=0) return;
    --restarts_left;
    if (season.round && checkpoint.league==season.league && checkpoint.round==season.round) {
        saved_tries=restarts_left;
        save_grid();
    }
}
#endif
static ROM_FN void begin_round(void) {
    restarts_left=3;
    mirror=0;
    circuit=cup_route[season.league-1][season.round];
    selected=season.car;
    duel=season.league>=3 ? 2 : 1;
    mirror=season.league==4;
    reset();
}

static ROM_FN int league_page(int league) {
    return league>cleared+1 ? 1 : checkpoint.league==league ? 2 : cleared>=league ? 3 : 0;
}

#ifdef CD_AUDIO
// Only real button edges enter the history. D-pad auto-repeat is for navigation.
static ROM_FN int title_code(unsigned *history,unsigned key) {
    if (!key) return 0;
    if ((key&(key-1)) || (key&12)) { *history=0; return 0; }
    // Octal digits: A=0 B=1 right=2 left=3 up=4 down=5 R=6 L=7.
    unsigned digit=0;
    if (key>=16) { key>>=2; }
    while (key>1) { digit++; key>>=1; }
    unsigned h=*history=(*history<<3)|digit;
    if ((h&07777777777u)==04455323210u) {
        cheats|=KONAMI|ALL_CARS|ALL_TRACKS;
        cleared=4;
    } else if (((h>>3)&07777)==07676) {
        switch (digit) {
        case 0: cheats|=ALL_CARS; break;
        case 1: cheats|=ALL_TRACKS; break;
        case 4: cheats=(cheats^TALL)&~FLAT; break;
        case 5: cheats=(cheats^FLAT)&~TALL; break;
        case 3: cheats^=WHEELS; break;
        case 2: cheats^=SPIN; break;
        default: return 0;
        }
    } else return 0;
    *history=0;
    return 1;
}

static ROM_FN void camera_code(unsigned pressed,unsigned keys) {
    static int step;
    static unsigned last_tick;
    if (pressed&12 || (keys&768)==768 || FINISHED) { step=0; return; }
    unsigned shoulder=pressed&768;
    if (!shoulder) return;
    // Keep ordinary zoom adjustments on different corners independent.
    if (race.ticks-last_tick>144) step=0;
    last_tick=race.ticks;
    if (shoulder==((step&1) ? 256:512)) ++step;
    else step=shoulder==512;
    if (step==6) { cheats^=LOW_CAM; step=0; }
}
#endif

// Returns the next free page. Menu time never enters the 72 Hz accumulator.
static ROM_FN unsigned browse(unsigned page,int paused) {
#ifdef CD_AUDIO
    iris_stop();
    if (paused) pause_song(0);
#endif
    silence();
    REG16(0x04000050)=REG16(0x04000054)=0;
#ifdef CD_AUDIO
    sprite_index=-1;
    __builtin_memset(cached_view,0,sizeof(cached_view));
#endif
    int screen=paused ? PAUSE_MENU : MAIN_MENU;
    int parent=screen, choice=0, confirm=0;
#ifdef CD_AUDIO
    int cursor=-1;
    char draft[4]={0};
    int mode_choice=0,option=0,board=0,idle=0;
    unsigned history=0;
    int tier=free_class,maximum=cleared>3 ? 3 : cleared;
    const char *names[]={"NOVATO","AMATEUR","PRO","ESPEJO"};
    const int pc=36+STAGE_COUNT;
#endif
    int track=circuit, car=selected, mode=duel;
    int league=checkpoint.league ? checkpoint.league : cleared>=3 ? 4 : cleared+1;
    int source=MAIN_MENU, cup=0, resume=0, keep=0;
    int last=-1, angle=0, hold=0, frame=0;
    unsigned previous=~REG16(0x04000130)&1023;
    volatile int *state=(volatile int *)0x020000a0;
    const int extra=20+STAGE_COUNT;
#ifdef MENU_DEMO
    int demo=!paused;
    unsigned phase[11]={0};
    int slide_dir=0,sliding=0;
    volatile uint8_t *canvas=(volatile uint8_t *)unpack_buffer;
    uint32_t clock=cycles();
    unsigned latched=0;
    int displayed=-1;
    uint32_t reveal=0;
    if (demo) demo_begin(page);
#endif
    for (;;) {
        int steps=1;
#ifdef MENU_DEMO
        // Desde la pausa, MENU PRINCIPAL deja la carrera: empieza la demo.
        if (!demo && screen==MAIN_MENU) {
            demo=1;
            demo_begin(page);
            clock=cycles();
            last=-1;
        }
        if (!demo) menu_song(stage_music[circuit]);
#endif
        int image;
#ifdef CD_AUDIO
        int credits=screen==MAIN_MENU && idle>=600;
        if (credits) image=pc+48+((idle-600)/270)%13;
        else if (screen==MAIN_MENU) image=pc+4+choice;
        else if (screen==MODE_MENU) image=pc+mode_choice;
        else if (screen==TIMES_MENU) image=pc+29+board;
        else if (screen==HELP_MENU) image=parent==PAUSE_MENU ? pc+80+manual_box : manual_box ? pc+79 : 8;
        else if (screen==OPTIONS_MENU) image=pc+(option==6 ? 78 : option==5 ? 61 : 43+option);
        else if (screen==SPEED_MENU) image=pc+62+4*maximum+tier;
        else if (screen==TRACK_MENU) {
            int n=0;
            while (n<6 && itinerary[n]!=track) ++n;
            image=pc+8+7*((cheats&ALL_TRACKS) || cleared>2 ? 2 : cleared)+n;
        } else
#endif
        if (screen==MAIN_MENU) image=choice;
        else if (screen==PAUSE_MENU) image=(4+choice)|(confirm<<9);
        else if (screen==HELP_MENU) image=8;
        else if (screen==LEAGUE_MENU) image=(extra+2+4*(league>3 ? 2 : league-1)+league_page(league))|(league>3 ? 256 : 0);
        else if (screen==SPEED_MENU) image=extra+14+mode-1;
        else if (screen==TRACK_MENU)
            image=available(track) ? 9+track : extra+track-4;
        else {
            while (!car_open(car)) car=(car+1)%11;
            image=9+STAGE_COUNT+car;
        }
#ifdef MENU_DEMO
        if (demo) {
            // Refrescos de pantalla desde la vuelta anterior: el garaje y la
            // repetición de teclas van al mismo ritmo que sin la demo.
            uint32_t now=cycles();
            steps=(now-clock)/DEMO_REFRESH;
            clock+=steps*DEMO_REFRESH;
            if (!steps) steps=1;
            if (screen!=CAR_MENU) slide_dir=0;
            int finish=sliding && (screen!=CAR_MENU || slide_dir || slide.tick>=22);
            if (finish) {
                for (int j=0;j<4;j++) phase[slide.model[j]]=slide.phase[j];
                last=-2;
            }
            if (slide_dir) {
                for (int y=0;y<44;y++)
                    transfer(garage_slide.blank[y],canvas+(40+y)*240+52,136);
                for (int y=0;y<60;y++)
                    transfer(garage_slide.strip[y],canvas+(84+y)*240+28,184);
                classify((const uint8_t *)canvas,40,84,13,47);
                classify((const uint8_t *)canvas,84,144,7,53);
            } else if (sliding && !finish) {
                // VBlank advances the four objects independently of the demo.
            } else if (image!=last) {
                page_image(image&255,canvas);
                if (screen==LEAGUE_MENU && cleared>=3) apply_patch(canvas,league-1);
                angle=frame=0;
                if (screen==CAR_MENU) {
                    turntable(canvas,car,phase[car]/1000);
                    car_neighbours(canvas,car,phase[neighbour(car,-1)]/1000,
                                   phase[neighbour(car,1)]/1000);
                }
                if (screen==TIMES_MENU) {
                    time_page(canvas,board);
                    __builtin_memset((void *)(canvas+145*240),0,15*240);
                    if (cursor<0) {
                        page_text(canvas,6,147,"SEL NOMBRE");
                        page_text(canvas,96,147,driver_name);
                        page_text(canvas,164,147,"B VOLVER");
                    } else {
                        page_text(canvas,6,146,"NOMBRE");
                        page_text(canvas,72,146,draft);
                        page_text(canvas,112,146,"A OK   B VOLVER");
                        for (int j=0;j<6;j+=2)
                            *(volatile uint16_t *)(canvas+157*240+72+8*cursor+j)=
                                *(volatile uint16_t *)(canvas+146*240+6);
                    }
                }
                if (screen==OPTIONS_MENU) {
                    int on[4]={!hide_map,!no_obstacles,!no_weather,auto_acc};
                    for (int j=0;j<4;j++) pc_text(canvas,176,43+j*15,on[j] ? "SI" : "NO");
                    char track_no[]="00";
                    track_no[1]+=chosen_track+1;
                    pc_text(canvas,170,103,cd_off ? "NO" : chosen_track==CD_RANDOM ?
                            "AZAR" : chosen_track ? track_no : "DEF");
                    char volume[]="00";
                    volume[0]+=sfx_level/10;
                    volume[1]+=sfx_level%10;
                    pc_text(canvas,176,118,volume+(sfx_level<10));
                    pc_text(canvas,158,133,names[free_class]);
                }
                if (screen==TRACK_MENU && available(track)) {
                    pc_text(canvas,172,126,names[tier]);
                    if (maximum) page_text(canvas,162,136,"L       R");
                }
                classify((const uint8_t *)canvas,0,160,0,60);
                if (last<0) {
                    transfer(menu_palette,(void *)0x05000000,512);
                    REG16(0x04000020)=REG16(0x04000026)=256;
                    *(volatile int32_t *)0x04000028=0;
                }
                last=image;
            } else if (screen==CAR_MENU) {
                // PC menu_ticks at 36 Hz, 3600 units per turn, 48 views.
                // Central car 189.47 degrees/s, neighbours 105.88 degrees/s.
                int left=neighbour(car,-1),right=neighbour(car,1);
                unsigned before=phase[car]/1000,l=phase[left]/1000,r=phase[right]/1000;
                phase[car]=(phase[car]+423u*steps)%48000;
                phase[left]=(phase[left]+236u*steps)%48000;
                phase[right]=(phase[right]+236u*steps)%48000;
                if (before!=phase[car]/1000) {
                    turntable(canvas,car,phase[car]/1000);
                    classify((const uint8_t *)canvas,84,144,16,44);
                }
                if (l!=phase[left]/1000 || r!=phase[right]/1000) {
                    car_neighbours(canvas,car,phase[left]/1000,phase[right]/1000);
                    classify((const uint8_t *)canvas,100,124,7,16);
                    classify((const uint8_t *)canvas,100,124,44,53);
                }
            }
            menu_song(7);
            demo_frame(page);
            latched|=~REG16(0x04000130)&1023;
            demo_compose(page,(const uint8_t *)canvas);
            menu_song(7);
            state[14]=menu_cd.missed;
            state[15]=menu_cd.track;
            latched|=~REG16(0x04000130)&1023;
            while (REG16(0x04000006)<160) {}
            if (sliding) {
                latched|=slide.keys;
                slide.keys=0;
                if (finish) { slide_end(); sliding=0; }
            }
            if (slide_dir) {
                slide_begin(car,slide_dir,phase);
                menu_song(7);
                menu_refresh();
                slide_enable();
                sliding=1;
                slide_dir=0;
            }
            // Fade only on a change of screen. Selection and repeat stay live.
            int panel=credits ? -2 : screen;
            uint32_t stamp=cycles();
            if (displayed!=panel) { displayed=panel; reveal=stamp; }
            unsigned elapsed=stamp-reveal;
            unsigned shade=elapsed<10*DEMO_REFRESH ? 10-elapsed/DEMO_REFRESH : 0;
            REG16(0x04000050)=shade ? 0xc4 : 0;
            REG16(0x04000054)=shade;
            if (!shade) reveal=stamp-10*DEMO_REFRESH;
            REG16(0x04000000)= (sliding ? 0x1444:0x404) | (page<<4);
            page^=1;
        } else
#endif
        if (image!=last) {
            volatile uint8_t *base=(volatile uint8_t *)(0x06000000+page*0xa000);
            page_image(image&255,base);
            if (screen==LEAGUE_MENU && cleared>=3) apply_patch(base,league-1);
            angle=frame=0;
            if (screen==CAR_MENU) turntable(base,car,0);
            if (screen==PAUSE_MENU) page_text(base,148,3,PURSUIT ? "PERSECUCION" : hide_map ? "SEL MAPA NO" : "SEL MAPA SI");
#ifdef CD_AUDIO
            if (screen==PAUSE_MENU) {
                char cd[]="L CD 00 R";
                cd[6]+=chosen_track+1;
                page_text(base,70,3,cd_off ? "L NO R" : chosen_track==CD_RANDOM ?
                          "L AZAR R" : chosen_track ? cd : "L DEF R");
            }
#endif
            if (screen==PAUSE_MENU && season.league) {
                char count[]="REINT 0";
                count[6]+=restarts_left;
                page_text(base,4,3,count);
            }
            if (confirm) {
                for (int y=58;y<102;y++)
                    for (int x=40;x<200;x+=2)
                        *(volatile uint16_t *)(base+240*y+x)=0;
                page_text(base,choice==1 ? 84:64,64,choice==1 ? "REINICIAR":"SALIR AL MENU");
                page_text(base,64,85,"A SI      B NO");
            }
            if (screen==TRACK_MENU && cleared>=3) page_text(base,128,112,mirror ? "SEL ESPEJO SI" : "SEL ESPEJO NO");
            menu_refresh();
            if (last<0) {
                transfer(menu_palette,(void *)0x05000000,512);
                REG16(0x04000020)=REG16(0x04000026)=256;
                *(volatile int32_t *)0x04000028=0;
            }
            REG16(0x04000000)=0x404 | (page<<4);
            page^=1;
            last=image;
        } else {
            menu_refresh();
            if (screen==CAR_MENU && ++frame==4) {
                frame=0;
                angle=(angle+1)%48;
                turntable((volatile uint8_t *)(0x06000000+(page^1)*0xa000),car,angle);
            }
        }
        state[0]=screen;
        state[1]=choice;
        state[2]=track;
        state[3]=car;
        state[4]=mode;
        state[5]=angle;
        state[6]=cleared;
        state[7]=league;
        state[8]=checkpoint.league;
        state[9]=checkpoint.round;
        state[10]=checkpoint.points;
        state[11]=checkpoint.cpu;
        state[12]=image;
        state[13]=steps;
#ifdef CD_AUDIO
        state[16]=tier;
        state[17]=free_class;
#endif
        REG16(0x02007ffc)=0x600d;
        unsigned keys=~REG16(0x04000130)&1023;
#ifdef MENU_DEMO
        // Cada vuelta con la demo dura varios refrescos: una pulsación corta
        // entre dos lecturas también cuenta.
        keys|=latched;
        latched=0;
#endif
        update_cue();
        unsigned pressed=keys&~previous;
#ifdef CD_AUDIO
        if (screen!=MAIN_MENU || credits) history=0;
        else if (pressed && title_code(&history,pressed)) {
            if (cheats&KONAMI) maximum=3;
            hold=idle=0;
            previous=keys;
            play_cue(ACCEPT);
            continue;
        }
#endif
        if (!(keys&240) || ((keys^previous)&240)) hold=0;
        else if ((hold+=steps)>=22) {
            pressed|=keys&240;
            hold=15;
        }
        previous=keys;
#ifdef CD_AUDIO
        if (screen==MAIN_MENU && !keys) idle=(idle+steps>=4110) ? 600 : idle+steps;
        else idle=0;
        if (credits && keys) { hold=0; continue; }
        if (screen==TIMES_MENU && (cursor>=0 || (pressed&4))) {
            if (!pressed) continue;
            if (cursor<0) {
                __builtin_memcpy(draft,driver_name,4);
                cursor=0;
            } else if (pressed&2) cursor=-1;
            else if (pressed&9) {
                __builtin_memcpy(driver_name,draft,4);
                save_grid();
                cursor=-1;
            } else if (pressed&48) cursor=(cursor+(pressed&16 ? 1:2))%3;
            else if (pressed&192) {
                int c=draft[cursor];
                int n=(c>='A' ? c-'A' : c-'0'+26);
                n=(n+(pressed&64 ? 1:35))%36;
                draft[cursor]=n<26 ? 'A'+n : '0'+n-26;
            }
            last=-2;
            play_cue(pressed&2 ? CANCEL:FLIP);
            continue;
        }
        if (screen==OPTIONS_MENU && option==5 && (pressed&57)) {
            sfx_level=(sfx_level+(pressed&32 ? 10:1))%11;
            save_grid();
            last=-2;
            play_cue(ACCEPT);
            continue;
        }
        if (screen==OPTIONS_MENU && (pressed&4)) {
            cd_off^=1;
            save_grid();
            last=-2;
            play_cue(ACCEPT);
            continue;
        }
        if (screen==PAUSE_MENU && !confirm && (pressed&768)) {
            if ((keys&768)==768) cd_off^=1;
            else if (cd_off) cd_off=0;
            else chosen_track=(chosen_track+(pressed&512 ? 7:1))%8;
            save_grid();
            last=-2;
            play_cue(FLIP);
            continue;
        }
#endif
        if (pressed&2) play_cue(CANCEL);
        else if (pressed&9) {
            int locked=(screen==PAUSE_MENU && choice==1 && season.league && !restarts_left) ||
                       (screen==TRACK_MENU && !available(track)) ||
                       (screen==LEAGUE_MENU && league>cleared+1);
            play_cue(locked ? CANCEL : ACCEPT);
        } else if (pressed&240) play_cue(FLIP);
        if (confirm) {
            if (pressed&2) confirm=0;
            else if (pressed&1) {
                confirm=0;
                if (choice==1) {
                    if (season.league) spend_retry();
                    keep=1;
                    break;
                }
                screen=MAIN_MENU;
                choice=0;
            }
            continue;
        }
        if (screen==HELP_MENU) {
#ifdef CD_AUDIO
            if (parent!=PAUSE_MENU && (pressed&4)) {
                manual_box^=1;
                save_grid();
                play_cue(ACCEPT);
            }
#endif
            if (pressed&11) screen=parent;
            continue;
        }
        if (pressed&2) {
            if (screen==PAUSE_MENU) { resume=1; break; }
#ifdef CD_AUDIO
            if (screen==TRACK_MENU) screen=CAR_MENU;
            else if (screen==SPEED_MENU || screen==LEAGUE_MENU) screen=MODE_MENU;
            else
#endif
            if (screen==CAR_MENU) screen=source;
            else if (screen==TRACK_MENU) screen=mode ? SPEED_MENU : MAIN_MENU;
            else screen=MAIN_MENU;
            continue;
        }
        int delta=(pressed&(16|128)) ? 1 : (pressed&(32|64)) ? -1 : 0;
        int ok=pressed&9;
        if (screen==MAIN_MENU) {
            choice=(choice+delta+4)%4;
            if (!ok) continue;
            if (choice==3) { parent=screen; screen=HELP_MENU; }
#ifdef CD_AUDIO
            else if (choice==0) screen=MODE_MENU;
            else if (choice==1) screen=OPTIONS_MENU;
            else screen=TIMES_MENU;
        } else if (screen==TIMES_MENU) {
            if (pressed&48) board=(board+14+delta*2)%14;
            if (ok || (pressed&192)) board^=1;
        } else if (screen==OPTIONS_MENU) {
            if (pressed&192) option=(option+7+delta)%7;
            if (ok || (pressed&48)) {
                if (!option) hide_map^=1;
                if (option==1) no_obstacles^=1;
                if (option==2) no_weather^=1;
                if (option==3) auto_acc^=1;
                if (option==4) {
                    if (cd_off) cd_off=0;
                    else chosen_track=(chosen_track+(delta<0 ? 7 : 1))%8;
                }
                if (option==6) {
                    if (!maximum) { play_cue(CANCEL); continue; }
                    tier=free_class=(free_class+(delta<0 ? maximum:1))%(maximum+1);
                }
                save_grid();
                last=-2;
            }
        } else if (screen==MODE_MENU) {
            mode_choice=(mode_choice+delta+4)%4;
            if (!ok) continue;
            if (!mode_choice) { screen=LEAGUE_MENU; continue; }
            tier=free_class;
            track=itinerary[0];
            mode=mode_choice==1 ? 1 : mode_choice==2 ? 0 : 3;
            source=MODE_MENU;
            screen=mode==1 ? SPEED_MENU : CAR_MENU;
#else
            else if (choice==0 && STAGE_COUNT==7) screen=LEAGUE_MENU;
            else {
                track=STAGE_COUNT==7 ? itinerary[0] : 0;
                mode=choice==1 ? 1 : 0;
                screen=mode ? SPEED_MENU : TRACK_MENU;
            }
#endif
        } else if (screen==PAUSE_MENU) {
            if ((pressed&4) && !PURSUIT) {
                hide_map^=1;
                last=-2;
                play_cue(FLIP);
#ifdef SIX_CARS
                save_grid();
#endif
                continue;
            }
            choice=(choice+delta+4)%4;
            if (pressed&8) { resume=1; break; }
            if (!ok) continue;
            if (choice==2) { parent=screen; screen=HELP_MENU; }
            else if (choice==1 || choice==3) {
                if (choice==3 || !season.league || restarts_left) confirm=1;
            }
            else {
                resume=1;
                break;
            }
        } else if (screen==SPEED_MENU) {
#ifdef CD_AUDIO
            if (delta) tier=(tier+maximum+1+delta)%(maximum+1);
            mode=tier>=2 ? 2 : 1;
            if (ok) { source=SPEED_MENU; screen=CAR_MENU; }
#else
            if (delta) mode=3-mode;
            if (ok) screen=TRACK_MENU;
#endif
        } else if (screen==LEAGUE_MENU) {
            league=1+(league-1+delta+(cleared>=3 ? 4 : 3))%(cleared>=3 ? 4 : 3);
            if (!ok || league>cleared+1) continue;
            if (checkpoint.league==league && !(pressed&8)) {
                season=checkpoint;
                keep=1;
                break;
            }
            source=screen;
            screen=CAR_MENU;
        } else if (screen==TRACK_MENU) {
            if (delta && STAGE_COUNT==7) {
                int i=0;
                while (i<7 && itinerary[i]!=track) ++i;
                track=itinerary[(i+7+delta)%7];
            }
#ifdef CD_AUDIO
            if ((pressed&768) && maximum) {
                tier=(tier+((pressed&512) ? maximum:1))%(maximum+1);
                last=-2;
                play_cue(FLIP);
            }
            if ((pressed&4) && maximum==3) { tier=tier==3 ? 2 : 3; last=-2; play_cue(FLIP); }
            if (ok && available(track)) {
                if (mode==1 || mode==2) mode=tier>=2 ? 2 : 1;
                if (free_class!=tier) { free_class=tier; save_grid(); }
                mirror=tier==3;
                break;
            }
#else
            if ((pressed&4) && cleared>=3) { mirror^=1; last=-2; play_cue(FLIP); continue; }
            if (!available(track)) continue;
            if (pressed&8) break;
            if (ok) { source=screen; screen=CAR_MENU; }
#endif
        } else {
#ifdef MENU_DEMO
            if (demo && screen==CAR_MENU && delta) {
                slide_dir=delta;
            }
#endif
            car=(car+delta+11)%11;
            while (!car_open(car)) car=(car+(delta<0 ? 10 : 1))%11;
#ifdef CD_AUDIO
            if (ok && source!=LEAGUE_MENU) { screen=TRACK_MENU; continue; }
#endif
            if (ok) { cup=source==LEAGUE_MENU; break; }
        }
    }
    state[0]=0;
#ifdef MENU_DEMO
    if (demo) {
        REG16(0x04000050)=REG16(0x04000054)=0;
        if (sliding) slide_end();
        demo_end();
    }
#endif
#ifdef CD_AUDIO
    if (paused) silence();
    if (resume) {
        pause_song(1);
        prepare_volume();
    }
#endif
    if (!resume) {
        if (cup) season=(struct season){.league=league,.car=car};
        else if (!keep) season=(struct season){0};
        if (season.league) {
            if (screen==PAUSE_MENU) reset();
            else {
                begin_round();
#ifdef CD_AUDIO
                if (keep) restarts_left=saved_tries;
#endif
            }
        }
        else {
            circuit=track;
            selected=car;
            duel=mode;
#ifdef CD_AUDIO
            shuffle_grid=keep;
#endif
            reset();
        }
    }
    restore_palette=1;
    return page;
}

static ROM_FN int handle_menu(unsigned pressed,unsigned keys,unsigned *page) {
#ifdef CD_AUDIO
    if (duel && RESULTS_DUE() && (pressed&768) && !(keys&15) && (keys&768)!=768) {
        unsigned count=tv_driver ? 4:3;
        finish_cam=(finish_cam+(pressed&512 ? count-1:1))%count;
        return 0;
    }
    if (TV_ACTIVE && (pressed&11)) { finish_cam=0; return 0; }
    if (duel && RESULTS_DUE() && !PURSUIT && (pressed&11)) {
        close_field();
    }
#endif
    if (season.league && RESULTS_DUE()) {
#ifdef CD_AUDIO
        if (cup_table_active() && (result_page<2 || season.round==rounds(season.league))) {
            if (pressed&11) {
                if (pressed&2) result_page=result_page ? result_page-1 : 2;
                else result_page++;
                if (!cup_table_active()) ending_start=after_finish;
                showing_results=0;
                play_cue(FLIP);
            }
            return 0;
        }
        if (cup_retry()) {
            if ((pressed&192) && restarts_left) {
                retry_choice^=1;
                showing_results=0;
                play_cue(FLIP);
            }
            if (pressed&2) {
                retry_choice=1;
                showing_results=0;
                return 0;
            }
            if (!(pressed&9)) return 0;
            if (!retry_choice && restarts_left) {
                spend_retry();
                reset();
            } else {
                // A failed attempt never overwrites a different saved cup.
                if (checkpoint.league==season.league && season.round) {
                    checkpoint=(struct season){0};
                    first_grid(&saved_table);
                    saved_tries=3;
                    save_grid();
                }
                season=(struct season){0};
                *page=browse(*page,0);
            }
            return 1;
        }
#endif
        if (!(pressed&11)) return 0;
        if ((pressed&2) || season.round==rounds(season.league))
            *page=browse(*page,0);
        else begin_round();
        return 1;
    }
    if (((pressed&8) && !FINISHED) ||
        (RESULTS_DUE() && (pressed&1))) {
        *page=browse(*page,!FINISHED);
        return 1;
    }
    if (!season.league) {
#ifdef CD_AUDIO
        if (RESULTS_DUE() && duel && !PURSUIT && (pressed&2)) {
            result_page=(result_page+1)%3;
            showing_results=0;
            play_cue(FLIP);
            return 0;
        }
#endif
        // Start before the results page repeats the race without losing the time.
        if (pressed&8) {
#ifdef CD_AUDIO
            record_finish();
            shuffle_grid=1;
#endif
            reset();
            return 0;
        }
    }
    if ((keys&768)==768 && (pressed&768)) recover();
    return 0;
}
