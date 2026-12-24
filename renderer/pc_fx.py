"""Build the track effects from the installed PC textures and executable."""
import math
import struct

from PIL import Image, ImageDraw

# Keep in lockstep with the offsets in race_fx.h. Sizes are in Mode 4 pixels.
# The two dimensions of each source rectangle are exclusive at the far edge.
SHEETS = (
    ("BOOM",     0x4981a8, 16, (26, 34, 42)),
    ("EXSMOKE",  0x4982a8, 16, (12, 16, 20)),
    ("DARKSMOK", 0x498118,  8, (10, 14, 18)),
    ("SMOKE",    0x497ff8,  8, ( 8, 12, 16)),
    ("SMOKE",    0x498088,  8, ( 8, 12, 16)),
    ("DIVSPR",   0x498438,  1, ( 9, 12, 15)),
    ("DIVSPR",   0x4983a8,  8, (14, 18, 22)),
    ("LIGHT",    0x497ef8,  5, ( 7, 10, 13)),
    ("DIVSPR",   0x498428,  1, ( 5,  7,  9)),
)
STRIDE = 71


def lightning(read):
    """Project the PC bolt at eight headings. Skip the two ground triangles."""
    def words(index, count):
        return [read(0x493cf0 + (index + i)*4, "<i") for i in range(count)]
    if words(0, 2) != [17, 22]:
        raise ValueError("Unexpected PC lightning mesh")
    vertices = [words(2+3*i, 3) for i in range(17)]
    faces = [words(53+5*i, 5) for i in range(20)]
    for turn in range(8):
        angle = math.pi*turn/4
        c, s = math.cos(angle), math.sin(angle)
        points = [(round(16 + .22*(x*c - z*s)),
                   round(78 + .22*(.60*y + .80*(x*s + z*c))))
                  for x, y, z in vertices]
        img = Image.new("L", (33, 80))
        pen = ImageDraw.Draw(img)
        for kind, a, b, d, ink in faces:
            if kind != 15 or ink != 251:
                raise ValueError("Unexpected PC lightning face")
            pen.polygon([points[a], points[b], points[d]], 251)
        yield img


