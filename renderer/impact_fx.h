// SPDX-License-Identifier: GPL-3.0-only
// PC effects 5, 7 and 9. These are transient world geometry in the depth
// buckets. Neither the triangles nor their smoke advance the simulation clock.
#pragma once

enum { WRECK_LAYER=256, CRASH_ID=7 };
extern const struct vertex crash_parts[4][15][18];
extern const struct vertex wreck_parts[4][60][45];
extern const uint8_t spray_pixels[],spray_shade[7][37*256];
extern const struct spray_frame {
    uint32_t offset;
    int8_t x,y;
    uint8_t width,height;
} spray_frames[3][3][11];

static ROM_FN void blit_water(const struct spray_frame *f,int u,int v,int mirror) {
    int x=u+(mirror ? -f->x-f->width:f->x), y=v+f->y;
    int top=y<0 ? 0:y, end=y+f->height;
    if (end>rows) end=rows;
    if (top>=end || x>=cols || x+f->width<=0) return;
    struct strip s={
        .row=back+120*top,
        .left=x*4096,.right=(x+f->width)*4096,
        .extent=(cols<<8)|(end-top),
        .page=spray_pixels+f->offset,.blend=(uintptr_t)spray_shade[circuit],
        .u=(unsigned)(mirror ? x+f->width-1:-x)<<24,.v=(unsigned)(top-y)<<16,
        .ux=mirror ? 0xff000000:0x01000000,.vy=1<<16
    };
    draw_strip(&s);
}

static ROM_FN void water_faces(int u,int v,unsigned tick) {
    // fx_splash increments its frame accumulator before sampling LIGHT.TEX.
    unsigned frame=(((tick>>1)+1)*0x166)>>10;
    if (frame>=11) return;
    unsigned mip=distance*9>cols*66 ? 0 : distance*9>cols*51 ? 1:2;
    unsigned angle=((yaw+32)>>6)&3;
    blit_water(&spray_frames[mip][angle==3 ? 1:angle][frame],u,v,angle==3);
}

// Flat ink 0 on both windings, like fx_part. The tiny triangles do not
// need the textured span setup. Clip before converting to VRAM halfwords.
static ROM_FN void flake_face(struct projection *a,struct projection *b,struct projection *c) {
    struct projection *tmp;
    if (a->y>b->y) { tmp=a; a=b; b=tmp; }
    if (b->y>c->y) { tmp=b; b=c; c=tmp; }
    if (a->y>b->y) { tmp=a; a=b; b=tmp; }
    int span=c->y-a->y;
    if (!span) {
        speck(b->x,b->y,0);
        return;
    }
    if (span>64) return;
    int x=a->x*4096+2048;
    int step=((c->x-a->x)*inverse(span))>>8;
    for (int half=0;half<2;half++) {
        const struct projection *p=half ? b:a,*q=half ? c:b;
        if (p->y==q->y) continue;
        int u=p->x*4096+2048;
        int du=((q->x-p->x)*inverse(q->y-p->y))>>8;
        for (int y=p->y;y<q->y;y++,x+=step,u+=du) {
            if ((unsigned)y>=(unsigned)rows) continue;
            int lo=(x<u ? x:u)>>12, hi=(x<u ? u:x)>>12;
            if (lo<0) lo=0;
            if (hi>=cols) hi=cols-1;
            if (lo>hi) continue;
            volatile uint16_t *d=back+y*120+(lo>>1);
            if (lo&1) { *d&=255; ++d; ++lo; }
            for (;lo<hi;lo+=2) *d++=0;
            if (lo==hi) *d&=0xff00;
        }
    }
}

static ROM_FN void flying_parts(struct projection_inputs *cam,unsigned age,unsigned seed,int count) {
    unsigned t=age>>1;
    cam->vertices=count==18 ? crash_parts[seed&3][t]:wreck_parts[seed&3][t];
    struct projection v[3];
    for (int i=0;i<count;i+=3) {
        const struct vertex *p=cam->vertices+i;
        // Once the last corner is under the road the piece is occluded.
        if (p[0].y>5 && p[1].y>5 && p[2].y>5) continue;
        unsigned flags=15;
        for (int j=0;j<3;j++) flags&=project_vertex(i+j,v+j,cam);
        if (flags) continue;
        // Sample fire every few pieces. Older fragments leave a larger puff.
        unsigned phase=(i*5+seed)&15;
        if (phase<4 && t>=4) {
            int cel=1+(((t+phase*5)>>2)%6);
            stamp_fx(v[0].x,v[0].y-2,FIRE_PC+cel);
        }
        flake_face(v,v+1,v+2);
    }
}

static ROM_FN void impact_geometry(unsigned key,int u,int v) {
    unsigned id=(key>>8)-1,age=key&255;
    if (id==CRASH_ID) {
        if (age>=30) return;
        struct projection_inputs cam=proj;
        cam.x-=storm.part_x+((storm.part_dx*(int)(age>>1))>>8);
        cam.y-=level->y-storm.part_h;
        cam.z-=storm.part_z+((storm.part_dz*(int)(age>>1))>>8);
        flying_parts(&cam,age,storm.parts_until+storm.part_x+storm.part_z,18);
        return;
    }
    const struct impact *m=id<6 ? impacts+id:NULL;
    if (m && m->kind==131) { water_faces(u,v,age); return; }
    int x=m ? m->x:chase.x, z=m ? m->z:chase.z, h=m ? m->h:chase.h;
    struct projection_inputs cam=proj;
    cam.x-=x; cam.y-=level->y-h; cam.z-=z;
    // roll_debris emits a single fragment when the lightning hits.
    flying_parts(&cam,age,(unsigned)(x+z)+race.ticks+after_finish-age,m && m->kind==BOLT ? 3:45);
}
