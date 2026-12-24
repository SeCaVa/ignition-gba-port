#pragma once
#include <stdint.h>

// Positions are Q16 metres. Other quantities use Q20, angles in radians.
typedef int32_t fixed;
extern const fixed sine[257];  // Q20 quarter-wave table shared by physics and drawing.
#define Q20(x) ((fixed)((x) * 1048576.0 + ((x) < 0 ? -0.5 : 0.5)))

struct body {
    fixed x, z, vx, vz, heading, yaw_rate;
    fixed speed, lateral;
    int slipping;
};

// Quantities depending on the chassis and contact material can be
// precomputed when loading a car or changing surface.
struct controls {
    fixed drive_accel, traction_accel, grip_accel;
    fixed mass_over_inertia, inverse_wheelbase;
    fixed steer, pitch, roll, surface;
    int airborne, brake, slope;
};

void step_fixed(struct body *car, const struct controls *input);
// Only at a turbo launch: in ROM on the GBA, to leave IWRAM to the loops.
#ifdef __arm__
#define LAUNCH_ROM __attribute__((section(".romcode"),long_call,noinline))
#else
#define LAUNCH_ROM
#endif
LAUNCH_ROM void launch_kick(struct body *car, fixed impulse);
