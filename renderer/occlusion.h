#pragma once
// Clip rival OBJ texels to the same scanlines as the track. Only cut out
// texels above the rival's deck, and sample the key on perforated faces.
extern const int16_t roof[];
extern const unsigned roof_offsets[];
static FAST const int16_t *face_top;
static FAST int cover_limit,cover_top,cover_bottom;
static int cover_left,cover_right,cover_highest;
static struct rival_mask {
    int id,limit,step,vstep;
    int16_t x[32],y[32];
    int16_t left,right,top,bottom,u0,u1,v0,v1;
    uint8_t first[96];
} masks[5];
static int mask_count;
static ROM_FN int vertex_height(unsigned index) {
    return index>=12288 ? actor_y[index-12288] : level->vertices[index].y;
}
static inline int mask_coord(int origin,int step,int j,int scale) {
    return ((origin+(((2*j-31)*step+256)>>9))*scale)>>8;
}

static ROM_FN __attribute__((optimize("O3"))) void expand_mask(struct rival_mask *m) {
    const struct opponent *o=cars_on_track+m->id;
    for (int j=m->u0;j<m->u1;j++)
        m->x[j]=mask_coord(o->screen_x,m->step,j,modes[reduced].pa);
    for (int j=m->v0;j<m->v1;j++)
        m->y[j]=mask_coord(o->screen_y,m->vstep,j,modes[reduced].pd);
    // At most 128 LCD pixels (86 BG columns) fit the affine OBJ. Map each covered
    // background column directly to its first contributing texel.
    int u=m->u0;
    for (int x=m->left;x<=m->right;x++) {
        while (m->x[u]<x) ++u;
        m->first[x-m->left]=u;
    }
    m->step=0;
}

// Draw a stippled silhouette behind the player's OBJ. Use exactly the
// texels left by foreground clipping, without reserving any solo HUD tiles.
static ROM_FN void draw_ghost(void) {
    struct rival_mask *m=masks;
    if (m->step) expand_mask(m);
    const uint8_t *image=covered_cars&1 ? masked_pixels[0] : field_image[0];
    int v=m->v0;
    for (int y=m->top<0 ? 0:m->top;y<=m->bottom && y<rows;y++) {
        while (v<m->v1 && m->y[v]<y) ++v;
        if (v==m->v1) break;
        int x=m->left<0 ? 0:m->left;
        for (x+=(x^y)&1;x<=m->right && x<cols;x+=2) {
            unsigned u=m->first[x-m->left];
            unsigned b=image[(v>>3)*128+(u>>3)*32+(v&7)*4+((u&7)>>1)];
            unsigned color=(b>>((u&1)*4))&15;
            if (!color) continue;
            volatile uint16_t *d=back+y*120+(x>>1);
            unsigned shift=(x&1)*8;
            *d=(*d&~(255u<<shift))|(251u<<shift);
        }
    }
}

static ROM_FN void begin_masks(void) {
    mask_count=0;
    wide_driver=-1;
    covered_cars=0;
    face_top=NULL;
    if ((!duel && !ghost_match) || !FIELD_LIVE) return;
    cover_limit=-32768;
    cover_highest=32767;
    cover_left=cols;
    cover_right=0;
    cover_top=rows;
    cover_bottom=0;
    for (int i=0;i<(duel ? 5 : 1);i++) {
        const struct opponent *o=cars_on_track+i;
        // A smaller inverse scale is closer. Give it the lower OAM
        // index without moving any per-driver graphics or palette banks.
        int slot=0;
        for (int j=0;j<5;j++) {
            int scale=cars_on_track[j].scale;
            slot+=scale<o->scale || (scale==o->scale && j<i);
        }
        draw_slot[i]=slot;
        if (!o->scale || o->screen_x<=-32 || o->screen_x>=272 ||
                o->screen_y<=-32 || o->screen_y>=192) continue;
        prepare_opponent(i);
        struct rival_mask *m=masks+mask_count++;
        m->id=i;
        m->limit=level->y-45-(duel ? rival_altitude[i]:o->h+o->lift*3);
        if (m->limit>cover_limit) cover_limit=m->limit;
        if (m->limit<cover_highest) cover_highest=m->limit;
        int step=65536/matrix_x[i];
        int vstep=65536/matrix_y[i];
        const struct car_view *view=decoded[i];
        m->u0=16-view->min_x/8; m->u1=32-m->u0;
        m->v0=16-view->min_y/8; m->v1=32-m->v0;
        m->step=step; m->vstep=vstep;
        // The projection is monotonic. Only the endpoints are needed
        // until a foreground span actually overlaps the car.
        m->left=mask_coord(o->screen_x,step,m->u0,modes[reduced].pa);
        m->right=mask_coord(o->screen_x,step,m->u1-1,modes[reduced].pa);
        m->top=mask_coord(o->screen_y,vstep,m->v0,modes[reduced].pd);
        m->bottom=mask_coord(o->screen_y,vstep,m->v1-1,modes[reduced].pd);
        if (m->top<cover_top) cover_top=m->top;
        if (m->bottom>cover_bottom) cover_bottom=m->bottom;
        if (m->left<cover_left) cover_left=m->left;
        if (m->right>cover_right) cover_right=m->right;
    }
    if (mask_count) face_top=roof+roof_offsets[circuit];
}

