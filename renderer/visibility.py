"""Build conservative, yaw-independent candidate lists for the chase camera."""
from math import ceil, hypot, isqrt
import struct


def camera_heights(start,records,gaps):
    # Low scene Y is high ground. For each camera cell, bound the lowest
    # possible Y of the car, including the lag of height += (h-height)/4.
    # A span can influence the current height from k ticks ago if it is
    # within the camera lead plus k steps. 64 units/tick allows >750 km/h.
    lead,step,ticks = 184,64,16
    reach = lead + step*ticks
    history = {}
    lowest = 32767
    for left,right,x,z,dz,height,material,_ in records:
        if not 0 <= material < 80:  # move() rejects these surfaces
            continue
        x -= 25600 + start[0]
        z -= 25600 + start[2]
        y = -height-start[1]
        lowest = min(lowest,y)
        x0 = x + min(0,dz*left >> 16)
        x1 = x + max(0,dz*right >> 16)
        z0,z1 = sorted((z,z+dz))
        for row in range((z0-reach)//512,(z1+reach)//512+1):
            gap_z = max(0,z0-(row+1)*512,row*512-z1)
            for col in range((x0-reach)//512,(x1+reach)//512+1):
                gap = max(gap_z,x0-(col+1)*512,col*512-x1)
                k = max(0,(gap-lead+step-1)//step)
                if k >= ticks:
                    continue
                key = row,col
                if key not in history:
                    history[key] = [32767]*ticks
                history[key][k] = min(history[key][k],y)

    floors = {}
    for (row,col),samples in history.items():
        if samples[0] == 32767 or not (-64 <= row < 64 and -64 <= col < 64):
            continue
        # A nearby span is also reachable at every longer time horizon.
        for k in range(1,ticks):
            samples[k] = min(samples[k],samples[k-1])
        y = lowest
        for h in reversed(samples):
            y = (3*y+h)//4
        floors[row,col] = y-8
    # A car flying over a lower crossing can be far above the surfaces
    # in the current cell. Include the approach, camera lead and landing.
    for x,z,u,v,height in gaps:
        for row in range((min(z,v)-640)//512,(max(z,v)+640)//512+1):
            for col in range((min(x,u)-640)//512,(max(x,u)+640)//512+1):
                key = row,col
                floors[key] = min(floors.get(key,32767), -height-start[1])
    return floors


def radius(y):
    # Invert the pitch matrix at the far screen edge, where V = -k*D.
    # All three resolutions have a horizontal half-angle with tangent
    # close to 80/204. Pad the limits for rounded projected coordinates.
    a,b = 205/256,154/256
    norm = a*a + b*b
    k = .273
    depth = max(160,(a*1120+norm*y)/(a-b*k))
    far_z = max(0,((b+a*k)*depth-b*1120)/norm)
    # At positive Z, depth is below 1776. The maximum distance
    # on this side of the frustum occurs at one of its endpoints.
    near = 640 if y <= 0 else 760
    # At any angle, depth <= 4096 and distance >= 640 give radius < 3460.
    # Pad the result for rounded rotation, projection and pixel coverage.
    return min(3460,max(near,ceil(hypot(.405*depth,far_z)))) + 16


def bounds(coords, aux, group=False):
    """Precompute the world-space part of the four frustum planes.

    The lateral plane includes a depth term. Expand the horizontal disc
    by sqrt(256**2 + 62**2) rounded up. Bounds always round outwards.
    """
    xs,ys,zs = zip(*coords)
    if len(coords)==3:
        x,z = round(sum(xs)/3),round(sum(zs)/3)
    else:
        x,z = (min(xs)+max(xs))//2,(min(zs)+max(zs))//2
    # Keep each vertex's altitude paired with its own horizontal radius.
    # Combining unrelated extrema would inflate tall bridge supports.
    radii = [(v,hypot(u-x,w-z)) for u,v,w in coords]
    front = ceil(max(209*y/164+r for y,r in radii))
    back = -ceil(max(-99*y/246+r for y,r in radii))
    side = ceil(max(82*y+265*r for y,r in radii)/32)
    # Triangles use the count slot to cheaply reject the near-plane test.
    limit = len(coords)//3 if group else -ceil(max(-205*y+154*(r+2) for y,r in radii)/32)
    return struct.pack("<6hi",x,z,front,back,side,limit,aux)


def fall_cells(start,records,margin=1700):
    """Cover camera positions outside the normal drivable SRF cells."""
    out={}
    for left,right,x,z,dz,h,m,_ in records:
        if not 10<=m<20:
            continue
        x-=25600+start[0]
        z-=25600+start[2]
        x0,x1=x+min(0,dz*left>>16),x+max(0,dz*right>>16)
        z0,z1=z+min(0,dz),z+max(0,dz)
        for row in range((z0-margin)//512,(z1+margin)//512+1):
            d=max(0,z0-(row+1)*512,row*512-z1)**2
            for col in range((x0-margin)//512,(x1+margin)//512+1):
                if d+max(0,x0-(col+1)*512,col*512-x1)**2>margin*margin:
                    continue
                key=row,col
                out[key]=min(out.get(key,32767),-h-start[1]-48)
    return out


def grid(start,records,faces,gaps=(),falls=False):
    # Consecutive triangles in an object often share the same walls or
    # road section. Keep their order, but reject whole groups at once.
    batches = []
    blocks = bytearray()
    i = 0
    while i < len(faces):
        x,y,z = faces[i][0]
        points = list(faces[i])
        for face in faces[i+1:i+10]:
            if any(abs(u-x)>460 or abs(v-y)>480 or abs(w-z)>460 for u,v,w in face):
                break
            points.extend(face)
        blocks.extend(bounds(points,i,group=True))
        batches.append(points)
        i += len(points)//3
    return aggregate(blocks, block_grid(start, records, batches, gaps,falls))


def union_bounds(children):
    """Enclose the old planes even after rotating and rounding the centres."""
    xs, zs, *_ = zip(*children)
    x = (max(xs) + min(xs)) // 2
    z = (max(zs) + min(zs)) // 2
    # Allow two units for the Q14 rotation and coordinate rounding.
    radii = [ceil(hypot(u-x, w-z)) + 2 for u, w, *_ in children]
    front = max(t[2] + r for t, r in zip(children, radii))
    back = min(t[3] - r for t, r in zip(children, radii))
    side = max(t[4] + (265*r + 31)//32 for t, r in zip(children, radii))
    return x, z, front, back, side, len(children), children[0][-1]


def aggregate(blocks, cells, limit=10, span=980):
    """Group adjacent single-face blocks after each cell has its candidate list.

    A singleton has the same planes as its triangle. Each merged group
    preserves the exact face tests, their order and the cell's membership.
    Reuse a merged record if another cell contains the same run.
    """
    record = struct.Struct("<6hi")
    table = list(record.iter_unpack(blocks))
    merged = {}
    offsets = [0]
    indices = []
    for cell in cells:
        i = 0
        while i < len(cell):
            first = cell[i]
            x, z, _, _, _, count, _ = table[first]
            length = 1
            if count == 1:
                while (length < limit and i+length < len(cell)
                       and cell[i+length] == first+length):
                    u, w, _, _, _, n, _ = table[first+length]
                    if n != 1 or abs(u-x) > span or abs(w-z) > span:
                        break
                    length += 1
            if length == 1:
                indices.append(first)
            else:
                key = first, length
                if key not in merged:
                    merged[key] = len(blocks) // record.size
                    blocks.extend(record.pack(*union_bounds(table[first:first+length])))
                indices.append(merged[key])
            i += length
        offsets.append(len(indices))
    return {"blocks": blocks,
            "offsets": struct.pack(f"<{len(offsets)}I", *offsets),
            "indices": struct.pack(f"<{len(indices)}H", *indices)}


def block_grid(start,records,faces,gaps,falls=False):
    floors = camera_heights(start,records,gaps)
    if falls:
        # Keep the normal driving lists unchanged. Use open-deck
        # approach heights for extra cells over the ravines.
        for cell,h in fall_cells(start,records).items():
            floors.setdefault(cell,h)
    lowest = min(floors.values())
    cells = [[] for _ in range(128*128)]
    # Cache the bound for each integral height difference in this stage.
    min_y = min(y for face in faces for _,y,_ in face) - max(floors.values())
    max_y = max(y for face in faces for _,y,_ in face) - lowest
    radii = [radius(y)**2 for y in range(min_y,max_y+1)]
    for i,coords in enumerate(faces):
        xs,ys,zs = zip(*coords)
        y = max(ys)
        x0,x1 = min(xs),max(xs)
        z0,z1 = min(zs),max(zs)
        reach = isqrt(radii[y-lowest-min_y])
        # Test the shortest distance between the triangle's bounding
        # rectangle and the whole camera cell, including crossing edges.
        for row in range((z0-reach)//512,(z1+reach)//512+1):
            dz2 = max(0,z0-(row+1)*512,row*512-z1)**2
            for col in range((x0-reach)//512,(x1+reach)//512+1):
                floor = floors.get((row,col))
                if floor is None:
                    continue
                dx2 = max(0,x0-(col+1)*512,col*512-x1)**2
                if dx2+dz2 <= radii[y-floor-min_y]:
                    cells[(row+64)*128+col+64].append(i)
    return cells
