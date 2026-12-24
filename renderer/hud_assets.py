"""Pack native GBA object tiles from the local Ignition dashboard sheets."""
from math import cos, radians, sin


def _tiles(pixels, width):
    """Row-major to 8x8, 8bpp OBJ tiles."""
    return bytes(pixels[(y+dy)*width+x+dx]
                 for y in range(0,len(pixels)//width,8) for x in range(0,width,8)
                 for dy in range(8) for dx in range(8))


def _clock_pairs(font):
    # In YELLOW_S the time glyphs use the shared grey ramp, not the yellow
    # ink of the headings. The PC blends edge indices 1..5 through the PAN
    # table. Approximate them with clear pixels and a neutral dark outline,
    # then lift the brightest strokes to OBJ white for the small display.
    ink = bytearray(range(256))
    ink[1:6] = bytes((0,0,234,232,230))
    ink[245:250] = bytes(range(247,252))
    font = font.translate(ink)
    # MM: SS: HH fit exactly in three pairs of tiles at the font's real widths.
    # Pair 100 is "--", shown by the PC (race/hud.c) before the start.
    # The 7-pixel dash is cut to 5 so the two keep a 1-pixel gap.
    for separator in (False,True):
        for pair in range(101):
            row = bytearray(128)
            digits = ((0,11),(6,11),(12,10)) if pair==100 else ((0,pair//10),(6,pair%10),(12,10))
            for x,digit in digits:
                if digit==10 and not separator:
                    continue
                width = 4 if digit==10 else 5 if digit==11 else 6
                for y in range(8):
                    start = 64*digit+y*8
                    row[y*16+x:y*16+x+width] = font[start:start+width]
            yield _tiles(row,16)


def _readouts(font):
    # Fit the three 4x7 digits into a single 16x8 OBJ with 1 px spacing.
    for speed in range(1000):
        pixels = bytearray(128)
        for column,digit in enumerate((speed//100,speed//10%10,speed%10)):
            for y in range(7):
                start = digit*32+y*4
                x = y*16+5*column
                pixels[x:x+4] = font[start:start+4]
        yield _tiles(pixels,16)


def _gauges(dial,hub):
    # Render one needle per five degrees of travel around the original hub.
    for degrees in range(90,361,5):
        row = bytearray(dial[24*64:])
        angle = radians(degrees)
        for radius in range(13):
            x = 40+round(radius*cos(angle))
            y = 23+round(radius*sin(angle))
            row[y*64+x] = 196
            if radius<9:
                row[y*64+x+1] = 196
        for i,ink in enumerate(hub):
            if ink:
                row[(20+i//8)*64+37+i%8] = ink
        yield _tiles(row,64)


def _bars(dial):
    # Extract the original casing once. The bar is a separate OBJ so it
    # only has to be uploaded when the displayed charge changes.
    casing = bytearray(16*32)
    for y in range(29):
        offset = (y+1)*64+54
        casing[y*16:y*16+10] = dial[offset:offset+10]
        dial[offset:offset+10] = bytes(10)
    for charge in range(25):
        row = casing.copy()
        for y in range(26-charge,26):
            row[y*16+3:y*16+7] = bytes((218,215,215,216))
        yield _tiles(row,16)


def hud_assets(dial,time_font,speed_font,lamp,hub,clock,read):
    lights = bytearray()
    for frame in (0,100):
        light = bytearray(16*16)
        for y in range(10):
            start = frame+y*10
            light[y*16:y*16+10] = lamp[start:start+10]
        lights.extend(_tiles(light,16))
    # Control.c uses the third anchor's speed on each car's torque curve.
    shifts = bytes(read(0x492568+32*index+16,"<i") for index in range(33))
    bars = b"".join(_bars(dial))
    return {"clock_art":_tiles(clock,64), "time_pairs":b"".join(_clock_pairs(time_font)),
            "dials":b"".join(_gauges(dial,hub)), "bars":bars, "lights":lights,
            "readout":b"".join(_readouts(speed_font)), "shift_speed":shifts}


def car_shadows(atlas):
    """Downsample each tiled car silhouette to a 4 bpp, 32x32 OBJ."""
    shadows = bytearray()
    for start in range(0,len(atlas),4096):
        # The shadow's 8x8 tile uses four adjacent 8x8 car tiles.
        for top in range(0,64,16):
            for left in range(0,64,16):
                for y in range(top,top+16,2):
                    for x in range(left,left+16,4):
                        offset = start+(y//8)*512+(x//8)*64+(y%8)*8+x%8
                        low = 6 if (atlas[offset] or atlas[offset+9]) else 0
                        high = 6 if (atlas[offset+2] or atlas[offset+11]) else 0
                        shadows.append(low | (high<<4))
    return shadows
