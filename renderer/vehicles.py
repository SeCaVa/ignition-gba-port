"""Rasterize the installed car meshes offline into 64x64 GBA OBJ frames."""
from functools import lru_cache
from math import ceil, cos, hypot, sin, tau

# Top-left of each group of four samples, in GBA 8x8 tile order.
_BLOCKS = tuple(256*(y+dy)+2*(x+dx)
                for y in range(0,64,8) for x in range(0,64,8)
                for dy in range(8) for dx in range(8))


# Pixels per model unit at the player's depth, and the camera pitch along
# the ray through that point: 53 degrees plus the 6 it sits below centre.
CAR_SCALE = .45
PITCH_SIN,PITCH_COS = .86,.51


def _drawn_scale(vertices):
    # A long vehicle must fit in the 64x64 OBJ when it turns.
    return min(CAR_SCALE,30.5/max(hypot(x,z) for x,_,z in vertices))


def car_zoom(parts):
    """Q8 affine step that restores the size of the bus and the truck."""
    origin = parts[0][1]
    vertices = [tuple(a+b-d for a,b,d in zip(v,position,origin))
                for _,position,mesh,_ in parts for v in mesh]
    return round(256*_drawn_scale(vertices)/CAR_SCALE)


def ground_shade(parts):
    """Collision box on the ground, as PC world.c draws the shadow: OBJ
    matrix steps along the car and across, box centre and body height."""
    origin = parts[0][1]
    x,_,z = zip(*parts[0][2])
    # PC starts the body 30 units above the road and rests it 5 higher.
    floor = max(35,*(v[1]+p[1]-origin[1] for _,p,mesh,_ in parts for v in mesh))
    step = 32*256*256/(CAR_SCALE*128)
    return (round(step/(1.1*(max(x)-min(x)))),round(step/(1.32*(max(z)-min(z)))),
            round((max(x)+min(x))*.55),round((max(z)+min(z))*.66),round(floor))


