#pragma once
#include <stdint.h>

struct span {
    int32_t left, right;
    uint16_t x, z;
    int16_t dz, height, material;
    uint16_t segment;
};
_Static_assert(sizeof(struct span) == 20, "Surface pack layout");

struct ground {
    uint32_t records_offset;
    uint32_t cells[101*101+1];
    uint16_t indices[];
};

int road_at(const struct ground *map, int x, int y, int z, int *height, int *segment);
int ground_at(const struct ground *map, int x, int y, int z, int *height);
int material_at(const struct ground *map, int x, int y, int z);

#include "fixed.h"
struct wheel {
    int x, y, z;
#ifdef CD_AUDIO
    // Residue relative to the integer material probe, in units of 1/256.
    int8_t fx, fz;
#endif
};

#ifdef CD_AUDIO
int gap_wall_cell(const struct ground *map,int x,int z);
// Return the material and, for road faces, the interpolated height in Q8.
struct plane { int16_t origin, gx, gz; uint16_t exclusive; };
_Static_assert(sizeof(struct plane)==8, "Ground plane layout");
struct patch { const struct span *face; const struct plane *plane; unsigned cell; };
int road_probe(const struct ground *map, int x, int y, int z, int *height8, struct patch *cache);
#endif

int road_contact(const struct ground *map, const struct wheel wheels[4],
                 const fixed grip_table[30], fixed traction, fixed grip_scale,
                 struct controls *input);
