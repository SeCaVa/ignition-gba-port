#pragma once
// Menús sobre una demo en movimiento, como el PC. Allí el fondo de los menús
// es una animación de Canadá (TEST.PFM) y la paleta del menú (Menu.col) es la
// de Canadá. Aquí se corre una carrera de Canadá con seis coches y el piloto
// automático, sin panel, a 120x80. Cada fotograma se amplía al doble y se
// compone con la página del menú: el índice CLEAR deja ver la demo, DIM la
// oscurece con menu_dim y el resto tapa. Los coches son objetos en la carrera;
// en el menú se dibujan por software entre la demo y la página.
#if defined(CD_AUDIO) && defined(SIX_CARS)
#define MENU_DEMO 1
#include "menu_audio.h"
extern const uint8_t menu_keys[4], menu_dim[256];
extern const uint16_t menu_palette[256];

enum { DEMO_CIRCUIT = 2, DEMO_TICK = 233017, DEMO_REFRESH = 280896 };

// La demo y el menú comparten circuit, selected, duel, mirror y season.
// Mientras corre la demo se cambian por los suyos y luego se devuelven.
struct demo_world { unsigned circuit; int selected, duel, mirror; struct season season; };
static struct demo_world demo_world;
static uint32_t demo_last;
static int32_t demo_debt;
static uint8_t obj_remap[256];

static ROM_FN void demo_swap(void) {
    struct demo_world now={circuit,selected,duel,mirror,season};
    circuit=demo_world.circuit;
    selected=demo_world.selected;
    duel=demo_world.duel;
    mirror=demo_world.mirror;
    season=demo_world.season;
    demo_world=now;
}

static ROM_FN void demo_tick(void) {
    if (title_ticks) --title_ticks;
    move(pilot(0));
    if (!(race.ticks&1) && loose_count) props_tick();
}

// Nueva vuelta de la demo con el siguiente coche abierto. Sin cuenta atrás
// (ni sus pitidos): la salida es inmediata para que el fondo ya se mueva.
static ROM_FN void demo_restart(void) {
    do demo_world.selected=(demo_world.selected+1)%11; while (!car_open(demo_world.selected));
    demo_swap();
    reset();
    countdown=0;
    race.running=1;
    demo_swap();
    force_hud=1;
}

// Color de cada entrada de la paleta de objetos en la paleta del menú.
static DECISION_FN void demo_remap(void) {
    volatile const uint16_t *obj=(volatile const uint16_t *)0x05000200;
    // Listas por verde: solo se miran los tonos que aún pueden mejorar.
    uint8_t head[32]={0}, next[256];
    for (int j=255;j>0;j--) {
        int g=menu_palette[j]>>5&31;
        next[j]=head[g];
        head[g]=j;
    }
    for (int i=0;i<256;i++) {
        unsigned c=obj[i];
        if (c==menu_palette[i]) { obj_remap[i]=i; continue; }
        int cr=c&31, cg=c>>5&31, cb=c>>10&31, best=1<<30, found=0;
        for (int d=0;d<32 && d*d<=best;d++)
            for (int side=-d;side<=d;side+=d ? 2*d : 1) {
                if ((unsigned)(cg+side)>=32) continue;
                for (int j=head[cg+side];j;j=next[j]) {
                    int p=menu_palette[j], r=cr-(p&31), b=cb-(p>>10&31), e=d*d+r*r+b*b;
                    if (e<best || (e==best && j<found)) { best=e; found=j; }
                }
            }
        obj_remap[i]=found;
    }
}

static ROM_FN void demo_frame(unsigned page);
static ROM_FN void core_load(int on);

static ROM_FN void demo_begin(unsigned page) {
    demo_world=(struct demo_world){DEMO_CIRCUIT,demo_world.selected,1,0,{0}};
    menu_demo_on=1;
    sprite_index=-1;
    __builtin_memset(cached_view,0,sizeof(cached_view));
    core_load(1);
    demo_restart();
    demo_last=cycles();
    demo_debt=0;
    // El primer fotograma carga las paletas de los coches.
    demo_frame(page);
    demo_remap();
    menu_cd.track=menu_cd.missed=0;
    menu_song(7);
    transfer(menu_palette,(void *)0x05000000,512);
}

