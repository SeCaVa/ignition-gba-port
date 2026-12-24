"""Close open terrain joins in the conversion step, behind the source mesh."""
from collections import defaultdict
from itertools import product
from struct import iter_unpack


# Three open wall tops visible at full chase-camera distance. Identify the
# actual edges by stage-local positions so reordering faces is safe.
# Each return reuses the first 12 rows of the corresponding facade texture.
CORNICES = {
    ("Japan", 5, (-1221,-842,-6308), (-1523,-842,-6316)),
    ("Carib", 6, (7103,-318,-10166), (6800,-319,-10166)),
    ("Carib", 6, (7406,-318,-10166), (7103,-318,-10166)),
}


def nearby(bins, a, b, margin):
    ranges = (range((min(x,y)-margin)//256, (max(x,y)+margin)//256+1)
              for x,y in zip(a,b))
    for cell in product(*ranges):
        yield from bins.get(cell, ())


def junctions(a, b, other, vertices, bins, neighbors):
    """Match the long side of a T-junction to points on its opposite side."""
    start, end = vertices[a], vertices[b]
    ab = [y-x for x,y in zip(start,end)]
    length2 = sum(v*v for v in ab)
    if length2 < 64**2:
        return
    for m,n in nearby(bins, start, end, 12):
        if m in (a,b,other):
            continue
        am = [y-x for x,y in zip(start,vertices[m])]
        t = sum(x*y for x,y in zip(ab,am))/length2
        if not .05 <= t <= .95:
            continue
        # The models are quantized and separate objects need not agree
        # exactly. Bound both relative and absolute world-space error.
        error2 = sum((x-t*y)**2 for x,y in zip(am,ab))
        if error2 > min(12**2, length2*.05**2):
            continue
        if m not in neighbors[a] or m not in neighbors[b]:
            # Without two shared endpoints, require opposite winding
            # and an angle within about 11 degrees of the long edge.
            nm = [y-x for x,y in zip(vertices[n],vertices[m])]
            dot = sum(x*y for x,y in zip(ab,nm))
            if dot <= 0 or dot*dot < .965*length2*sum(v*v for v in nm):
                continue
        yield t,m


def backing(name, packed, lookup, materials):
    """Yield page and three (vertex, u, v) tuples for each new backing face."""
    vertices = list(lookup)
    sides = defaultdict(list)
    opaque = {}
    for i,record in enumerate(iter_unpack("<9HBB",packed)):
        if record[-1]:
            continue  # Preserve holes in keyed textures and shade maps.
        tri = (record[:3],record[3:6],record[6:9])
        opaque[i] = tri, record[-2]
        for j in range(3):
            sides[tri[j][0],tri[(j+1)%3][0]].append((i,j))

    # Cancel shared sides even at a junction with more than two faces.
    edges = {(a,b): refs[-1] for (a,b),refs in sides.items()
             if len(refs) > len(sides.get((b,a),()))}
    neighbors = defaultdict(set)
    bins = defaultdict(list)
    for a,b in edges:
        neighbors[a].add(b)
        neighbors[b].add(a)
        bins[tuple(x//256 for x in vertices[a])].append((a,b))

    def extend(corner):
        index,u,v = corner
        x,y,z = vertices[index]
        new = lookup.setdefault((x,y,z+64),len(lookup))
        return new,u,v+12*256

    patches = defaultdict(list)
    for (a,b),(i,j) in edges.items():
        tri,page = opaque[i]
        p,q,r = tri[j],tri[(j+1)%3],tri[(j+2)%3]
        if patches[i]:
            continue
        cuts = sorted(set(junctions(a,b,r[0],vertices,bins,neighbors)))
        if cuts:
            # Interpolate UVs along the existing edge. Keep its original
            # triangle intact, so the road's texture and sorting stay put.
            chain = [(m,round(p[1]+t*(q[1]-p[1])),round(p[2]+t*(q[2]-p[2])))
                     for t,m in cuts]
            chain.append(q)
            patches[i].extend((p,u,v) for u,v in zip(chain,chain[1:]))

    for i,(tri,page) in opaque.items():
        _,q,p = tri
        if (name,page,vertices[p[0]],vertices[q[0]]) in CORNICES:
            u,v = extend(p),extend(q)
            patches[i].extend(((p,q,u),(q,v,u)))

    # Parallel sides separated by a few world units can round to different
    # pixel rows. Bridge both ends, visiting each pair only once.
    for (a,b),(i,j) in edges.items():
        start,end = vertices[a],vertices[b]
        if max(abs(x-y) for x,y in zip(start,end)) < 40:
            continue
        tri,_ = opaque[i]
        p,q,r = tri[j],tri[(j+1)%3],tri[(j+2)%3]
        for n,m in nearby(bins,end,end,3):
            if i >= edges[n,m][0] or n in (a,b,r[0]) or m in (a,b,r[0]):
                continue
            if max(abs(x-y) for x,y in zip(start+end,vertices[m]+vertices[n])) <= 3:
                u,v = (m,*p[1:]),(n,*q[1:])
                patches[i].extend(((p,u,q),(q,u,v)))

    vertices = list(lookup)
    for i in sorted(patches):
        _,page = opaque[i]
        for tri in patches[i]:
            if name == "Carib":
                # Keep the open bridge girders and upright supports clear.
                if materials[i] == 90:
                    continue
                xs,ys,zs = zip(*(vertices[p[0]] for p in tri))
                if max(max(xs)-min(xs),max(zs)-min(zs)) < max(64,max(ys)-min(ys)):
                    continue
            yield page,tri
