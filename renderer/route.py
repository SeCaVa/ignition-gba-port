"""Race route reconstructed from road mesh centres (Ignition 0x416250)."""
import math
import struct


def centre(obj):
    _,origin,verts,faces = obj
    for allowed in (set(range(5)) | {6}, set(range(10)), None):
        points = [verts[v] for face in faces
                  if allowed is None or (face[0]>>16 < 40 and (face[0]>>16)%10 in allowed)
                  for v in face[1:4]]
        if points:
            return tuple(int(base+sum(values)/len(values))
                         for base,values in zip(origin,zip(*points)))
    return origin


def order(objects):
    points = {i:centre(obj) for i,obj in enumerate(objects) if obj[0]<10 and obj[0]!=8}
    remaining = set(points)
    def take(kind):
        i, = [i for i in remaining if objects[i][0]==kind]
        remaining.remove(i)
        return i

    def nearest(i, kinds):
        x,y,z = points[i]
        def distance(j):
            a,b,c = points[j]
            return (a-x)**2 + 4*(b-y)**2 + (c-z)**2, j
        return min((j for j in remaining if objects[j][0] in kinds),key=distance)

    path = [take(0),take(1)]
    forks = []
    while remaining:
        current = path[-1]
        if objects[current][0]==3:
            branches = []
            for kind in (4,5):
                branch = [current]
                while True:
                    piece = nearest(branch[-1],(kind,6))
                    if objects[piece][0]==6:
                        break
                    branch.append(piece)
                    remaining.remove(piece)
                branch.append(piece)
                branches.append(branch)
            main,alternate = branches
            if main[-1]!=alternate[-1]:
                raise ValueError("Branches fail to meet")
            forks.append((len(path)-1,main,alternate))
            path.extend(main[1:])
            remaining.remove(main[-1])
        else:
            kinds = (7,) if objects[current][0]==7 and objects[path[-2]][0]!=7 else (2,3,7,9)
            piece = nearest(current,kinds)
            remaining.remove(piece)
            path.append(piece)
    progress = {piece:i for i,piece in enumerate(path)}
    for index,main,alternate in forks:
        for i,piece in enumerate(alternate[1:-1],1):
            progress[piece] = index + round(i*(len(main)-1)/(len(alternate)-1))
    return points,path,forks,progress


def route(objects,hints=None,alternatives=None):
    points,path,forks,progress = order(objects)
    # The surface file addresses the scene's placement pool, roads first.
    pool = sorted(range(len(objects)),key=lambda i:objects[i][0]>=100)
    # Forks share progress but can carry different warnings. Preserve the
    # actual placement's hint in the top five bits of its surface segment.
    if hints is None:
        hints = bytes(len(objects))
    if len(path)>2048 or len(hints)!=len(objects) or max(hints)>16:
        raise ValueError("Invalid route or warning index")
    segments = [(hints[i]<<11) | progress[i] if i in progress else 65535 for i in pool]
    x0,y0,z0 = points[path[0]]
    x1,_,z1 = points[path[1]]
    angle = math.atan2(z1-z0,x1-x0)
    grid = (25600+x0,-y0,25600+z0,round(-200*math.cos(angle)),
            round(-200*math.sin(angle)),round(angle*2**20))
    xs,_,zs = zip(*points.values())
    scale = min(35/(max(xs)-min(xs)),26/(max(zs)-min(zs)))
    cx,cz = (min(xs)+max(xs))/2,(min(zs)+max(zs))/2
    def pixel(i):
        x,_,z = points[i]
        return round(19+(x-cx)*scale),round(14+(z-cz)*scale)
    mask = [0]*40*30
    for branch in [path+[path[0]]] + [alt for _,_,alt in forks]:
        for a,b in zip(branch,branch[1:]):
            x,z = pixel(a)
            u,v = pixel(b)
            n = max(abs(u-x),abs(v-z),1)
            for i in range(n+1):
                px,pz = x+round((u-x)*i/n),z+round((v-z)*i/n)
                mask[40*pz+px] = 1
    waypoints = bytearray()
    for i,piece in enumerate(path):
        x,y,z = points[piece]
        u,_,v = points[path[(i+1)%len(path)]]
        heading = math.atan2(v-z,u-x)
        waypoints.extend(struct.pack("<ihhhBB",round(heading*2**20),
                         x-x0,-y,z-z0,*pixel(piece)))
    # Keep a distinct ID for each alternate PLC placement. Its position on
    # the lap is still the progress of the corresponding main road section.
    # This avoids directing the car to the other deck for jumps or rescues.
    if alternatives is not None:
        if len(path)>256:
            raise ValueError("Main route exceeds the CD branch encoding")
        placement = {obj:n for n,obj in enumerate(pool)}
        for _,_,alt in forks:
            records = bytearray()
            for a,b in zip(alt[1:-1],alt[2:]):
                x,y,z = points[a]
                u,_,v = points[b]
                heading = math.atan2(v-z,u-x)
                # The map itself is baked above. In alternate waypoints
                # we store the lap position in place of its map column.
                # Low seven bits of map_z link the last point back to
                # the main road. Interior links use the following record.
                merge = progress[b]-progress[a] if b==alt[-1] else 0
                if not 0<=merge<128 or (b==alt[-1] and not merge):
                    raise ValueError("Invalid alternate route merge")
                records.extend(struct.pack("<ihhhBB",round(heading*2**20),
                               x-x0,-y,z-z0,progress[a],merge))
            alternatives.append(([placement[a] for a in alt[1:-1]],records))
    header = struct.pack("<4i",len(path),round(cx-x0),round(cz-z0),round(scale*2**20))
    return grid,segments,header+bytes(mask)+waypoints
