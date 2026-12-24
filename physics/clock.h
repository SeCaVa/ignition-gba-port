#pragma once
#include <stdint.h>
#ifdef __arm__
#define REG16(address) (*(volatile uint16_t *)(address))
// Timers 0 and 1 pace Direct Sound. Count CPU cycles on the other pair.
static uint32_t cycles(void) {
    uint16_t high, low;
    do {
        high = REG16(0x0400010c);
        low = REG16(0x04000108);
    } while (high != REG16(0x0400010c));
    return ((uint32_t)high << 16) | low;
}
static void start_clock(void) {
#ifdef FAST_ROM
    REG16(0x04000204) = 0x431B;
#else
    REG16(0x04000204) = 0x4317;
#endif
    REG16(0x0400010e) = 0x84;
    REG16(0x0400010a) = 0x80;
}
#else
#include <stdio.h>
#define cycles() 0u
static void start_clock(void) {}
#endif