// A face as draw_faces leaves it: the record, its projected corners (bit
// 15 can hold a seam mark) and the reciprocal determinant of that order.
struct posed {
    struct triangle face;
    struct { int x:14; unsigned seam:2; int y:16; } at[3];
    int reciprocal,shift;
};
_Static_assert(sizeof(struct posed)==40,"Raster ABI");
// The byte offset of the top corner starts at 4, after a return address.
__attribute__((used)) ROM_FN int setup_cover(struct strip *s,const struct posed *p,int offset) {
    int lo=p->at[0].x,hi=lo,top=p->at[0].y,bottom=top;
    for (int j=1;j<3;j++) {
        int x=p->at[j].x,y=p->at[j].y;
        if (x<lo) lo=x;
        if (x>hi) hi=x;
        if (y<top) top=y;
        if (y>bottom) bottom=y;
    }
    if (hi<cover_left || lo>cover_right) return 0;
    unsigned candidates=0;
    for (int i=0;i<mask_count;i++) {
        const struct rival_mask *m=masks+i;
        if (top<=m->bottom && bottom>m->top && lo<=m->right && hi>=m->left)
            candidates|=1u<<i;
    }
    if (!candidates) return 0;
    // Keep the winding of the record, starting from the top corner.
    int i=(offset-4)/6,j=i==2 ? 0:i+1,k=j==2 ? 0:j+1;
    int a=vertex_height(p->face.p[i].index&32767),
        b=vertex_height(p->face.p[j].index&32767),
        c=vertex_height(p->face.p[k].index&32767);
    if (a>=cover_limit && b>=cover_limit && c>=cover_limit) return 0;
    if ((a<cover_highest && b<cover_highest && c<cover_highest) || (a==b && b==c)) {
        s->hx=s->hy=0;
        s->h0=a*64;
        return candidates;
    }
    int x=p->at[i].x,y=p->at[i].y;
    int x1=p->at[j].x-x,x2=p->at[k].x-x;
    int y1=p->at[j].y-y,y2=p->at[k].y-y;
    // Reuse the rasterizer's reciprocal determinant for both Q6 slopes.
    s->hx=((int64_t)p->reciprocal*((b-a)*y2-(c-a)*y1))>>(14+p->shift);
    s->hy=((int64_t)p->reciprocal*((c-a)*x1-(b-a)*x2))>>(14+p->shift);
    s->h0=a*64u-(unsigned)s->hx*x-(unsigned)s->hy*y;
    return candidates;
}

ROM_FN void cover_rivals(const struct strip *s,int first,int end) {
    int last=end-1-first;
    int l0=s->left>>12,l1=(s->left+last*s->left_step)>>12;
    int r0=s->right>>12,r1=(s->right+last*s->right_step)>>12;
    unsigned candidates=s->clips;
    for (int i=0;candidates;i++,candidates>>=1) {
        if (!(candidates&1)) continue;
        struct rival_mask *m=masks+i;
        if (first>m->bottom || end<=m->top || (l0>m->right && l1>m->right) ||
                (r0<=m->left && r1<=m->left)) continue;
        if (!s->hx && !s->hy && s->h0>=m->limit*64) continue;
        if (m->step) expand_mask(m);
        unsigned bit=1u<<m->id;
        uint8_t *image=masked_pixels[m->id];
        for (int v=m->v0;v<m->v1;v++) {
            int y=m->y[v],off=y-first;
            if (off<0) continue;
            if (y>=end) break;
            int lo=(s->left+off*s->left_step)>>12, hi=(s->right+off*s->right_step)>>12;
            if (lo<0) lo=0;
            if (hi>cols) hi=cols;
            if (hi<=m->left || lo>m->right || lo>=hi) continue;
            int first_u=lo<=m->left ? m->u0 : m->first[lo-m->left];
            int last_u=hi>m->right ? m->u1 : m->first[hi-m->left];
            if (first_u>=last_u) continue;
            int h=s->h0+(unsigned)s->hy*y-m->limit*64;
            if (!s->hx && h>=0) continue;
            if (!(covered_cars&bit)) {
                transfer(field_image[m->id],image,512);
                covered_cars|=bit;
            }
            uint32_t *dst=(uint32_t *)image+(v>>3)*32+(v&7);
            if (!s->blend && !s->hx) {
                unsigned clear=~0u<<((first_u&7)*4);
                int tile=(first_u>>3)*8;
                for (;tile+8<last_u;tile+=8) {
                    dst[tile]&=~clear;
                    clear=~0u;
                }
                dst[tile]&=~(clear & (~0u>>((-last_u&7)*4)));
                continue;
            }
            // Flat keyed spans (fences and bridge cut-outs). Hoist the
            // scanline terms and erase eight 4bpp texels per EWRAM write.
            if (!s->hx && s->blend) {
                unsigned u0=s->u+s->uy*off,v0=s->v+s->vy*off;
                unsigned du=s->ux,dv=s->vx;
                const uint8_t *page=s->page;
                int u=first_u;
                do {
                    int tile=u&~7,limit=tile+8;
                    if (limit>last_u) limit=last_u;
                    unsigned bits=0;
                    do {
                        int x=m->x[u];
                        unsigned index=(((v0+dv*x)>>8)&0xff00)|((u0+du*x)>>24);
                        if (page[index]) bits|=15u<<((u&7)*4);
                    } while (++u<limit);
                    dst[tile]&=~bits;
                } while (u<last_u);
                continue;
            }
            for (int u=first_u;u<last_u;u++) {
                int x=m->x[u];
                if ((int)(h+(unsigned)s->hx*x)>=0) continue;
                if (s->blend) {
                    unsigned tx=s->u+s->ux*x+s->uy*off,ty=s->v+s->vx*x+s->vy*off;
                    if (!s->page[((ty>>8)&0xff00)|(tx>>24)]) continue;
                }
                image[(v>>3)*128+(u>>3)*32+(v&7)*4+((u&7)>>1)]&=u&1 ? 15 : 240;
            }
        }
    }
}
