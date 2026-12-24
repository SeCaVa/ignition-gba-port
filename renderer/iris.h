#pragma once
// Gradually reveal the grid over the first second of the countdown.
// WIN0 clips BG2 and every OBJ together. DMA0 is free until the race
// switches to triple buffering, and is rearmed on every display refresh.
static volatile int iris_on;
static uint16_t iris_table[2][162] SCENE_RAM;
static int iris_next;

static ROM_FN void iris_prepare(void) {
    if (race.running || countdown<=COUNTDOWN-72 || window_used) {
        iris_next=0;
        return;
    }
    int radius=(COUNTDOWN-countdown)*2+2;
    iris_next=iris_on==1 ? 2 : 1;
    uint16_t *win=iris_table[iris_next-1];
    int half=radius>120 ? 120 : radius;
    for (int dy=0;dy<80;dy++) {
        while (half && half*half+dy*dy>radius*radius) --half;
        win[79-dy]=win[80+dy]=half ? ((120-half)<<8)|(120+half) : 0;
    }
    win[160]=win[161]=win[0];
}

static ROM_FN void iris_dma(int frame) {
    volatile uint32_t *dma=(volatile uint32_t *)0x040000b0;
    dma[2]=0;
    if (!frame) return;
    uint16_t *win=iris_table[frame-1];
    REG16(0x04000040)=win[0];
    dma[0]=(uint32_t)(win+1);
    dma[1]=0x04000040;
    dma[2]=0xa2400001;
}

static ROM_FN void iris_stop(void) {
    if (!iris_on) return;
    iris_on=0;
    iris_dma(0);
    REG16(0x04000000)&=~0x2000;
    REG16(0x0400004a)=0x043f;
    REG16(0x05000000)=level->palette[0];
}

static ROM_FN unsigned iris_show(void) {
    if (!iris_next) { iris_stop(); return 0; }
    REG16(0x05000000)=0;
    REG16(0x04000044)=160;
    REG16(0x04000048)=0x003f;
    REG16(0x0400004a)=0;
    iris_on=iris_next;
    iris_dma(iris_next);
    return 0x2000;
}