static ROM_FN void demo_end(void) {
    silence();
    core_load(0);
    menu_demo_on=0;
    sprite_index=-1;
    __builtin_memset(cached_view,0,sizeof(cached_view));
    force_hud=1;
    for (int i=0;i<128;i++) REG16(0x07000000+i*8)=512;
}

// Fotograma de la demo en las filas 0-79 de la página, a 120x80.
static ROM_FN void demo_frame(unsigned page) {
    demo_swap();
    uint32_t now=cycles();
    demo_debt+=now-demo_last;
    demo_last=now;
    int ticks=0;
    while (demo_debt>=DEMO_TICK && ticks<8) {
        demo_tick();
        demo_debt-=DEMO_TICK;
        ++ticks;
    }
    if (demo_debt>=DEMO_TICK) demo_debt=0;
    int again=race.completed>=1 || !race.running;
    follow(0,ticks);
    reduced=HALF;
    cols=modes[HALF].cols;
    rows=modes[HALF].rows;
    lookup_scale=scales[HALF];
    unsigned cell=((camera_z>>9)+64)*128+(camera_x>>9)+64;
    back=(volatile uint16_t *)(0x06000000+page*0xa000);
    static const uint32_t clear=0x01010101;
    volatile uint32_t *dma=(volatile uint32_t *)0x040000d4;
    dma[0]=(uint32_t)&clear;
    for (int y=0;y<rows;y++) {
        dma[1]=(uint32_t)(back+y*120);
        dma[2]=0x85000000 | (cols>>2);
        __asm__ volatile ("nop; nop" ::: "memory");
    }
    render(cell);
    instruments();
    overlay();
    demo_swap();
    if (again) demo_restart();
}

// Objetos afines de la OAM (los coches y la sombra), como los dibuja la GBA.
struct soft_obj {
    int x,y,w,h,bw,bh,pa,pd,inv,flags;
    const uint8_t *tiles, *table;
};
enum { SOFT_8BPP=1, SOFT_SHADE=2 };

static ROM_FN int collect_objects(struct soft_obj *list) {
    static const uint8_t dims[3][4][2]={
        {{8,8},{16,16},{32,32},{64,64}},
        {{16,8},{32,8},{32,16},{64,32}},
        {{8,16},{8,32},{16,32},{32,64}}};
    volatile const uint16_t *oam=(volatile const uint16_t *)oam_base;
    int n=0;
    // De atrás adelante: el objeto de número más bajo queda encima.
    for (int i=127;i>=0 && n<12;i--) {
        unsigned a0=oam[4*i], a1=oam[4*i+1], a2=oam[4*i+2];
        if (!(a0&0x100) || ((a0>>10)&3)>=2 || (a0>>14)==3) continue;
        struct soft_obj *o=list+n;
        o->w=dims[a0>>14][a1>>14][0];
        o->h=dims[a0>>14][a1>>14][1];
        int twice=(a0>>9)&1;
        o->bw=o->w<<twice;
        o->bh=o->h<<twice;
        o->y=a0&255;
        if (o->y+o->bh>256) o->y-=256;
        o->x=a1&511;
        if (o->x>=240) o->x-=512;
        if (o->y>=160 || o->y+o->bh<=0 || o->x+o->bw<=0) continue;
        int m=(a1>>9)&31;
        // Los coches del port solo se escalan: sin giro ni volteo.
        if (oam[16*m+7] || oam[16*m+11]) continue;
        o->pa=(int16_t)oam[16*m+3];
        o->pd=(int16_t)oam[16*m+15];
        if (o->pa<=0) continue;
        o->inv=(65536+o->pa-1)/o->pa;
        o->flags=(a0&0x2000 ? SOFT_8BPP : 0) | (((a0>>10)&3)==1 ? SOFT_SHADE : 0);
        o->table=o->flags&SOFT_SHADE ? menu_dim : obj_remap+(a0&0x2000 ? 0 : (a2>>12)*16);
        o->tiles=(const uint8_t *)(obj_base+((a2&1023)-512)*32);
        ++n;
    }
    return n;
}

