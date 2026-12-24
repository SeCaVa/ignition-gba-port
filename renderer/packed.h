#pragma once
// Each LZ4 block is independent. The same 38 KiB scratch space serves the
// movie, menu and race. Never decompress a vehicle inside the VBlank window.
// During play the movie/menu workspace and another 33 KiB hold 16
// neighbouring views. Most steering changes then only switch a pointer.
static uint32_t unpack_buffer[16*1152];
static uint32_t *sprite_pixels;
static uint16_t cached_view[16];
// Con la demo del menú, los primeros 47 KB guardan la página del menú, la
// vista del garaje y la clase de cada palabra; la caché del coche usa
// entonces solo los huecos 11-15.
static int menu_demo_on;
static unsigned volume_slots;
static __attribute__((noinline,optimize("Os")))
void unpack_block(const void *bank,unsigned item,void *dest) {
    const uint32_t *offset=bank;
    const uint8_t *p=(const uint8_t *)bank+offset[item];
    const uint8_t *end=(const uint8_t *)bank+offset[item+1];
    uint8_t *out=dest;
    while (p<end) {
        unsigned token=*p++, len=token>>4;
        if (len==15) {
            unsigned next;
            do { next=*p++; len+=next; } while (next==255);
        }
        while (len--) *out++=*p++;
        if (p==end) return;
        unsigned back=p[0]+256*p[1];
        p+=2;
        uint8_t *src=out-back;
        len=(token&15)+4;
        if (len==19) {
            unsigned next;
            do { next=*p++; len+=next; } while (next==255);
        }
        while (len--) *out++=*src++;
    }
}
extern const uint32_t flip_views[];
extern const uint32_t wheel_views[];
static int sprite_index=-1;
static ROM_FN void prepare_sprite(void) {
    int index=selected*CAR_ANGLES+(((direction()-yaw+512/CAR_ANGLES)&1023)/(1024/CAR_ANGLES));
    int shadow=index;
    int pitch=flip_pose(0);
    if (pitch) index=11*CAR_ANGLES+selected*FLIP_FRAMES+pitch-1;
    int wheels=(cheats&WHEELS) && !menu_demo_on;
    if (wheels) index=4096+(pitch ? 11*64+selected*FLIP_FRAMES+pitch-1 :
                                   selected*64+((index%CAR_ANGLES)*64/CAR_ANGLES));
    if (sprite_index!=index) {
        unsigned slot=index&15;
        if (menu_demo_on) slot=sfx_level==10 ? 11+index%5 : 11;
        else if (volume_slots) slot=volume_slots+index%(16-volume_slots);
        sprite_pixels=unpack_buffer+slot*1152;
        if (pitch || cached_view[slot]!=index+1) {
            if (wheels) unpack_block(wheel_views,index-4096,sprite_pixels);
            else if (pitch) unpack_block(flip_views,index-11*CAR_ANGLES,sprite_pixels);
            else unpack_block(cars,index,sprite_pixels);
            if (menu_demo_on) unpack_block(shadows,shadow,sprite_pixels+1024);
            else __builtin_memset(sprite_pixels+1024,0x66,512);
            cached_view[slot]=index+1;
        }
        sprite_index=index;
    }
}
