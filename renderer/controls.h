// SPDX-License-Identifier: GPL-3.0-only
// Fixed-point control path based on the race controls in xesf/ignition.
#pragma once
#include "fixed.h"

struct model {
    char code[4];
    int mass, inverse_length, traction, boost_force;
    int steer_speed, steer_range, steer_rate, refill;
    int wheel[4][2];
};
#include "models.h"

extern const int16_t torque[12][3][200];
#ifdef SIX_CARS
static unsigned duel;
#endif
static int selected, difficulty;
// Integer percentages for the three non-mirrored PC classes.
static const int gearing[] = {100,115,130};
static const fixed grip_by_class[] = {Q20(1),Q20(1.15),Q20(1.3)};

struct drivetrain {
    int gear, shift_wait, charge, active;
    int bonus, flat_ticks, half_tick;
#ifdef SIX_CARS
    int rank_force;
#endif
    fixed steer, acceleration;
    int brake, boost_key;
    int64_t engine;
};
static struct drivetrain drive;

static int kmh(fixed speed) {
    // Drop the exact power-of-two factor before the division by five.
    unsigned magnitude=speed<0 ? 0u-(unsigned)speed : (unsigned)speed;
    return (unsigned)(((uint64_t)magnitude*18)>>20)/5;
}

// At the start the original adds an impulse along the heading for each
// control tick. Keep the unbounded engine demand separate from wheel force.
static __attribute__((section(".romcode"),long_call,noinline,optimize("Os")))
void boost_tick(struct body *car, const struct model *model) {
    drive.charge -= 250;
    if (drive.charge<=0) {
        drive.charge=drive.active=0;
        return;
    }
    int force=drive.active==2 ? 20000 : model->boost_force;
    int64_t extra=(int64_t)force*drive.charge*Q20(1)/100;
    if (car->speed<Q20(20))
        extra+=(int64_t)(Q20(20)-car->speed)*10000;
    drive.engine+=extra/model->mass;
    if (drive.active==2) launch_kick(car,(int64_t)drive.charge*Q20(1)/10000);
}

static __attribute__((section(".romcode"),long_call,noinline,optimize("Os")))
void control_tick(struct body *car, unsigned keys,
                         const struct model *model, fixed surface, int start) {
    int speed = kmh(car->speed);
    int index = speed < 200 ? speed : 199;
    int gear = drive.gear;
    int manual=keys&1024;
    int throttle = gear ? (keys&1)!=0 : -((keys&(manual ? 1:2))!=0);
    int force_index = difficulty ? speed*100/gearing[difficulty] : speed;
    if (force_index>199) force_index=199;
    if (car->speed < -Q20(2.0/3.6) && throttle > 0) force_index=0;
    #ifdef SIX_CARS
    int torque_value = torque[duel && (unsigned)(selected-1)<5 ? 11 : selected][gear][force_index];
#else
    int torque_value = torque[selected][gear][force_index];
#endif
    if (torque_value <= 3) {
        if (++drive.flat_ticks >= 8*drive.bonus+15) {
            drive.bonus++;
            drive.flat_ticks = 0;
        }
    } else {
        drive.bonus /= 2;
    }
    int force = (torque_value+drive.bonus)*1000;
#ifdef SIX_CARS
    force += drive.rank_force;
#endif
    force *= throttle;
    if (!gear && car->speed>0) force = -25000;
    if (throttle) {
        fixed target = (int64_t)force*Q20(1)/model->mass;
        drive.engine += (target-drive.engine)/5;
    } else {
        drive.engine = -(int64_t)car->speed*500/model->mass;
    }

    // Charge uses hundredths of one percent. The low-speed boost is
    // limited by traction in the integrator, even when torque accumulates.
    if (drive.active) {
        boost_tick(car,model);
    } else {
        drive.charge += model->refill;
        if (drive.charge >= 10000) {
            drive.charge = 10000;
            if (keys&64) drive.active = start && !drive.boost_key ? 2 : 1;
        }
    }
    drive.boost_key=keys&64;
    drive.acceleration=drive.engine>Q20(1500) ? Q20(1500) : (fixed)drive.engine;

    if (manual) {
        drive.brake=(keys&2)!=0;
        drive.shift_wait=0;
    } else {
        drive.brake = (keys&2) && car->speed > Q20(2);
        if ((keys&2) && !drive.brake) drive.gear = 0;
        if ((keys&1) && !drive.gear) drive.gear = 1;
        if (drive.gear) {
            int wanted = torque[0][1][index] > torque[0][2][index] || car->speed<0 ? 1 : 2;
            if (drive.gear==wanted) drive.shift_wait = 0;
            // The PC resets the counter only on a matching request.
            else if (++drive.shift_wait > 30) drive.gear = wanted;
        }
    }

    // race_steer uses the unrounded speed, unlike the torque lookup.
    int turn = keys&16 ? 1 : keys&32 ? -1 : 0;
    fixed target = 0;
    if (turn && surface > 0) {
        fixed scale = Q20(.3);
        if (speed < model->steer_speed) {
            fixed v = car->speed<0 ? -car->speed : car->speed;
            scale += (model->steer_speed*Q20(1)-v*18/5)/model->steer_range;
        }
        // All installed grip values have two decimal places. Preserve the
        // 0.01 ice entry even when one or more tyres are on another surface.
        int units = (surface*400+Q20(.5))>>20;
        target = turn*(fixed)((int64_t)scale*2000/units);
    }
    drive.steer += (target-drive.steer)*(turn ? 1 : 2)/model->steer_rate;
}