// Clase de cada palabra (4 píxeles) de la página: 0 todo CLEAR, 1 todo DIM,
// 2 todo opaco, 3 mezcla. Se calcula al cambiar de página o de garaje.
enum { CLASS_OFFSET=45120 };
#define demo_class ((uint8_t *)unpack_buffer+CLASS_OFFSET)
static DECISION_FN void classify(const uint8_t *canvas,int y0,int y1,int w0,int w1) {
    // Cuatro píxeles a la vez: (v-ones)&~v&high marca los bytes a cero.
    const uint32_t ones=0x01010101, high=0x80808080;
    const uint32_t clear=menu_keys[0]*ones, dim=menu_keys[1]*ones;
    for (int y=y0;y<y1;y++) {
        const uint32_t *p=(const uint32_t *)(canvas+y*240)+w0;
        uint8_t *row=demo_class+y*15;
        for (int i=w0;i<w1;i++) {
            uint32_t a=*p++, b=a^dim;
            a^=clear;
            unsigned k=!a ? 0 : !b ? 1 : (((a-ones)&~a)|((b-ones)&~b))&high ? 3 : 2;
            int s=2*(i&3);
            row[i>>2]=(row[i>>2]&~(3<<s))|(k<<s);
        }
    }
}

// La composición recorre 38 400 píxeles en cada fotograma: desde la ROM
// tardaba más de tres refrescos. En los menús no suena la música del CD, así
// que mientras dura la demo este código ARM se copia encima de mix_samples
// en la IWRAM (y al salir se vuelve a copiar mix_samples desde la ROM).
// No puede llamar a nada: ni divisiones ni memcpy, todo relativo al PC.
enum { CORE_BYTES=1792 };
struct compose_args {
    uint32_t *base;
    const uint8_t *canvas, *cls, *dim;
    const struct soft_obj *list;
    int n;
    unsigned key_clear, key_dim;
};
#define CORE_FN __attribute__((section(".romcode.core"),noinline,target("arm"),\
    optimize("O2","no-tree-loop-distribute-patterns")))

