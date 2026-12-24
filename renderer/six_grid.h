// SPDX-License-Identifier: GPL-3.0-only
// Six-driver prototype, separate from the live two-driver SRAM format.
// PC references: race/cars.c, misc.c, phys.c, results.c and frontend.c.
#pragma once
#include <stdint.h>
#include "place_points.h"  // generated from the installed game

enum { DRIVERS=6 };
struct standings {
    uint8_t rounds;
    uint8_t points[DRIVERS];  // indexed by permanent driver ID
    uint8_t slot[DRIVERS];    // zero at the front, five at the rear
};

static ROM_FN void first_grid(struct standings *table) {
    *table=(struct standings){0};
    for (int i=0;i<DRIVERS;i++) table->slot[i]=i;
}

// Strict comparison preserves driver order on equal totals or equal times.
static ROM_FN void championship_order(const struct standings *table,uint8_t order[DRIVERS]) {
    for (int i=0;i<DRIVERS;i++) {
        int j=i;
        while (j && table->points[order[j-1]]<table->points[i]) {
            order[j]=order[j-1];
            j--;
        }
        order[j]=i;
    }
}

// Input is an ordered list of IDs, never a partial live ranking.
// Validate first, including the round token, so retries cannot award twice.
static ROM_FN int award_round(struct standings *table,unsigned round_index,
                       const uint8_t finish[DRIVERS]) {
    if (round_index!=table->rounds || round_index>=7) return 0;
    unsigned seen=0;
    for (int i=0;i<DRIVERS;i++) {
        int id=finish[i];
        if (id>=DRIVERS || (seen&(1u<<id))) return 0;
        seen|=1u<<id;
    }
    for (int i=0;i<DRIVERS;i++) {
        int id=finish[i];
        table->points[id]+=place_points[i];
        table->slot[id]=DRIVERS-1-i;
    }
    ++table->rounds;
    return 1;
}

static ROM_FN int finish_order(const uint32_t times[DRIVERS],uint8_t order[DRIVERS]) {
    for (int i=0;i<DRIVERS;i++) {
        if (!times[i]) return 0;
        int j=i;
        while (j && times[order[j-1]]>times[i]) {
            order[j]=order[j-1];
            j--;
        }
        order[j]=i;
    }
    return 1;
}

// Q20 forward components. Round once after rotating both offsets.
static ROM_FN void grid_position(int slot,int c,int s,int *x,int *z) {
    int back=-200-180*(slot/2), side=slot&1 ? -60 : 60;
    *x=(back*c-side*s+(1<<19))>>20;
    *z=(back*s+side*c+(1<<19))>>20;
}
