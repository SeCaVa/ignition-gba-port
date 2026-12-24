# SPDX-License-Identifier: GPL-3.0-only
"""PC race/fx.c types 5, 7 and 9. Build from local PC assets."""
import math
import struct
import wave
from opening_assets import sample, adjust


# fx_sink. Each of the six quads is repeated in reverse winding on PC.
# Use one projection per pair of windings.
QUADS = (
    ((-60,0,-40),(-60,-300,0),(60,-300,0),(60,0,-40)),
    ((-40,0,60),(0,-300,60),(0,-300,-60),(-40,0,-60)),
    ((-60,0,40),(-60,-300,0),(60,-300,0),(60,0,40)),
    ((40,0,-60),(0,-300,-60),(0,-300,60),(40,0,60)),
    ((-60,10,0),(-60,10,60),(60,10,60),(60,10,0)),
    ((-60,10,-60),(-60,10,0),(60,10,0),(60,10,-60)),
)


def water_sprites(work,water,read):
    """Project the PC quads once at build time. The cross repeats every 90 degrees."""
    import numpy as np
    atlas = np.frombuffer(water,dtype=np.uint8).reshape(256,256)
    frames = []
    for i in range(11):
        x,y,u,v = (read(0x497f48+16*i+4*j,"<i") for j in range(4))
        if (u-x,v-y) != (64,64) or not (0 <= x < u <= 256 and 0 <= y < v <= 256):
            raise ValueError(f"Unexpected LIGHT.TEX frame {i}")
        frames.append(atlas[y:v,x:u])
    frames = np.stack(frames)
    sprites = []
    if np.any((frames!=0)&((frames<46)|(frames>63))):
        raise ValueError("Unexpected water SHD range")
    for focal,distance in ((153,1010),(153,760),(198,750)):
        lead = distance*33/256
        origin = focal*205*lead/(256*distance-154*lead)
        for turn in range(3):
            angle = turn*math.pi/8
            c,s = math.cos(angle),math.sin(angle)
            def project(x,y,z):
                u,v = x*c+z*s,z*c-x*s+lead
                k = focal/(distance+(205*y-154*v)/256)
                return (u*k,(154*y+205*v)*k/256-origin)

            # A single SHD lookup per pixel. Reapplying all six translucent
            # layers after downsampling saturates the GBA's small palette.
            dst = np.zeros((11,128,96),dtype=np.uint8)
            second = np.zeros_like(dst)
            for quad in QUADS:
                corners = np.array([project(*p) for p in quad])
                uv = np.array(((0,64),(0,0),(64,0),(64,64)))
                for tri in ([0,1,2],[0,2,3]):
                    t = corners[tri]
                    lo = np.floor(t.min(axis=0)).astype(int)
                    hi = np.ceil(t.max(axis=0)).astype(int)
                    y,x = np.mgrid[lo[1]:hi[1],lo[0]:hi[0]]
                    coords = np.array([x.ravel()+.5,y.ravel()+.5,np.ones(x.size)])
                    weights = np.linalg.solve(np.vstack((t.T,np.ones(3))),coords)
                    keep = np.all(weights>=-1e-8,axis=0)
                    u,v = np.clip(uv[tri].T@weights[:,keep],0,63).astype(int)
                    r,d = y.ravel()[keep]+96,x.ravel()[keep]+48
                    assert np.all((r>=0)&(r<128)&(d>=0)&(d<96))
                    layer = frames[:,v,u]
                    old = dst[:,r,d]
                    second[:,r,d] = np.maximum(second[:,r,d],np.minimum(old,layer))
                    dst[:,r,d] = np.maximum(old,layer)
            # At the foam core compose two SHD passes into one lookup.
            # The faint outer droplets need only a single pass.
            pixels = np.where(second>=46,second-45+18,np.where(dst,dst-45,0)).astype(np.uint8)
            for img in pixels:
                y,x = np.nonzero(img)
                l,t = int(x.min()),int(y.min())
                sprites.append((l-48,t-96,img[t:y.max()+1,l:x.max()+1]))

    # Pack on a 256-byte pitch. A sprite can start at any ROM byte, so no
    # page padding is needed for draw_strip's 8-bit local UV coordinates.
    atlas = bytearray()
    headers = [None]*len(sprites)
    x = 256
    for i in sorted(range(len(sprites)),key=lambda i:-sprites[i][2].shape[0]):
        dx,dy,img = sprites[i]
        h,w = img.shape
        if x+w>256:
            base = len(atlas)
            atlas.extend(bytes(256*h))
            x = 0
        for y,row in enumerate(img):
            p = base+256*y+x
            atlas[p:p+w] = row.tobytes()
        headers[i] = struct.pack("<IbbBB",base+x,dx,dy,w,h)
        x += w
    shade = bytearray()
    for i in range(7):
        shd = np.frombuffer((work/f"stage{i}_shade.bin").read_bytes(),dtype=np.uint8).reshape(256,256)
        shade.extend(bytes(range(256)))
        shade.extend(shd[46:64].tobytes())
        # Use the middle SHD row as the undercoat for overlapping sheets.
        for bank in range(46,64):
            shade.extend(shd[bank,shd[52]].tobytes())
    return dict(spray_pixels=atlas,spray_frames=b"".join(headers),spray_shade=shade)


