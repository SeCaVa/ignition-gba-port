// Surface priority and height metric from IGN_WIN 0x412fc0.
// SPDX-License-Identifier: GPL-3.0-only
#include "ground.h"

static inline int offset(int dz, int slope) {
    return (int32_t)((uint32_t)dz * (uint32_t)slope) >> 16;
}

static __attribute__((noinline)) const struct span *lookup(const struct ground *map, int x, int y, int z) {
    if ((unsigned)x >= 101*512 || (unsigned)z >= 101*512) return 0;
    unsigned cell = (z >> 9)*101 + (x >> 9);
    const struct span *records = (const void *)((const uint8_t *)map + map->records_offset);
    const struct span *best=0;
    int distance = 0, off_track = 0;
    const uint16_t *bucket = map->indices + map->cells[cell];
    unsigned sub = ((z >> 7) & 3)*4 + ((x >> 7) & 3);
    for (unsigned i = bucket[sub]; i < bucket[sub+1]; ++i) {
        const struct span *s = &records[bucket[i]];
        int dz = z - s->z;
        if (s->dz >= 0 ? (dz < 0 || dz > s->dz) : (dz > 0 || dz < s->dz)) continue;
        int dx = x - s->x;
        if (dx < offset(dz,s->left) || dx > offset(dz,s->right)) continue;
        int outside = s->material >= 40 && s->material <= 79;
        int delta = s->height - y;
        int metric = delta < 0 ? -delta : (int32_t)((uint32_t)delta * delta);
        if (!best || outside < off_track || (outside == off_track && metric < distance)) {
            distance = metric;
            off_track = outside;
            best = s;
        }
    }
    return best;
}

int road_at(const struct ground *map, int x, int y, int z, int *height, int *segment) {
    const struct span *s=lookup(map,x,y,z);
    if (!s) return -1;
    if (height) *height=s->height;
    if (segment) *segment=s->segment;
    return s->material;
}

#ifdef CD_AUDIO
// Conservative fast rejection for an airborne car. A positive result
// still needs the ordinary height and surface priority test.
__attribute__((section(".romcode"),optimize("Os")))
int gap_wall_cell(const struct ground *map,int x,int z) {
    if ((unsigned)x>=101*512 || (unsigned)z>=101*512) return 0;
    const uint16_t *bucket=map->indices+map->cells[(z>>9)*101+(x>>9)];
    unsigned sub=((z>>7)&3)*4+((x>>7)&3);
    const struct span *records=(const void *)((const uint8_t *)map+map->records_offset);
    for (unsigned i=bucket[sub];i<bucket[sub+1];i++) {
        int mat=records[bucket[i]].material;
        if (mat==80 || mat==90 || mat==91) return 1;
    }
    return 0;
}

__attribute__((optimize("Os"))) int road_probe(const struct ground *map, int x, int y, int z, int *height8, struct patch *cache) {
    const struct span *s=cache->face;
    const struct plane *p=cache->plane;
    unsigned cell=((unsigned)x>>9)|(((unsigned)z>>9)<<16);
    if (p && cell==cache->cell) {
        int dz=z-s->z, dx=x-s->x;
        if ((s->dz>0 ? dz>0 && dz<s->dz : dz<0 && dz>s->dz) &&
            dx>=offset(dz,s->left)+2 && dx<=offset(dz,s->right)-2) goto sample;
    }
    s=lookup(map,x,y,z);
    // Keep the hit for timing even on overlapping surfaces. Only an
    // exclusive plane allows a subsequent lookup to be skipped.
    cache->face=s;
    if (!s) { cache->plane=0; return -1; }
    const struct span *base=(const void *)((const uint8_t *)map+map->records_offset);
    unsigned index=s-base;
    if (index>=map->cells[101*101]) {
        cache->plane=0;
        *height8=s->height*256;
        return s->material;
    }
    p=(const struct plane *)base-1-index;
    cache->plane=p->exclusive ? p:0;
    cache->cell=cell;
sample:
    *height8=p->origin*256+((p->gx*(x-s->x)+p->gz*(z-s->z)+8)>>4);
    return s->material;
}
#endif

int ground_at(const struct ground *map, int x, int y, int z, int *height) {
    return road_at(map,x,y,z,height,0);
}

int material_at(const struct ground *map, int x, int y, int z) {
    return ground_at(map,x,y,z,0);
}

// Ordinary road contact only. Special materials and missing contacts
// require the race logic to resolve the event before integrating.
int road_contact(const struct ground *map, const struct wheel wheels[4],
                 const fixed grip_table[30], fixed traction, fixed grip_scale,
                 struct controls *input) {
    fixed total = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const struct wheel *w = &wheels[i];
        int material = material_at(map,w->x,w->y,w->z);
        if ((unsigned)material >= 30) return 0;
        total += grip_table[material];
    }
    fixed mean = total / 4;
    input->surface = mean;
    fixed factor = ((int64_t)mean * traction) >> 20;
    input->traction_accel = ((int64_t)factor * Q20(9.81)) >> 20;
    input->grip_accel = ((int64_t)input->traction_accel * grip_scale) >> 20;
    return 1;
}
