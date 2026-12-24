"""Build the CPU driver's line and its compact OBJ atlas from local game data."""
from bisect import bisect_right
from math import atan2, cos, hypot, pi, sin, tau
import struct

from surfaces import reference_at


def opponents(atlas, angles):
    """Fit the two small chassis in a 32x32 OBJ with their original palette."""
    frames = bytearray()
    for model in (7,0):
        for angle in range(angles):
            base = (model*angles+angle)*4096
            def color(x,y):
                x = 12+(10*x+5)//8
                y = 12+(10*y+5)//8
                return atlas[base+(y//8)*512+(x//8)*64+(y%8)*8+x%8]
            for row in range(0,32,8):
                for col in range(0,32,8):
                    for y in range(row,row+8):
                        for x in range(col,col+8):
                            ink = color(x,y)
                            if not ink and x and y and color(x-1,y-1):
                                ink = 230
                            frames.append(ink)
    return frames


def racing_line(start, course, cells, records, branch=None):
    points = list(struct.iter_unpack("<ihhhBB",course[1216:]))
    count = len(points)
    # Round off the corners through the same waypoint centres the game
    # uses for progress. Keep jumps straight between their two ramps.
    samples, lengths = [], [0.]
    for i,a in enumerate(points):
        b = points[(i+1)%count]
        before,after = points[i-1],points[(i+2)%count]
        jump = a[5]&128
        for step in range(32):
            t = step/32
            k = t*(1-t)*.5
            xyz = [a[j]*(1-t)+b[j]*t for j in (1,2,3)]
            if not jump:
                for j in (1,3):
                    xyz[j-1] += k*((1-t)*(2*a[j]-b[j]-before[j])+t*(2*b[j]-a[j]-after[j]))
            if samples:
                lengths.append(lengths[-1]+hypot(xyz[0]-samples[-1][0],xyz[2]-samples[-1][2]))
            samples.append((*xyz,i,t))
    samples.append(samples[0])
    lengths.append(lengths[-1]+hypot(samples[-2][0],samples[-2][2]))
    total = lengths[-1]
    n = round(total/32)
    def sample(s):
        s %= total
        i = bisect_right(lengths,s)-1
        t = (s-lengths[i])/(lengths[i+1]-lengths[i])
        return tuple(a+(b-a)*t for a,b in zip(samples[i][:3],samples[i+1][:3]))
    def heading(s):
        x,_,z = sample(s-50)
        u,_,v = sample(s+50)
        return atan2(v-z,u-x)
    # The lap is credited at entry to piece zero, before its centre.
    # Measure that offset on the final approach in the SRF data.
    finish = 0
    for d in range(1,201):
        x,h,z = sample(-d)
        gx,gz = start[0]+round(x),start[2]+round(z)
        hits = []
        for j in cells[(gz//512)*101+gx//512]:
            l,r,u,v,dz,y,m,seg = records[j]
            a = gz-v
            if (m<30 and min(0,dz)<=a<=max(0,dz) and a*l>>16<=gx-u<=a*r>>16):
                hits.append((abs(y-h),seg&2047))
        if hits and min(hits)[1]==count-1:
            break
        finish=d
    finish = min(192,finish)
    nodes = []
    if branch:
        first,last,steps=branch
        begin=lengths[first*32]
        span=lengths[last*32]-begin
        n=steps+1
    for j in range(n):
        s = begin+j*span/steps if branch else j*total/n-finish
        x,h,z = map(round,sample(s))
        angle = heading(s)
        _,_,_,piece,t = samples[bisect_right(lengths,s%total)-1]
        jump = points[piece][5]&128
        # Probe both sides to leave room for passing while avoiding walls.
        lanes = []
        for offset in range(-128,129,16):
            u,v = round(x-sin(angle)*offset),round(z+cos(angle)*offset)
            if jump or 0<=reference_at(cells,records,start[0]+u,h+50,start[2]+v)<30:
                lanes.append(offset)
        if not lanes:
            lanes = [0]
        safe = min(lanes,key=abs)
        lo=hi=safe
        while lo-16 in lanes:
            lo-=16
        while hi+16 in lanes:
            hi+=16
        if hi-lo>=48:
            lo+=16
            hi-=16
        turns = [abs((heading(s+d)-angle+pi)%tau-pi) for d in (-100,160,320)]
        speed = max(45,115-68*max(turns))
        if jump:
            speed = max(speed,98)
        lift = round(19*4*t*(1-t)) if jump else 0
        near = (piece+(t>=.5))%count
        nodes.append([x,h,z,round(angle*1024/tau)&1023,near,round(speed),lo,hi,lift])
    # Speed in km/h. Limit changes in both directions around the loop.
    for j in (range(n-2,-1,-1) if branch else range(2*n-1,-1,-1)):
        a,b = nodes[j%n],nodes[(j+1)%n]
        a[5]=min(a[5],b[5]+7)
    for j in (range(1,n) if branch else range(2*n)):
        a,b = nodes[j%n],nodes[(j-1)%n]
        a[5]=min(a[5],b[5]+4)
    if branch:
        return nodes,round(4096*32*steps/span)
    header = struct.pack("<II",n,(200-finish)*256)
    return header+b"".join(struct.pack("<hhhHHBbbB",*row) for row in nodes)
