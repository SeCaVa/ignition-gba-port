"""Resolve Ignition ground spans against original placements and faces."""
import struct
from pathlib import Path

LEVELS = Path(__file__).resolve().parents[2] / "LEVELS"
SPAN = struct.Struct("<iiiihHI")
PACKED = struct.Struct("<iiHHhhhH")
CELL = struct.Struct("<IIHH")


def resolve(track, segments=None, planes=None):
    base = track.parent / track.stem
    mesh = base.with_suffix(".msh").read_bytes()
    placements = base.with_suffix(".plc").read_bytes()
    objects = list(struct.iter_unpack("<5i", placements[4:]))
    if len(objects) != struct.unpack_from("<I", placements)[0]:
        raise ValueError(f"{base}: invalid placement count")
    objects.sort(key=lambda row: (row[1] & 4095) >= 100)
    raw = track.read_bytes()
    header = struct.unpack_from("<9I", raw)
    if header[:6] != (200, 200, 512, 512, 101, 101):
        raise ValueError(f"{base}: unknown grid")
    n, na, nb = header[6:]
    start = 36 + CELL.size*101*101
    end = start + n*SPAN.size
    if len(raw) != end + 4*(na+nb):
        raise ValueError(f"{base}: incorrect span count")
    records = []
    for x,z,left,right,dz,face,obj in SPAN.iter_unpack(raw[start:end]):
        if obj % 42:
            raise ValueError(f"{base}: invalid object offset")
        offset, _, _, y, _ = objects[obj//42]
        offset *= 4
        nv, nf = struct.unpack_from("<II", mesh, offset)
        index = face - 2 - 3*nv
        if index < 0 or index % 11 or index >= 11*nf:
            raise ValueError(f"{base}: invalid face")
        material, *vertices = struct.unpack_from("<hIII",mesh,offset+face*4+2)
        if max(vertices) >= nv:
            raise ValueError(f"{base}: invalid vertex")
        heights = [struct.unpack_from("<i",mesh,offset+12+12*v)[0] for v in vertices]
        height = y + int(sum(heights)/-3)
        segment = 65535 if segments is None else segments[obj//42]
        if planes is not None and 0 <= material < 30:
            planes[len(records)] = face_plane(x,z,objects[obj//42],mesh,offset,vertices,height)
        records.append((left,right,x,z,dz,height,material,segment))

    # Flatten the two original lists in traversal order. Store halfword
    # indices in ROM so a wheel query needs no mesh or object allocations.
    cells = []
    for b,a,ca,cb in CELL.iter_unpack(raw[36:start]):
        indices = []
        for pos,count,limit,origin in ((b,cb,nb,end+4*na),(a,ca,na,end)):
            if not count:
                continue
            if pos % 4 or pos//4+count > limit:
                raise ValueError(f"{base}: invalid cell list")
            for ref in struct.unpack_from(f"<{count}I",raw,origin+pos):
                if ref % SPAN.size or ref//SPAN.size >= n:
                    raise ValueError(f"{base}: invalid span reference")
                indices.append(ref//SPAN.size)
        cells.append(indices)
    return cells, records


# CD edition: store a local plane only for drivable SRF spans. The span
# origin is always one of the source vertices. Gradients are signed Q12,
# and the local origin is an exact world height. Invalid vertical planes
# fall back to the span mean. Keep the bucket order for ties on bridges.
def exclusive(cells, records):
    # A cached road span is usable only inside a single occupied cell
    # and at least two units in from every edge. Check the horizontal
    # intervals at both ends of each common Z range. The inequalities
    # are linear in Z, so the enclosed rows need no further checks.
    candidates = [set() for _ in records]
    for cell in cells:
        for i in cell:
            if 0<=records[i][6]<30:
                candidates[i].update(cell)
    def unique(i):
        a,b,x,z,dz,h,m,_=records[i]
        if abs(dz)<4: return False
        for j in candidates[i]:
            c,d,u,v,dv,w,n,_=records[j]
            if j==i or 40<=n<80: continue
            start=max(z+min(dz,0)+1,v+min(dv,0))
            end=min(z+max(dz,0)-1,v+max(dv,0))
            if start>end: continue
            # At either boundary the common Z is on both spans.
            if all(((x-u)<<16)+a*(k-z)-d*(k-v)>=0 for k in (start,end)): continue
            if all(((u-x)<<16)+c*(k-v)-b*(k-z)>=0 for k in (start,end)): continue
            return False
        return True
    return {i for i in range(len(records)) if candidates[i] and unique(i)}


def pack_contacts(cells, records, planes):
    road = [i for i,r in enumerate(records) if 0 <= r[6] < 30]
    others = [i for i,r in enumerate(records) if not 0 <= r[6] < 30]
    order = road + others
    remap = [0]*len(order)
    for after,before in enumerate(order):
        remap[before] = after
    safe = exclusive(cells, records)
    prefix = b"".join(struct.pack("<hhhH", *planes[i], i in safe) for i in reversed(road))
    return pack([[remap[i] for i in bucket] for bucket in cells],
                [records[i] for i in order], prefix)


def face_plane(x, z, obj, mesh, offset, vertices, mean):
    vx = [struct.unpack_from("<iii",mesh,offset+8+12*v) for v in vertices]
    _,_,ox,oy,oz = obj
    origin = next(oy-b for a,b,c in vx if (ox+25600+a,oz+25600+c)==(x,z))
    (a,b,c),(d,e,f),(g,h,k) = vx
    # Positive in-game heights are opposite to the mesh's local Y.
    dx,dy,dz = d-a,e-b,f-c
    tx,ty,tz = g-a,h-b,k-c
    den = dx*tz-tx*dz
    if den:
        gx = round(4096*(dz*ty-dy*tz)/den)
        gz = round(4096*(dy*tx-dx*ty)/den)
        if max(abs(gx),abs(gz))<32768:
            return origin,gx,gz
    return mean,0,0


def pack(cells, records, plane_data=b''):
    # Only occupied cells get a 4x4 subgrid. Offset zero points to a
    # shared empty entry. Each list preserves the original tie order.
    directory = []
    words = [0] * 17
    for cell, indices in enumerate(cells):
        if not indices:
            directory.append(0)
            continue
        base = len(words)
        directory.append(base)
        words.extend([0]*17)
        origin_x = cell % 101 * 512
        origin_z = cell // 101 * 512
        bins = [[] for _ in range(16)]
        for index in indices:
            left,right,x,z,dz,*_ = records[index]
            for row in range(4):
                first = max(origin_z+128*row-z,min(0,dz))
                last = min(origin_z+128*row+127-z,max(0,dz))
                if first > last:
                    continue
                lo = x + (min(first*left,last*left) >> 16)
                hi = x + (max(first*right,last*right) >> 16)
                for col in range(max(0,(lo-origin_x)//128),min(4,(hi-origin_x)//128+1)):
                    bins[row*4+col].append(index)
        for i, bucket in enumerate(bins):
            words[base+i] = len(words)-base
            words.extend(bucket)
        words[base+16] = len(words)-base
    # The spare directory word is zero in legacy maps without planes.
    directory.append(len(plane_data)//8)
    prefix = struct.pack("<10202I",*directory)
    if len(words) % 2:
        words.append(0)
    data = prefix + struct.pack(f"<{len(words)}H", *words) + plane_data
    return struct.pack("<I",4+len(data)) + data + b"".join(PACKED.pack(*r) for r in records)


if __name__ == "__main__":
    for track in sorted(LEVELS.glob("*/*.srf")):
        cells, records = resolve(track)
        print(track.stem, len(records), len(pack(cells,records)))

def reference_at(cells, records, x, y, z, *, placement=False):
    if not (0 <= x < 51712 and 0 <= z < 51712):
        return -1
    hits = []
    for i in cells[(z//512)*101+x//512]:
        a,b,sx,sz,h,sy,kind,segment = records[i]
        row = z-sz
        if min(0,h) <= row <= max(0,h) and a*row >> 16 <= x-sx <= b*row >> 16:
            diff = sy-y
            hits.append((40 <= kind <= 79, -diff if diff < 0 else diff*diff, kind,segment))
    if not hits: return -1
    _,_,kind,segment=min(hits,key=lambda hit: hit[:2])
    if placement:
        return segment&2047 if 0<=kind<30 and 0<=segment<65535 else -1
    return kind


def probes(cells, records):
    """Sample span interiors and overlaps before packing, in PC world units."""
    import random
    rng = random.Random(1997)
    result = [(-1,0,0,-1), (0,0,0,-1), (51712,0,51712,-1)]
    candidates = records.copy()
    rng.shuffle(candidates)
    candidates.sort(key=lambda r: not (0 <= r[6] < 30))
    for left,right,x,z,dz,y,material,_ in candidates:
        if len(result) == 256:
            break
        if len(result) >= 160 and material < 30:
            continue
        t = int(dz/2)
        x += ((left*t >> 16) + (right*t >> 16)) // 2
        z += t
        if not (0 <= x < 51712 and 0 <= z < 51712):
            continue
        winner = reference_at(cells,records,x,y,z)
        if winner >= 0:
            result.append((x,y,z,winner))
    if len(result) != 256:
        raise ValueError("Insufficient surface probes")
    return result
