// Fixed-point integration at 72 Hz. Reference: xesf/ignition src/phys.c,
// phys_step (IGN_WIN.EXE 0x40e6b0). SPDX-License-Identifier: GPL-3.0-only
#include "fixed.h"
#include "sine.h"
#ifdef CD_AUDIO
#include "projection.h"
#endif

enum { ONE = 1 << 20 };

static inline fixed product(fixed a, fixed b) {
    return ((int64_t)a * b + ONE / 2) >> 20;
}

static inline fixed ratio(fixed a, fixed b) {
    return (int64_t)a * ONE / b;
}

static inline fixed limit(fixed value, fixed magnitude) {
    if (value > magnitude) return magnitude;
    if (value < -magnitude) return -magnitude;
    return value;
}

// Interpolate a quarter-wave table using a full turn of 2^32 units.
#ifdef CD_AUDIO
__attribute__((noinline))
#endif
static fixed wave(uint32_t phase) {
    uint32_t offset = phase & 0x3fffffff;
    if (phase & 0x40000000) offset = 0x3fffffff - offset;
    unsigned index = offset >> 22;
    fixed value = sine[index] + product(sine[index+1] - sine[index],
                                        (offset >> 2) & (ONE-1));
    return phase >> 31 ? -value : value;
}

static inline uint32_t phase_of(fixed radians) {
    return ((int64_t)radians * 683565276) >> 20;
}

static inline fixed cosine(uint32_t phase) {
    return wave(phase + 0x40000000u);
}

LAUNCH_ROM void launch_kick(struct body *car, fixed impulse) {
    uint32_t heading = phase_of(car->heading);
    car->vx += product(cosine(heading),impulse);
    car->vz += product(wave(heading),impulse);
}

static fixed tangent(uint32_t phase) {
    if (!phase) return 0;
    fixed divisor = cosine(phase);
    // Limit vertical terrain to avoid a singularity at 90 degrees.
    if (divisor > -ONE/16 && divisor < ONE/16)
        divisor = divisor < 0 ? -ONE/16 : ONE/16;
    // Same truncated quotient as ratio(), in two 32-bit divisions of 11
    // and 9 bits: |sine| and |divisor| never exceed ONE.
    fixed value = wave(phase);
    uint32_t n = (uint32_t)(value < 0 ? -value : value) << 11;
    uint32_t d = divisor < 0 ? -divisor : divisor;
    uint32_t q = n / d;
    q = (q << 9) + ((n - q*d) << 9) / d;
    return (value ^ divisor) < 0 ? -(fixed)q : (fixed)q;
}

// Integer length of a Q20 vector, without rounding its squared norm to Q20.
static fixed length(fixed x, fixed z) {
    uint64_t remainder = (int64_t)x*x + (int64_t)z*z;
    uint64_t root = 0;
    for (uint64_t bit = 1ULL << 62; bit; bit >>= 2) {
        if (remainder >= root + bit) {
            remainder -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

static fixed projected(fixed speed, fixed grade) {
    if (!grade) return speed;
    return ratio(speed, length(ONE, grade));
}

#ifdef CD_AUDIO
static LAUNCH_ROM void project_flip(struct body *car, fixed c, fixed s, uint32_t roll, uint32_t pitch) {
    fixed tx = tangent(roll), tz = tangent(pitch);
    fixed grade_x = product(c,tx) + product(s,tz);
    fixed grade_z = product(c,tz) + product(s,tx);
    car->x += projected(car->vx,grade_x) / (72*16);
    car->z += projected(car->vz,grade_z) / (72*16);
}
#endif

#ifdef CD_AUDIO
__attribute__((optimize("Os")))
#endif
void step_fixed(struct body *car, const struct controls *input) {
    uint32_t heading = phase_of(car->heading);
    uint32_t pitch = phase_of(input->pitch);
    uint32_t roll = phase_of(input->roll);
    fixed c = cosine(heading), s = wave(heading);
    car->speed = product(c,car->vx) + product(s,car->vz);
    fixed grip = 0, traction = 0;
    if (input->airborne) {
        car->lateral = product(c,car->vz) - product(s,car->vx);
        car->slipping = 1;
    } else {
        fixed weight = product(cosine(pitch),cosine(roll));
        if (weight < 0) weight = 0;
        traction = product(input->traction_accel,weight);
        grip = product(input->grip_accel,weight);
        // sin(heading - direction) * speed is a 2D cross product.
        fixed target = input->brake
            ? (product(s,car->vx) - product(c,car->vz)) / 5
            : product(product(tangent(phase_of(input->steer)),
                              input->inverse_wheelbase),car->speed);
        fixed change = product(traction,input->mass_over_inertia) / (input->brake ? 36 : 24);
        car->yaw_rate += limit(target-car->yaw_rate,change);
        car->slipping = !input->brake && input->drive_accel >= traction;
    }
    car->heading += car->yaw_rate / 72;
    heading = phase_of(car->heading);
    c = cosine(heading);
    s = wave(heading);
    if (!input->airborne) {
        fixed gravity = Q20(9.81) * input->slope;
        fixed ahead = product(wave(roll),gravity);
        fixed across = product(wave(pitch),gravity);
        fixed old_x = car->vx, old_z = car->vz;
        if (!input->brake)
            ahead += car->slipping ? traction : input->drive_accel;
        car->vx += (product(c,ahead) - product(s,across)) / 72;
        car->vz += (product(s,ahead) + product(c,across)) / 72;
        if (input->brake) {
            fixed speed = length(old_x,old_z);
            fixed factor = speed <= grip/72 ? ONE : ratio(grip/72,speed);
            car->vx -= product(factor,old_x);
            car->vz -= product(factor,old_z);
        } else {
            car->lateral = product(c,car->vz) - product(s,car->vx);
            fixed drag = limit(car->lateral,grip/72);
            car->vx += product(s,drag);
            car->vz -= product(c,drag);
        }
    }
#ifdef CD_AUDIO
    // Ground angles are asin(clamp(slope, -.95, .95)). Keep the full
    // trigonometric path for the lightning somersault.
    int ax=input->roll, az=input->pitch;
    unsigned ix=((ax<0 ? -ax:ax)+256)>>9, iz=((az<0 ? -az:az)+256)>>9;
    if (ix<2570 && iz<2570 && (!input->airborne || !(ax|az))) {
        fixed tx=ax<0 ? -slope_tan[ix]:slope_tan[ix];
        fixed tz=az<0 ? -slope_tan[iz]:slope_tan[iz];
        fixed gx=product(c,tx)+product(s,tz);
        fixed gz=product(c,tz)+product(s,tx);
        unsigned ux=((gx<0 ? -gx:gx)+512)>>10;
        unsigned uz=((gz<0 ? -gz:gz)+512)>>10;
        car->x+=product(car->vx,slope_cos[ux>4096 ? 4096:ux])/(72*16);
        car->z+=product(car->vz,slope_cos[uz>4096 ? 4096:uz])/(72*16);
        return;
    }
    project_flip(car,c,s,roll,pitch);
#else
    fixed tx = tangent(roll), tz = tangent(pitch);
    fixed grade_x = product(c,tx) + product(s,tz);
    fixed grade_z = product(c,tz) + product(s,tx);
    car->x += projected(car->vx,grade_x) / (72*16);
    car->z += projected(car->vz,grade_z) / (72*16);
#endif
}