def cover_radii(atlas, angles, zooms):
    """Conservative LCD radii over all orientations at maximum zoom."""
    extent = [max(32-x,x-31,32-y,y-31)
              for y,x in ((p//256,(p%128)//2) for p in _BLOCKS)]
    stride = 4096*angles
    for start,zoom in zip(range(0,len(atlas),stride),zooms):
        radius = max(extent[i%4096] for i,c in enumerate(atlas[start:start+stride]) if c)
        # Allow 1.2x for affine rounding at 760/640, a half-resolution
        # shadow texel at the silhouette, and the 3 px shadow offset.
        # The 64x64 foreground mask covers 48 LCD pixels on each side.
        yield min(47,ceil((radius+1)*1.2*256/zoom)+3)


@lru_cache(maxsize=1)
def _materials(root, levels):
    # Compare the RGB555 values that appear on hardware. Black 229, for
    # example, differs in the low three bits of the original RGB888 files.
    palettes = []
    for name in levels:
        raw = (root/"LEVELS"/name/(name+".col")).read_bytes()[8:776]
        palettes.append([(r>>3,g>>3,b>>3) for r,g,b in zip(raw[::3],raw[1::3],raw[2::3])])
    shared = {i:colors[0] for i,colors in enumerate(zip(*palettes))
              if i and len(set(colors))==1}
    black = min(shared,key=lambda i: sum(shared[i]))
    texture = (root/"CARS/Cars.tex").read_bytes()

    # Resolve in approximately linear light to keep thin chrome highlights.
    # Cache nearest-colour searches on the finite RGB555 grid.
    squared = {i:(r*r,g*g,b*b) for i,(r,g,b) in shared.items()}
    ramp = {n:[round((i/n)**.5) for i in range(31*31*n+1)] for n in (2,3,4)}

    @lru_cache(maxsize=32768)
    def nearest(r,g,b):
        return min(shared,key=lambda i: 2*(shared[i][0]-r)**2+
                   3*(shared[i][1]-g)**2+2*(shared[i][2]-b)**2)

    @lru_cache(maxsize=65536)
    def mix(a,b,c,d):
        # A GBA indexed sprite has binary coverage. Keep the pixel if at
        # least half the samples hit and average only the covered colours.
        samples = [squared[i] for i in (a,b,c,d) if i]
        if len(samples)<2:
            return 0
        channel = ramp[len(samples)]
        rs,gs,bs = map(sum,zip(*samples))
        return nearest(channel[rs],channel[gs],channel[bs])

    return texture,black,mix


def _resolve(pixels,mix):
    result = bytearray(4096)
    for i,p in enumerate(_BLOCKS):
        a,b,c,d = pixels[p],pixels[p+1],pixels[p+128],pixels[p+129]
        result[i] = a if a==b==c==d else mix(a,b,c,d)
    return result


def _triangle(points,face,pixels,depth,texture,black):
    ax,ay,az = points[face[1]]
    bx,by,bz = points[face[2]]
    cx,cy,cz = points[face[3]]
    left = max(0,ceil(min(ax,bx,cx)-.5))
    right = min(128,int(max(ax,bx,cx)+.5))
    top = max(0,ceil(min(ay,by,cy)-.5))
    bottom = min(128,int(max(ay,by,cy)+.5))
    bx,by,bz = bx-ax,by-ay,bz-az
    cx,cy,cz = cx-ax,cy-ay,cz-az
    area = bx*cy-by*cx
    if abs(area)<1e-6 or left>=right or top>=bottom:
        return
    # Gradients of the barycentric coordinates in the 128x128 buffer.
    jx,jy,kx,ky = cy/area,-cx/area,-by/area,bx/area
    u,v,bu,bv,cu,cv = face[4:10]
    bu,bv,cu,cv = bu-u,bv-v,cu-u,cv-v
    page = face[-1]<<16
    # Texture zero is a hole only on masked faces. Keep opaque black
    # distinct from OBJ colour zero, which always means transparency.
    masked = (face[0]&255) == 18
    for y in range(top,bottom):
        j = (left+.5-ax)*jx + (y+.5-ay)*jy
        k = (left+.5-ax)*kx + (y+.5-ay)*ky
        for p in range(y*128+left,y*128+right):
            if j>=-1e-6 and k>=-1e-6 and j+k<=1.000001:
                z = az+bz*j+cz*k
                if z < depth[p]:
                    tx = int(u+bu*j+cu*k)>>8
                    ty = int(v+bv*j+cv*k)>>8
                    color = texture[page+(ty&255)*256+(tx&255)]
                    if color or not masked:
                        depth[p] = z
                        pixels[p] = color or black
            j += jx
            k += kx


def car_views(parts, root, levels, angles=64, *, flip=False, wheels=False, tumble=False):
    """Sample each pose twice per axis with an independent depth buffer."""
    texture,black,mix = _materials(root,tuple(levels))
    origin = parts[0][1]
    model = []
    for _,position,vertices,faces in parts:
        local = [tuple(a+b-d for a,b,d in zip(vertex,position,origin)) for vertex in vertices]
        model.append((local,faces))
    scale = 2*_drawn_scale([v for vertices,_ in model for v in vertices])
    if wheels:
        model=model[1:5]
    atlas = bytearray()
    # Keep the lightning bank intact. Sample fx_fall at the midpoint
    # of each pair of 36 Hz steps, rolling around local X before pitch.
    for i in range(angles+(15 if tumble else 0)):
        angle = tau*i/angles
        falling=i>=angles
        if falling:
            step=1.5+2*(i-angles)
            angle=.2*step
            cr,sr=cos(.25*step),sin(.25*step)
        # PC contact 0x424570 turns the chassis and all four wheels
        # around local Z. X points forward, Y down in the source meshes.
        c,s = (0,-1) if flip else (cos(angle),sin(angle))
        if flip: cp,sp = cos(angle),sin(angle)
        depth = [float("inf")]*(128*128)
        pixels = bytearray(128*128)
        for vertices,faces in model:
            points = []
            for x,y,z in vertices:
                if falling: y,z=cr*y-sr*z,sr*y+cr*z
                if flip: x,y = cp*x-sp*y,sp*x+cp*y
                rx,rz = c*x-s*z,s*x+c*z
                points.append((64+rx*scale,64+(PITCH_SIN*rz+PITCH_COS*y)*scale,
                               PITCH_SIN*y-PITCH_COS*rz))
            for face in faces:
                _triangle(points,face,pixels,depth,texture,black)
        atlas.extend(_resolve(pixels,mix))
    return atlas
