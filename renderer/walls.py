"""Precompute solid road boundaries for vehicle contacts, from the PC meshes."""
from collections import defaultdict
from math import hypot
import struct

def boundaries(objects,start):
    """Match opposing edges of drivable triangles within the PC's 16-unit tolerance."""
    for a,b,_ in open_boundaries(objects,start):
        yield a,b

DECK_OPEN = 0x4000

def open_boundaries(objects,start):
    """Also tell which edges continue in a drop, ground for a car on a deck."""
    by_start = defaultdict(list)
    drops = defaultdict(list)
    edges = []
    for kind,(x,y,z),vertices,faces in objects:
        if kind >= 100:
            continue
        coords = [(x+u-start[0],z+w-start[2],-y-v) for u,v,w in vertices]
        for face in faces:
            material = face[0]>>16
            drop = 110<=material<=131
            if material>=40 and material not in (100,101) and not drop:
                continue
            p,q,r=(coords[n] for n in face[1:4])
            for a,b in ((p,q),(q,r),(r,p)):
                if drop:
                    drops[a[0]>>4,a[1]>>4].append((a,b))
                    continue
                by_start[a[0]>>4,a[1]>>4].append((a,b))
                edges.append((a,b))
    # Retain independent decks at crossings with identical plan views.
    def near(p,q):
        return abs(p[0]-q[0])<16 and abs(p[1]-q[1])<16 and abs(p[2]-q[2])<100
    for a,b in edges:
        if hypot(a[0]-b[0],a[1]-b[1]) < 4:
            continue
        x,z=b[0]>>4,b[1]>>4
        def shared(faces):
            return any(near(b,c) and near(a,d)
                       for i in range(x-1,x+2) for j in range(z-1,z+2)
                       for c,d in faces.get((i,j),()))
        if not shared(by_start):
            yield a,b,shared(drops)


REACH=256  # 100-unit rear corner at up to 330 km/h plus rounding.

def pack_cells(cells):
    # References are halfword offsets relative to the end of the cell index.
    # Preserve edge order and multiplicity, sharing only the geometry.
    offsets=[0]
    for cell in cells:
        offsets.append(offsets[-1]+len(cell))
    pool={}
    refs=[]
    for cell in cells:
        for edge in cell:
            refs.append(pool.setdefault(edge,offsets[-1]+7*len(pool)))
    return (struct.pack("<10202H",*offsets)+struct.pack(f"<{len(refs)}H",*refs)
            +b"".join(pool))

def wall_grid(objects, start):
    """Index edge tangents by the same 512-unit cells as the SRF map."""
    cells = [[] for _ in range(101*101)]
    for (x,z,h),(u,v,k),drop in open_boundaries(objects,start):
        length = hypot(u-x,v-z)
        # Very steep vertical edges cannot support a tyre.
        if abs(k-h) >= 16*length:
            continue
        edge = struct.pack("<7h", x, z, h, round((k-h)*1024/length),
                           round((u-x)*16384/length), round((v-z)*16384/length),
                           round(length) | (DECK_OPEN if drop else 0))
        def span(a,b,base):
            lo = (base+25600+min(a,b)-REACH)//512
            hi = (base+25600+max(a,b)+REACH)//512
            return range(max(0,lo), min(101,hi+1))
        for row in span(z,v,start[2]):
            for col in span(x,u,start[0]):
                cells[row*101+col].append(edge)
    return pack_cells(cells)