def pc_effects(root, read):
    """Sparse words: dy + 128, SHD bank, dx + 128. Zero ends a frame."""
    data, offsets = bytearray(), bytearray()

    def add(img, anchor=None, solid=False):
        offsets.extend(struct.pack("<I", len(data)//4))
        w, h = img.size
        cx, cy = anchor or (w//2, h//2)
        for pos, value in enumerate(img.tobytes()):
            if value:
                y, x = divmod(pos, w)
                # A nonempty word with bank 0 means the solid lightning ink.
                data.extend(struct.pack("<BBH", 128+x-cx, 0 if solid else value, 128+y-cy))
        data.extend(bytes(4))

    sources = {}
    for name in {s[0] for s in SHEETS}:
        raw = (root / "GENERAL" / (name + ".TEX")).read_bytes()
        if len(raw) != (32768 if name == "DARKSMOK" else 65536):
            raise ValueError(f"Unexpected {name}.TEX size")
        sources[name] = Image.frombytes("L", (256, len(raw)//256), raw)
    for scale in range(3):
        for name, addr, count, sizes in SHEETS:
            sheet = sources[name]
            for i in range(count):
                rect = tuple(read(addr+16*i+4*j, "<i") for j in range(4))
                x, y, u, v = rect
                if not (0 <= x < u <= sheet.width and 0 <= y < v <= sheet.height):
                    raise ValueError(f"Invalid {name} frame {i} at {addr:#x}")
                # SHD banks are discrete operations. Do not interpolate them.
                add(sheet.crop(rect).resize((sizes[scale],)*2, Image.Resampling.NEAREST))
        assert len(offsets) == 4*STRIDE*(scale+1)
    for img in lightning(read):
        add(img, (16, 78), True)
    # weather_faces, sprite 7 on the DIVSPR page, same region in all courses.
    flake = sources["DIVSPR"].crop((0, 117, 31, 148))
    for size in (1, 2, 3):
        add(flake.resize((size, size), Image.Resampling.NEAREST))
    # weather_faces draws a SHD gradient along the projected raindrop.
    for sign in (-1, 1):
        drop = Image.new("L", (3, 5))
        for j in range(5):
            drop.putpixel((1+sign*(j//3), j), 0x77+j)
        add(drop, (1, 0))
    # world.c s_arrow_mesh, over the player on the grid. The second one
    # points up from below, for the cars next to the starting lights.
    arrow = sources["DIVSPR"].crop((31, 117, 74, 153)).resize((13, 10), Image.Resampling.NEAREST)
    add(arrow, (6, 9))
    add(arrow.transpose(Image.Transpose.FLIP_TOP_BOTTOM), (6, 0))
    return dict(fx_offsets=offsets, fx_pixels=data)

def smoke_sources(root, levels, meshes, centre):
    """Use actual PLC smoke/steam sources, including moving exhaust on the train."""
    cells, emitters, path = bytearray(), bytearray(), bytearray()
    for name in levels:
        base = root / "LEVELS" / name / name
        objects = list(meshes(base))
        # The five steam geysers of Iceland go first, hazards.h indexes them.
        order = sorted(range(len(objects)), key=lambda i: objects[i][0] != 305)
        start = centre(next(o for o in objects if o[0] == 0))
        raw = base.with_suffix(".pos").read_bytes()
        index = struct.unpack_from(f"<{len(objects)}i", raw)
        grid = [0]*1024
        count = 0
        for i in order:
            kind, origin, _, _ = objects[i]
            if kind not in (305, 350, 351, 353, 356, 358, 359):
                continue
            frames = [(0, 0, 0)]
            if index[i] != -1:
                pos = (index[i]+i)*4
                size, = struct.unpack_from("<I", raw, pos)
                frames = list(struct.iter_unpack("<3i12x", raw[pos+8:pos+8+24*size]))
            if count >= 32 or not frames:
                raise ValueError(f"Unexpected smoke sources in {name}")
            emitters.extend(struct.pack("<HHHH", len(path)//6, len(frames),
                                        10 if kind == 305 else kind-350,
                                        8*count if kind == 305 else i))
            for xyz in frames:
                p = tuple(origin[j]-start[j]+(xyz[j]-frames[0][j])*(-1 if j == 1 else 1)
                          for j in range(3))
                path.extend(struct.pack("<3h", *p))
                # Reject whole groups outside the camera, before any projection.
                a, b = (p[0]+16384)//1024, (p[2]+16384)//1024
                for z in range(max(b-1, 0), min(b+2, 32)):
                    for x in range(max(a-1, 0), min(a+2, 32)):
                        grid[32*z+x] |= 1 << count
            count += 1
        emitters.extend(bytes((32-count)*8))
        cells.extend(struct.pack("<1024I", *grid))
    return dict(smoke_map=cells, smoke_plc=emitters, smoke_path=path)

def enforcer_lights(work, root, read):
    """Two rows of OBJ tiles over the light bar. Never write into cached views."""
    import numpy as np
    # ENF is model 3. The original red and blue lenses use 214 and 179.
    frames = np.fromfile(work/"cars.bin", "u1").reshape(11,128,8,8,8,8)
    views = frames[3].transpose(0,1,3,2,4).reshape(128,64,64)
    sheet = Image.frombytes("L", (256,256), (root/"GENERAL/DIVSPR.TEX").read_bytes())
    # All seven maps share the car palette. Project the seven SHD results
    # onto a common OBJ colour, excluding banks used by the dashboard.
    usable = np.r_[175:224, 227:252]
    rgb = np.stack([np.fromfile(work/f"stage{i}_palette.bin","<u2") for i in range(7)])
    if not (rgb[:,usable] == rgb[0,usable]).all():
        raise ValueError("Car palettes disagree")
    rgb = (rgb[:,:,None] >> np.array([0,5,10])) & 31
    shade = np.stack([np.fromfile(work/f"stage{i}_shade.bin","u1").reshape(256,256)
                      for i in range(7)])
    lut = np.zeros((78,256), "u1")
    lut[0] = np.arange(256)
    for k in range(64,78):
        mixed = rgb[np.arange(7)[:,None],shade[:,k]].mean(axis=0)
        error = ((mixed[:,None]-rgb[0,usable])**2).sum(axis=2)
        lut[k] = usable[error.argmin(axis=1)]
        lut[k,0] = 0

    tiles = bytearray()
    for i in range(8):
        rect = tuple(read(0x4983a8+16*i+4*j,"<i") for j in range(4))
        glow = np.asarray(sheet.crop(rect).resize((15,15),Image.Resampling.NEAREST))
        for view in views:
            y, x = np.nonzero(view == (214 if i < 4 else 179))
            left, top = int(np.median(x))-7, int(np.median(y))-7
            cut = view.copy()
            area = cut[top:top+15,left:left+15]
            area[:] = lut[glow,area]
            roof = cut[24:40,24:40].reshape(2,8,2,8).transpose(0,2,1,3)
            tiles.extend(roof.tobytes())
    return dict(enf_glow=tiles)