def flying_parts(seed,crash=False):
    """fx_explode and fx_part. Positions in world units, Y down as in .PLC."""
    def rnd():
        nonlocal seed
        seed = (seed*214013 + 2531011) & 0xffffffff
        return ((seed >> 16) & 0x3fff)/16384

    def turn(p,angles):
        x,y,z = p
        a,b,c = angles
        y,z = y*math.cos(a)-z*math.sin(a),z*math.cos(a)+y*math.sin(a)
        x,z = x*math.cos(b)-z*math.sin(b),z*math.cos(b)+x*math.sin(b)
        return (round(x*math.cos(c)-y*math.sin(c)),round(x*math.sin(c)+y*math.cos(c)),round(z))

    pieces = []
    # 4242b0 uses six smaller impulses, -614/1024 gravity and 15 frames.
    span,rise,gravity=(3,3,0x266) if crash else (6,5,0x166)
    for _ in range(6 if crash else 15):
        vel = (int((2*span*rnd()-span)*1024),int((rise*rnd()+rise)*1024),
               int((2*span*rnd()-span)*1024))
        spin = tuple(int((100*rnd()-50)*1024) for _ in range(3))
        pieces.append((vel,spin))
    meshes = [((int(5*rnd()+8),0,0),(int(-5*rnd()-4),0,int(-5*rnd()-4)),
               (int(-5*rnd()-4),0,int(5*rnd()+4))) for _ in pieces]
    result = bytearray()
    # The three angles advance before drawing, position and gravity afterwards.
    for t in range(15 if crash else 60):
        for ((vx,vy,vz),spin),mesh in zip(pieces,meshes):
            dx = int(t*vx/1024)
            dy = -int((t*vy-gravity*t*(t-1)//2)/1024)
            dz = int(t*vz/1024)
            angles = tuple(math.radians(int((t+1)*v/1024)*.1) for v in spin)
            for p in mesh:
                x,y,z = turn(p,angles)
                result.extend(struct.pack("<3h",x+dx,y+dy,z+dz))
    return result


def squash_sample(root):
    # race_squash calls car_sound(bank 0, group 2, sample 6).
    path=root/"GENERAL/SOUND/COLL/06_mos.wav"
    with wave.open(str(path),"rb") as wav:
        hz=wav.getframerate()
    return adjust(sample(path),78),round(16777216/hz)

def impact_assets(work,root,read):
    # Append to the temporary CD build, never to the user's files or the cache.
    bank = work/"wave_bank.bin"
    sounds = work/"sounds.bin"
    pat = root/"GENERAL/SOUND/COLL/05_wadea.pat"
    raw = adjust(sample(pat),78)
    hz, = struct.unpack_from("<H",pat.read_bytes(),0x103)
    if sounds.stat().st_size != 49*12:
        raise ValueError("Unexpected PC sound table")
    with bank.open("ab") as out:
        out.write(bytes(-out.tell() % 4))
        entry = struct.pack("<III",out.tell(),len(raw),round(16777216/hz))
        out.write(raw+bytes(1024))
        # race_contact calls bank 1 (the track), group 0, sample 8.
        pat = root/"LEVELS/USA/Sound/08_tohit.pat"
        raw = adjust(sample(pat),78)
        hz, = struct.unpack_from("<H",pat.read_bytes(),0x103)
        out.write(bytes(-out.tell() % 4))
        entry += struct.pack("<III",out.tell(),len(raw),round(16777216/hz))
        out.write(raw+bytes(1024))
        raw,period=squash_sample(root)
        out.write(bytes(-out.tell() % 4))
        entry += struct.pack("<III",out.tell(),len(raw),period)
        out.write(raw+bytes(1024))
    with sounds.open("ab") as out:
        out.write(entry)
    water = (root/"GENERAL/LIGHT.TEX").read_bytes()
    if len(water) != 65536:
        raise ValueError("Unexpected PC water texture")
    return dict(**water_sprites(work,water,read),
                wreck_parts=b"".join(flying_parts(s) for s in (1,193,1423,8197)),
                crash_parts=b"".join(flying_parts(s,True) for s in (1,193,1423,8197)))