static CORE_FN void compose_core(const struct compose_args *a) {
    uint32_t src[30], line[60];
    uint32_t *base=a->base;
    const uint8_t *dim=a->dim;
    const unsigned key_clear=a->key_clear, key_dim=a->key_dim;
    volatile uint32_t *dma=(volatile uint32_t *)0x040000d4;
    for (int y=79;y>=0;y--) {
        for (int i=0;i<30;i++) src[i]=base[y*60+i];
        for (int half=1;half>=0;half--) {
            int r=2*y+half;
            const uint8_t *m=a->cls+r*15;
            const uint32_t *c=(const uint32_t *)(a->canvas+r*240);
            const uint16_t *s=(const uint16_t *)src;
            int mixed=0;
            // Página opaca, demo clara u oscurecida.
            for (int b=0;b<15;b++,s+=4) {
                unsigned k=m[b];
                uint32_t *l=line+4*b;
                const uint32_t *cb=c+4*b;
                if (k==0xaa) {
                    l[0]=cb[0]; l[1]=cb[1]; l[2]=cb[2]; l[3]=cb[3];
                } else if (k==0x55) {
                    for (int q=0;q<4;q++) {
                        unsigned h=s[q];
                        l[q]=(dim[h&255]|dim[h>>8]<<16)*0x101;
                    }
                } else {
                    for (int q=0;q<4;q++) {
                        unsigned h=s[q];
                        l[q]=((h&255)|(h>>8)<<16)*0x101;
                    }
                    if (k) {
                        mixed=1;
                        for (int q=0;q<4;q++)
                            if (((k>>(2*q))&3)==1) {
                                uint32_t w=l[q];
                                l[q]=dim[w&255] | dim[w>>8&255]<<8 | dim[w>>16&255]<<16 | (uint32_t)dim[w>>24]<<24;
                            }
                    }
                }
            }
            // Coches: solo donde la página no tapa; bajo DIM, oscurecidos.
            uint8_t *px=(uint8_t *)line;
            for (int k=0;k<a->n;k++) {
                const struct soft_obj *o=a->list+k;
                if (r<o->y || r>=o->y+o->bh) continue;
                int dy=r-o->y-(o->bh>>1);
                int v=o->pd*dy+(o->h<<7);
                if ((unsigned)v>=(unsigned)(o->h<<8)) continue;
                int pa=o->pa, x0=o->x<0 ? 0 : o->x, x1=o->x+o->bw>240 ? 240 : o->x+o->bw;
                int u=pa*(x0-o->x-(o->bw>>1))+(o->w<<7), limit=o->w<<8;
                if (u<0) {
                    int skip=(int)(((unsigned)-u*(unsigned)o->inv)>>16);
                    while (u+skip*pa<0) skip++;
                    x0+=skip;
                    u+=skip*pa;
                }
                if (u>=limit) continue;
                int count=(int)(((unsigned)(limit-u)*(unsigned)o->inv)>>16);
                while (u+count*pa<limit) count++;
                while (count>0 && u+(count-1)*pa>=limit) count--;
                if (x1>x0+count) x1=x0+count;
                int ty=v>>8, row_tiles=o->w>>3;
                const uint8_t *table=o->table;
                if (o->flags&SOFT_8BPP) {
                    const uint8_t *row=o->tiles+(ty>>3)*row_tiles*64+(ty&7)*8;
                    for (int x=x0;x<x1;x++,u+=pa) {
                        unsigned kk=(m[x>>4]>>((x>>1)&6))&3;
                        if (kk==2) continue;
                        int tx=u>>8;
                        unsigned col=row[(tx>>3)*64+(tx&7)];
                        if (!col) continue;
                        col=table[col];
                        px[x]=kk==1 ? dim[col] : col;
                    }
                } else {
                    const uint8_t *row=o->tiles+(ty>>3)*row_tiles*32+(ty&7)*4;
                    int shade=o->flags&SOFT_SHADE;
                    for (int x=x0;x<x1;x++,u+=pa) {
                        unsigned kk=(m[x>>4]>>((x>>1)&6))&3;
                        if (kk==2) continue;
                        int tx=u>>8;
                        unsigned col=row[(tx>>3)*32+((tx&7)>>1)];
                        col=tx&1 ? col>>4 : col&15;
                        if (!col) continue;
                        col=shade ? dim[px[x]] : table[col];
                        px[x]=kk==1 && !shade ? dim[col] : col;
                    }
                }
            }
            // Palabras con CLEAR, DIM y opaco mezclados.
            if (mixed)
                for (int b=0;b<15;b++) {
                    unsigned k=m[b];
                    if (k==0 || k==0x55 || k==0xaa) continue;
                    for (int q=0;q<4;q++,k>>=2) {
                        int i=4*b+q;
                        if ((k&3)==2) line[i]=c[i];
                        else if ((k&3)==3) {
                            uint32_t v=c[i], l=line[i], w=0;
                            for (int z=0;z<32;z+=8) {
                                unsigned e=v>>z&255, d=l>>z&255;
                                w|=(e==key_clear ? d : e==key_dim ? dim[d] : e)<<z;
                            }
                            line[i]=w;
                        }
                    }
                }
            // La DMA lee line: que el compilador no dé esas escrituras por inútiles.
            __asm__ volatile ("" ::: "memory");
            dma[0]=(uint32_t)line;
            dma[1]=(uint32_t)(base+r*60);
            dma[2]=0x84000000 | 60;
            __asm__ volatile ("" ::: "memory");
        }
    }
}

extern const char _code[], _fast[];
static ROM_FN void core_load(int on) {
    void *slot=(void *)mix_samples;
    const void *from=on ? (const void *)compose_core : (const void *)(_code+((const char *)slot-_fast));
    transfer(from,slot,CORE_BYTES);
}

// Amplía la demo de las filas 0-79 a toda la página y pone encima los coches
// y el menú. Se recorre de abajo arriba para no pisar filas aún por leer.
static ROM_FN void demo_compose(unsigned page,const uint8_t *canvas) {
    struct soft_obj list[12];
    struct compose_args a={(uint32_t *)(0x06000000+page*0xa000),canvas,demo_class,menu_dim,
                           list,collect_objects(list),menu_keys[0],menu_keys[1]};
    // core_load copied the ARM compositor to this address. Keep the
    // entry indirect, since the mixer has a different calling convention.
    uintptr_t entry=(uintptr_t)mix_samples;
    __asm__ volatile ("" : "+r"(entry) :: "memory");
    ((void (*)(const struct compose_args *))entry)(&a);
}
#endif
