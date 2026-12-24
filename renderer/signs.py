"""Road warnings from the installed PLC entries and small HUD sprite sheet."""
import struct


def read_hints(plc):
    """Keep the original placement order. Zero hides the warning."""
    data = plc.read_bytes()
    if len(data) < 4 or len(data) != 4 + 20*struct.unpack_from("<I",data)[0]:
        raise ValueError(f"Invalid placement count in {plc}")
    # race_unpack_types (0x41b360) takes the high byte of the type at +4.
    # signs (0x41f410) clamps it before looking up the sprite.
    return bytes(min(hint,16) for hint in data[4+7::20])


def sign_assets(root,read,tiled):
    """Pack 16 transparent 8bpp OBJ images in one-based warning order."""
    pic = (root/"S_Signs.pic").read_bytes()
    if (len(pic) != 0x34e + 56*56 or
            struct.unpack_from("<HHH",pic,4) != (0x9500,56,56)):
        raise ValueError("Unexpected small warning sheet")
    # The 35th HUD cut defines a single cell of the four-by-four sheet.
    cut = tuple(read(0x4974f8+34*16+4*i,"<i") for i in range(4))
    if cut != (0,0,14,14):
        raise ValueError("Unexpected warning cell dimensions")
    atlas = bytearray()
    for hint in range(1,17):
        index = read(0x497d74+4*hint,"<i")  # g_hud_signs, normal direction
        if not 0 <= index < 16:
            raise ValueError("Invalid warning sprite index")
        row,col = divmod(index,4)
        obj = bytearray(16*16)
        for y in range(14):
            src = 0x34e + (14*row+y)*56 + 14*col
            dst = (y+1)*16+1
            obj[dst:dst+14] = pic[src:src+14]
        atlas.extend(tiled(obj,16,16))
    # PC difficulty 3 indexes the fourth group. The arrows swap in
    # pairs but the artwork of non-directional warnings stays upright.
    indices=[read(0x497d74+4*i,"<i") for i in range(1,17)]
    if sorted(indices)!=list(range(16)):
        raise ValueError("Invalid normal sign table")
    mirrored=bytes(1+indices.index(read(0x497d74+4*(60+i),"<i")) for i in range(1,17))
    return {"turn_signs":bytes(atlas),"mirror_signs":mirrored}
