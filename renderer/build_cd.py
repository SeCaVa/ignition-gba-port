"""Convert the supplied multi-BIN CD and the installed .POS tracks for GBA."""
import subprocess
import argparse
import os
from pathlib import Path
import math
import re
import shutil
import struct
import sys
import warnings
with warnings.catch_warnings():
    warnings.simplefilter("ignore",DeprecationWarning)
    import audioop
import numpy as np
from lz4 import block
from build_scene import (check, HERE, ROOT, LEVELS, Reel, meshes, centre, route,
                         surfaces, read_hints, mark_jumps, scene, triangle, prepare)
import pc_pace
from race_assets import compact_cars, compact_clock, compact_position, compact_start
from bridges import replay_assets
from opening_assets import sample

HZ=8192
# PC track order is Canada, USA, Carib, Brazil, Austria, Iceland, Japan.
CD=(6,5,2,4,6,7,3)
STEPS=(7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,
       80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,
       544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,
       2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,
       11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767)


def ima_table():
    out=bytearray()
    for i,step in enumerate(STEPS):
        for code in range(16):
            delta=step>>3
            if code&4: delta+=step
            if code&2: delta+=step>>1
            if code&1: delta+=step>>2
            idx=min(88,max(0,i+(-1,-1,-1,-1,2,4,6,8)[code&7]))
            out.extend(struct.pack("<i",((-delta if code&8 else delta)<<11)+16*idx))
    return out


def resample(values,hz):
    # Windowed sinc anti-aliasing before decimation to the hardware timer rate.
    values=np.asarray(values,dtype=np.float32)
    k=np.arange(-40,41)
    taps=np.sinc(k*(.88*HZ/hz))*np.blackman(len(k))
    filtered=np.convolve(values,(taps/taps.sum()).astype("f"),"same")
    t=np.arange(int(len(filtered)*HZ/hz))*(hz/HZ)
    i=t.astype(np.int32)
    return filtered[i]+(filtered[np.minimum(i+1,len(filtered)-1)]-filtered[i])*(t-i)


def disc():
    cue=next(ROOT.glob("*.cue"))
    num=0
    paths={}
    for line in cue.read_text(encoding="utf-8-sig").splitlines():
        if m:=re.match(r'\s*FILE\s+"([^"]+)"\s+BINARY',line,re.I):
            path=cue.parent/m[1]
        if m:=re.match(r'\s*TRACK\s+(\d+)\s+(\w+)',line,re.I):
            num=int(m[1]) if m[2].upper()=="AUDIO" else 0
        if num and (m:=re.match(r'\s*INDEX 01 (\d+):(\d+):(\d+)',line)):
            mm,ss,ff=map(int,m.groups())
            paths[num]=(path,2352*((mm*60+ss)*75+ff))
    if sorted(paths)!=list(range(2,9)):
        raise ValueError("Expected audio tracks 02 to 08 in the original CUE")
    output=bytearray()
    for n,(path,start) in sorted(paths.items()):
        raw=np.fromfile(path,dtype="<i2",offset=start)
        if len(raw)%1176: raise ValueError(path)
        # One file per track. The INDEX 00 pregap belongs to the new BIN.
        mono=resample(raw.reshape(-1,2).mean(axis=1,dtype="f"),44100)
        rms=math.sqrt(np.mean(mono**2))
        if not 100<rms<20000: raise ValueError(path)
        mono=np.rint(29000*np.tanh(mono*(7900/(29000*rms)))).astype("<i2")
        adpcm,_=audioop.lin2adpcm(mono.tobytes(),2,None)
        # Prove once per song that the ARM predictor never saturates.
        # Saturation would change all subsequent deltas in an unclamped loop.
        lo,hi=audioop.minmax(audioop.adpcm2lin(adpcm,2,None)[0],2)
        if lo<=-32768 or hi>=32767:
            raise ValueError(f"CD {n}: clipped ADPCM predictor")
        print(f"CD {n}: {len(mono)/HZ:.2f} s, {len(adpcm)} bytes",flush=True)
        yield adpcm


def compressed(items,dictionary=b"",level=9):
    items=list(items)
    off=bytearray()
    data=bytearray()
    for raw in items:
        if len(raw)>38400: raise ValueError("Decompression buffer overflow")
        packed=block.compress(raw,mode="high_compression",compression=level,store_size=False,dict=dictionary)
        if block.decompress(packed,uncompressed_size=len(raw),dict=dictionary)!=raw:
            raise ValueError("LZ4 mismatch")
        off.extend(struct.pack("<I",4*(len(items)+1)+len(data)))
        data.extend(packed)
    off.extend(struct.pack("<I",4*(len(items)+1)+len(data)))
    return off+data


def thumb_blocks(tiles):
    # 48 fixed-size reads per view, including the interrupt-time carousel.
    # Byte-for-byte sharing, no scratch RAM or history between views.
    if len(tiles)!=11*48*768: raise ValueError("Invalid garage tile bank")
    blocks={}
    indices=bytearray()
    for pos in range(0,len(tiles),16):
        tile=tiles[pos:pos+16]
        indices.extend(struct.pack("<H",blocks.setdefault(tile,len(blocks))))
    return indices+b"".join(blocks)


def thumb_bank(raw):
    # Both the canvas and the VBlank sprites read these same 8x8 tiles.
    a=np.frombuffer(raw,dtype=np.uint8,offset=1728).reshape(528,3,8,4,8)
    return raw[:1728]+thumb_blocks(a.transpose(0,1,3,2,4).tobytes())


def garage_bank(raw):
    """Keep the fixed frame once. The dictionary precedes output in GBA RAM."""
    views=np.frombuffer(raw,dtype=np.uint8).reshape(11*48,60,112)
    rect=np.s_[7:52,20:92]
    crops=[view[rect].tobytes() for view in views]
    base=views[0].copy()
    base[rect]=0
    dictionary=crops[0]
    bank=compressed(crops,dictionary,12)
    check_view=base.copy()
    for i,expected in enumerate(views):
        a,b=struct.unpack_from("<II",bank,i*4)
        pixels=block.decompress(bank[a:b],uncompressed_size=3240,dict=dictionary)
        check_view[rect]=np.frombuffer(pixels,dtype=np.uint8).reshape(45,72)
        if not np.array_equal(expected,check_view):
            raise ValueError(f"Garage frame {i} extends beyond the shared frame")
    return base.tobytes()+dictionary+bank


def menu_deltas(raw):
    """One LZ4 base and at most one sparse overlay per screen."""
    size=38400
    if len(raw)!=125*size: raise ValueError("Unexpected menu layout")
    pages=np.frombuffer(raw,dtype='u1').reshape(-1,size)
    roots=[]
    refs=bytearray()
    patches=bytearray()
    for i,page in enumerate(pages):
        best=len(block.compress(page,mode="high_compression",store_size=False))
        source=i
        patch=b""
        for j in roots:
            diff=np.flatnonzero(pages[j]!=page)
            if len(diff)+4>=best: continue
            if not len(diff):
                source,best,patch=j,0,b""
                break
            cuts=np.flatnonzero(np.diff(diff)>5)
            starts=diff[np.r_[0,cuts+1]]
            ends=diff[np.r_[cuts,len(diff)-1]]+1
            if (ends-starts).sum()+4*len(starts)>=best: continue
            data=b"".join(struct.pack("<HH",a,b-a)+page[a:b].tobytes() for a,b in zip(starts,ends))
            if len(data)<best:
                source,best,patch=j,len(data),data
        if source==i: roots.append(i)
        refs.extend(struct.pack("<II",roots.index(source),len(patches)))
        patches.extend(patch)
    refs.extend(struct.pack("<II",0,len(patches)))
    bank=compressed(pages[i].tobytes() for i in roots)
    for i,expected in enumerate(pages):
        root,pos,_,end=struct.unpack_from("<4I",refs,i*8)
        a,b=struct.unpack_from("<II",bank,root*4)
        result=bytearray(block.decompress(bytes(bank[a:b]),uncompressed_size=size))
        while pos<end:
            dest,n=struct.unpack_from("<HH",patches,pos)
            pos+=4
            result[dest:dest+n]=patches[pos:pos+n]
            pos+=n
        if pos!=end or result!=expected.tobytes():
            raise ValueError(f"Menu reconstruction failed at {i}")
    print("Menu bases",len(roots),"bytes",len(bank)+len(refs)+len(patches))
    return bank,dict(menu_index=refs,menu_delta=patches)


def film_blocks(raw):
    pos=0
    from opening_assets import FILM_FRAMES
    assert f"FILM_FRAMES={FILM_FRAMES}" in (HERE/"opening.h").read_text(encoding="utf-8")
    for _ in range(FILM_FRAMES):
        start=pos
        if raw[pos:pos+4]==b"\xff"*4: pos+=516
        while True:
            header=struct.unpack_from("<I",raw,pos)[0]
            pos+=4
            if not header: break
            pos+=4*(header>>16)
        yield raw[start:pos]
    assert pos==len(raw)


def footprint(verts,faces):
    """Integer X spans from the original ray test in race_zone_query."""
    xs,_,zs=zip(*verts)
    x,z=min(xs),min(zs)
    width,depth=max(xs)-x,max(zs)-z
    rows=[[] for _ in range(depth)]
    for face in faces:
        tri=[verts[i] for i in face[1:4]]
        crossings={}
        for (u,_,v),(b,_,c) in zip(tri,tri[-1:]+tri[:-1]):
            for h in range(min(v,c),max(v,c)):
                # C divides signed integers toward zero, starting at the
                # current vertex. Reversing the edge can move a pixel.
                t=(b-u)*(h-v)
                d=c-v
                dx=abs(t)//abs(d)
                col=u+(-dx if (t<0)!=(d<0) else dx)-x
                crossings.setdefault(h,[]).append(col)
        for h,pair in crossings.items():
            left,right=sorted(pair)
            if left<right:
                rows[h-z].append((left,right))
    # Most rows need just one range. Store left and length in one word.
    # Bit 31 redirects fragmented rows to a shared list within this mesh.
    table=[]
    extra=[]
    shared={}
    assert 0<width<32768 and 0<depth<65536
    for row in rows:
        merged=[]
        for left,right in sorted(row):
            if merged and left<=merged[-1][1]:
                merged[-1]=(merged[-1][0],max(merged[-1][1],right))
            else:
                merged.append((left,right))
        runs=tuple(left | ((right-left)<<16) for left,right in merged)
        if len(runs)<=1:
            table.append(runs[0] if runs else 0)
        else:
            if runs not in shared:
                assert depth+len(extra)<65536 and len(runs)<32768
                shared[runs]=0x80000000 | (len(runs)<<16) | (depth+len(extra))
                extra.extend(runs)
            table.append(shared[runs])
    return x,z,width,depth,struct.pack(f"<{depth+len(extra)}I",*table,*extra)


def suspension_tables(work):
    # No floating point or square roots in the ARM ground projection.
    def table(name,values):
        return ("static const int "+name+"[] __attribute__((section(\".tracks\"))) = {"+
                ",".join(map(str,values))+"};\n")
    # Keep every rasterizer reciprocal bit-exact. Only 1..16 need
    # more than 16 bits. Leave the shared scene cache unchanged.
    small=[0]+[round(2**20/i) for i in range(1,17)]
    large=[0]*17+[round(2**20/i) for i in range(17,1025)]
    (work/"inv16.h").write_text("static const int small_inv[]={"+",".join(map(str,small))+
        '};\nstatic const unsigned short large_inv[] __attribute__((section(".tracks")))={'+",".join(map(str,large))+"};\n")
    (work/"grade.h").write_text(
        table("angle_q20",[round(math.asin(min(.95,i/1024))*2**20) for i in range(974)])+
        table("span_recip",[0]+[round(2**20/i) for i in range(1,385)]))
    (work/"projection.h").write_text(
        table("slope_tan",[round(math.tan(i/2048)*2**20) for i in range(2570)])+
        table("slope_cos",[round(2**20/math.hypot(1,i/1024)) for i in range(4097)]))


def dial_masks(dials):
    """Flag the tiles in which each needle differs from the first one."""
    out=bytearray()
    for at in range(0,len(dials),2560):
        out+=struct.pack("<Q",sum(1<<t for t in range(40)
                                  if dials[at+64*t:at+64*t+64]!=dials[64*t:64*t+64]))
    return bytes(out)


def camera_path(objs,plc):
    """Pack 10-bit forward angle and PC slope (type bits 16..23)."""
    from route import order
    _,path,forks,_=order(objs)
    slopes=plc[10::20]
    def angle(a,b):
        x,_,z=objs[a][1]
        u,_,v=objs[b][1]
        return math.atan2(v-z,u-x)
    junction={alt[0]:angle(*alt[:2]) for _,_,alt in forks}
    def record(a,b):
        h=angle(a,b)
        if a in junction:
            h+=math.remainder(junction[a]-h,math.tau)/2
        slope=slopes[a]
        if slope>20: slope=0
        return struct.pack("<H",(round(h*1024/math.tau)&1023)|(slope<<10))
    main=b"".join(record(a,b) for a,b in zip(path,path[1:]+path[:1]))
    side=b"".join(record(a,b) for _,_,alt in forks for a,b in zip(alt[1:-1],alt[2:]))
    return main.ljust(512,b'\0'),side


def scenery(work):
    from route import order as road_order
    from opponent import racing_line
    detours=[]
    suspension_tables(work)
    audio=bytearray()
    paths=bytearray()
    vertices=bytearray()
    actors=bytearray()
    sources=bytearray()
    groups=bytearray()
    loose=bytearray()
    reel_slots,reel_keys=bytearray(),bytearray()
    secondary=bytearray()
    camera_main,camera_side=bytearray(),bytearray()
    boxes=bytearray()
    for model,_,verts,_ in sorted(meshes(ROOT/"CARS/Cars")):
        if model%10: continue
        x,_,z=zip(*verts)
        boxes.extend(struct.pack("<4b",*(round(q*1.1) for q in (min(x),max(x),min(z),max(z)))))
    assert len(boxes)==44
    zones,solids,cells_map,roof,roof_offsets,radii=(bytearray() for _ in range(6))
    for stage,name in enumerate(LEVELS):
        base=ROOT/"LEVELS"/name/name
        objs=list(meshes(base))
        start=centre(next(obj for obj in objs if obj[0]==0))
        raw=base.with_suffix(".pos").read_bytes()
        index=struct.unpack_from(f"<{len(objs)}i",raw)
        # Race/world.c splits PLC types 150..199 from the immutable scenery.
        # Bake matching geometry once, never leave a copy behind on the road.
        props=[i for i,o in enumerate(objs) if 150<=o[0]<200]
        if len(props)>64 or any(index[i]!=-1 or objs[i][0] not in (150,152,153,154) for i in props):
            raise ValueError(f"{name}: unsupported roadside object")
        forks=[]
        grid,seg,course=route(objs,read_hints(base.with_suffix(".plc")),forks)
        main,side=camera_path(objs,base.with_suffix(".plc").read_bytes())
        camera_main.extend(main)
        camera_side.extend(side)
        first=256+len(secondary)//12
        for indices,_ in forks:
            for placement in indices:
                if first>=2047: raise ValueError("Too many branch waypoints")
                seg[placement]=(seg[placement]&~2047)|first
                first+=1
        planes={}
        cells,records=surfaces.resolve(base.with_suffix(".srf"),seg,planes)
        # Rebuild even with --reuse. The cache uses main-lap progress for
        # both roads and must remain usable by the earlier ROM editions.
        (work/f"stage{stage}_track.bin").write_bytes(surfaces.pack_contacts(cells,records,planes))
        _,gaps=mark_jumps(grid,course,cells,records)
        primary=list(struct.iter_unpack("<hhhHHBbbB",(work/f"stage{stage}_line.bin").read_bytes()[8:]))
        # Three transverse SRF probes in the six spare bits of each heading.
        # Material indices recur every ten entries in IGN_WIN 4972d0.
        def surface_heading(p):
            x,h,z,a=p[:4]
            angle=(a&1023)*math.tau/1024
            bits=a&1023
            for shift,d in ((10,-48),(12,0),(14,48)):
                m=surfaces.reference_at(cells,records,grid[0]+x-round(math.sin(angle)*d),
                                        h+50,grid[2]+z+round(math.cos(angle)*d))
                if 0<=m<30:
                    bits|=(0,1,0,0,2,2,2,0,0,3)[m%10]<<shift
            return bits
        line_path=work/f"stage{stage}_line.bin"
        line_data=bytearray(line_path.read_bytes())
        for j,p in enumerate(primary):
            struct.pack_into("<H",line_data,14+14*j,surface_heading(p))
        line_path.write_bytes(line_data)
        def centre_node(piece):
            x,h,z=struct.unpack_from("<hhh",course,1216+12*piece+4)
            return min((i for i,p in enumerate(primary) if p[4]==piece),
                       key=lambda i:(primary[i][0]-x)**2+(primary[i][2]-z)**2)
        for (_,path),(split,road,alt) in zip(forks,road_order(objs)[2],strict=True):
            marked,extra=mark_jumps(grid,course[:1216]+path,cells,records)
            first_key=256+len(secondary)//12
            secondary.extend(marked[1216:])
            gaps.extend(extra)
            end=split+len(road)-1
            a,b=centre_node(split),centre_node(end)
            mixed=course[:1216+12*(split+1)]+marked[1216:]+course[1216+12*end:]
            nodes,ratio=racing_line(grid,mixed,cells,records,(split,split+len(alt)-1,b-a))
            # Keep both ends identical to the shared road, including heading.
            nodes[0],nodes[-1]=list(primary[a]),list(primary[b])
            # Use the same lap IDs as the player's alternate waypoints.
            # A gap can expose another deck. In that case use the nearest
            # waypoint on this branch, never the road under the jump.
            progress=[split]+list(path[10::12])+[end]
            pieces=[split]
            for p in nodes[1:-1]:
                x,h,z=p[:3]
                key=surfaces.reference_at(cells,records,grid[0]+x,h+50,grid[2]+z,placement=True)
                k=key-first_key+1
                if key==split or key==end:
                    piece=key
                elif 0<k<len(progress)-1:
                    piece=progress[k]
                else:
                    piece=progress[p[4]-split]
                pieces.append(max(pieces[-1],piece))
            pieces.append(end)
            for p in nodes:
                p[3]=surface_heading(p)
            detours.append((stage,a,b,split,end,ratio,nodes,pieces))
        static=[o for i,o in enumerate(objs) if index[i]==-1 and i not in props]
        reel=Reel(objs)
        geometry=scene(name,static,records,gaps,falls=True,reel=reel)
        for k,v in geometry.items(): (work/f"stage{stage}_{k}.bin").write_bytes(v)
        world_path=work/f"stage{stage}_world.bin"
        world=bytearray(world_path.read_bytes())
        verts_static=list(struct.iter_unpack("<3h",(work/f"stage{stage}_vertices.bin").read_bytes()))
        roof_offsets.extend(struct.pack("<I",len(roof)//2))
        for u,v,r in struct.iter_unpack("<H4xH4xH6x",world):
            roof.extend(struct.pack("<h",min(verts_static[j&32767][1] for j in (u,v,r))))
        grid_cells=np.zeros((64,64),dtype="<u2")
        zone_count=0
        num_vertices=0
        first_actor=len(actors)//16
        first_voice=len(sources)//16
        samples={}
        loose.extend(struct.pack("<I",len(props)))
        order=[i for i in range(len(objs)) if i not in props]+props
        for i in order:
            kind,origin,verts,faces=objs[i]
            prop=150<=kind<200
            moving=index[i]!=-1
            sound=400<=kind<499
            if not prop and not sound and not (moving and kind<400 and len(faces)>2): continue
            if sound:
                number=kind-400
                if number not in samples:
                    file=next((base.parent/"Sound").glob(f"{number:02}_*"),None)
                    if not file: continue
                    # Original mono WAV and GF1 patches both use 11025 Hz.
                    wave=resample(np.frombuffer(sample(file),dtype="b"),11025)
                    if not 0<len(wave)<65536:
                        raise ValueError(f"Scenery loop outside 16.16 range: {file}")
                    wave-=np.mean(wave)
                    wave=np.clip(wave*85/max(1,np.percentile(abs(wave),99.8)),-96,96)
                    samples[number]=(len(audio),len(wave))
                    audio.extend(np.rint(wave).astype("i1").tobytes())
            if moving:
                p=4*(index[i]+i)
                count=struct.unpack_from("<I",raw,p)[0]
                keys=list(struct.iter_unpack("<6i",raw[p+8:p+8+24*count]))
            else:
                count=1
                keys=[(0,)*6]
            offset=len(paths)//12
            x0,y0,z0=keys[0][:3]
            for x,y,z,ax,ay,az in keys:
                loc=(origin[0]-start[0]+x-x0,origin[1]-start[1]-y+y0,origin[2]-start[2]+z-z0)
                paths.extend(struct.pack("<6h",*loc,*[round(a*1024/3600)%1024 for a in (ax,ay,az)]))
            if sound:
                sources.extend(struct.pack("<II4H",*samples[number],offset,count,number,i))
                continue
            radius=math.ceil(max(math.sqrt(x*x+y*y+z*z) for x,y,z in verts)*1.10)+4
            radii.extend(struct.pack("<H",radius))
            if 300<=kind<=304:
                # The PC checks the unrotated XZ faces at the moving origin.
                x,z,width,depth,bits=footprint(verts,faces)
                if zone_count>=16: raise ValueError(name)
                zones.extend(struct.pack("<IhhHHHH",len(solids)//4,x,z,width,depth,len(actors)//16,kind))
                solids.extend(bits)
                for j in range(count):
                    u,_,v=struct.unpack_from("<3h",paths,(offset+j)*12)
                    gx,gz=u+x+16384,v+z+16384
                    if min(gx,gz)<0 or max(gx+width,gz+depth)>32768: raise ValueError(name)
                    grid_cells[gz>>9:((gz+depth-1)>>9)+1,gx>>9:((gx+width-1)>>9)+1]|=1<<zone_count
                zone_count+=1
            first_face=len(world)//20
            roof.extend(struct.pack("<h",-32768)*len(faces))
            lookup={}
            for face in faces:
                if face[-1]*65536>=(work/f"stage{stage}_texture.bin").stat().st_size:
                    raise ValueError((name,i,face[-1]))
                tri=bytearray(triangle(verts,face,lookup,reel))
                for j in (0,6,12):
                    idx=struct.unpack_from("<H",tri,j)[0]+12288+num_vertices
                    struct.pack_into("<H",tri,j,idx)
                world.extend(tri)
            actors.extend(struct.pack("<8H",offset,count,len(vertices)//6,len(lookup),
                                      num_vertices,first_face,len(faces),kind if prop else i))
            num_vertices+=len(lookup)
            for v in lookup: vertices.extend(struct.pack("<3h",*v))
        if num_vertices>720 or len(world)>12288*20: raise ValueError(name)
        world_path.write_bytes(world)
        cells_map.extend(grid_cells.tobytes())
        # Cells as offsets into the texture: page, row, column.
        if len(reel.slots)>8 or any(65536*p>=(work/f"stage{stage}_texture.bin").stat().st_size for p,_,_ in reel.keys):
            raise ValueError((name,reel.slots))
        for first,count,home in reel.slots: reel_slots.extend(bytes((len(reel_keys)//4+first,count,home,0)))
        reel_slots.extend(bytes(4*(8-len(reel.slots))))
        for p,v,u in reel.keys: reel_keys.extend(struct.pack("<I",p<<16|v<<8|u))
        print(name,len(reel.slots),"moving textures",sum(q>=32 for q in world[18::20]),"faces")
        zones.extend(bytes((16-zone_count)*16))
        groups.extend(struct.pack("<4H",first_actor,len(actors)//16-first_actor-len(props),
                                  first_voice,len(sources)//16-first_voice))
        print(name,len(props),"props",len(actors)//16-first_actor-len(props),"actors",len(sources)//16-first_voice,"sources")
    assert len(camera_main)==7*512 and len(camera_side)*6==len(secondary)
    return dict(detours=detours,camera_tracks=camera_main+camera_side,side_points=secondary,prop_counts=loose,car_boxes=boxes,zones=zones,solids=solids,cells_map=cells_map,roof=roof,roof_offsets=roof_offsets,
                radii=radii,local_sound=audio,scenes=groups,motion=paths,actors=actors,
                actor_vertices=vertices,voices=sources,reel_slots=reel_slots,reel_keys=reel_keys)


def ai_orders(work,read):
    """IGN_WIN 4134e0. Compile main-road orders. Sight is evaluated per node."""
    plan=bytearray(7*256)
    for stage,name in enumerate(LEVELS):
        track=("Iceland","Canada","USA","Carib","Austria","Japan","Brazil").index(name)
        limits={}
        for k in range(8):
            addr=0x493880+32*track+4*k
            piece=read(addr,"<h")
            if piece!=-999:
                limits[piece]=read(addr+2,"<h")
        # The line follower uses only positive links. Negative keys name
        # the other fork and must never be treated as absolute values.
        data=(work/f"stage{stage}_line.bin").read_bytes()
        pieces={node[4] for node in struct.iter_unpack("<hhhHHBbbB",data[8:])}
        assert len(pieces)<=256 and pieces==set(range(len(pieces)))
        for i in pieces:
            limit=limits.get(i&~1,0)
            if limit and limit!=500:
                assert 40<=limit<=200
                plan[stage*256+i]=limit
            elif not (name=="Austria" and 40<i<54 or name=="Canada" and 90<i<102):
                plan[stage*256+i]=3 if limit else 1
    return plan


def middle_nodes(keys):
    # Node halfway through each piece. The run at the finish line wraps.
    n=len(keys)
    first=next((i for i in range(n) if keys[i]!=keys[i-1]),0)
    runs={}
    for i in range(first,first+n):
        runs.setdefault(keys[i%n],[]).append(i)
    return {k:v[len(v)//2]%n for k,v in runs.items()}


def pieces_ahead(steps,line,side=None,keys=None):
    # PC 4134e0. The six sight points are whole track pieces ahead. A side
    # road leads back to the first shared piece, then to the main one.
    main=[p[4]&255 for p in line]
    links=len(set(main))
    centres={k:line[i] for k,i in middle_nodes(main).items()}
    own={}
    if side:
        own={k:side[i] for k,i in middle_nodes(keys).items()}
        last=keys[-1]
    result=[]
    for key in keys if side else main:
        row=[]
        for d in steps:
            k=key+d
            if side and k<last:
                row.append(own.get(k,centres[last]))
                continue
            k%=links
            row.append(centres[k if k<links-3 else links-1])
        result.append(row)
    return result


def look_ahead(nodes,sight,loop=True):
    # PC 4134e0. Estimate visibility from the centre of the current lane.
    # Return the farthest visible point, bend penalty, climb and steering.
    n=len(nodes)
    result=[]
    for i,(p,ahead) in enumerate(zip(nodes,sight,strict=True)):
        if not loop and i==n-1:
            result.append((*result[-1][:3],0))
            continue
        for e in range(5,0,-1):
            dx,dz=ahead[e][0]-p[0],ahead[e][2]-p[2]
            for q in ahead[:e+1]:
                a=(q[3]&1023)*math.tau/1024
                projection=dx*math.cos(a)+dz*math.sin(a)
                cross=(q[0]-p[0])*dz-(q[2]-p[2])*dx
                if projection<=0 or not q[6]*projection<cross<q[7]*projection:
                    break
            else:
                break
        else:
            e=0
        count=min(e+1,5)
        bends=sum(math.remainder((b[3]-a[3])*math.tau/1024,math.tau)**2
                  for a,b in zip(ahead[:count],ahead[1:]))
        grip=(4.5,4,3.5,.01)[(p[3]>>12)&3]
        penalty=(.8+(8-grip)/8)*bends*2.6*1.6/count
        q=ahead[e]
        angle=math.atan2(q[2]-p[2],q[0]-p[0])
        aim=math.remainder(angle-(p[3]&1023)*math.tau/1024,math.tau)
        # 4134e0. Keep the signed steering demand separate from pace.
        steer=round(75*(1+.25*penalty)*aim)
        # Hold the wheels straight on the run-up and over the jump.
        near=[nodes[(i+d)%n if loop else min(i+d,n-1)][8] for d in range(11)]
        if any(near) or abs(steer)<7:
            steer=0
        result.append((e,penalty,q[1]-p[1],max(-100,min(100,steer))))
    return result


def wall_margins(work,nodes,stage):
    # Distance to a finite edge in its local frame. Round down and
    # leave room for Q14 tangent and endpoint quantization.
    raw=(work/f"stage{stage}_walls.bin").read_bytes()
    count=struct.unpack_from("<H",raw,10201*2)[0]
    edges=np.frombuffer(raw,offset=(10202+count)*2,dtype="<i2").reshape(-1,7)
    if not len(edges):
        return [255]*len(nodes)
    x,z,_,_,tx,tz,length=np.unique(edges,axis=0).astype(np.int64).T
    assert max(np.abs(tx).max(),np.abs(tz).max())<=16384
    result=[]
    for i in range(0,len(nodes),64):
        block=np.array(nodes[i:i+64],dtype=np.int64)
        dx=block[:,0,None]-x
        dz=block[:,2,None]-z
        u=(dx*tx+dz*tz)/16384
        v=(dz*tx-dx*tz)/16384
        end=np.maximum(0,np.maximum(-u,u-length))
        gap=np.sqrt((v*v+end*end).min(axis=1)).astype(np.int64)-1
        result.extend(gap.clip(0,255).tolist())
    return result


def jump_clearance(work,stage,nodes,out):
    """Conservative horizontal clearance for each 32-unit height band."""
    raw=(work/f"stage{stage}_walls.bin").read_bytes()
    count=struct.unpack_from("<H",raw,10201*2)[0]
    edges=np.frombuffer(raw,offset=(10202+count)*2,dtype="<i2").reshape(-1,7)
    x,z,h,grade,tx,tz,length=np.unique(edges,axis=0).astype(np.int64).T
    for i,node in enumerate(nodes):
        if not node[-1] and not (i and nodes[i-1][-1]): continue
        dx,dz=node[0]-x,node[2]-z
        u=(dx*tx+dz*tz)/16384
        v=(dz*tx-dx*tz)/16384
        excess=np.maximum(0,np.maximum(-u,u-length))
        distance=np.sqrt(v*v+excess*excess)
        # wall_response samples the grade at the centre projection.
        # Bound its variation over the entire 255-unit lookup radius.
        y=h+u*grade/1024-node[1]
        spread=125+np.abs(grade)*258/1024+2
        row=[]
        for lo in range(-256,768,32):
            possible=distance[(y+spread>=lo)&(y-spread<=lo+32)]
            row.append(max(0,int(possible.min(initial=258))-3))
        out.append((stage,i,row))


def air_throttle(work,read):
    from bisect import bisect_left
    # PC 4134e0. Bake the speed-independent part of the throttle request
    # along each sampled line. Heights here increase upwards, unlike PLC Y.
    # 4134e0: all eleven drivers use look * 800 = 400 for avoidance.
    params=(.9,.4,.6,.5,5.,.6)
    assert all(tuple(read(0x493960+72*i+8*j,"<d") for j in (0,2,3,5,6,7))==params
               for i in range(11))
    distances=[read(0x4937c8+2*i,"<h") for i in range(6)]
    orders=(work/"ai_plan.bin").read_bytes()
    # Temporary build data, never linked into the ROM. A secondary PLC
    # index is independent of the progress displayed on the main road.
    plc=(work/"side_plc.bin").read_bytes()
    starts=[]
    values=[]
    lines=[]
    retention=[]
    margins=[]
    jumps=[]
    def append(nodes,stage,loop,base=0,line=None):
        if loop: jump_clearance(work,stage,nodes,jumps)
        margins.extend(wall_margins(work,nodes,stage))
        sight=(pieces_ahead(distances,nodes) if loop else
               pieces_ahead(distances,line,nodes,list(plc[2*base:2*(base+len(nodes)):2])))
        for j,(node,(e,penalty,dh,_)) in enumerate(zip(nodes,look_ahead(nodes,sight,loop))):
            # 4134e0: steer += (avoid - steer) / (1 + penalty).
            retention.append(round(256*penalty/(1+penalty)))
            slope=math.sqrt(max(1,1+dh*.6*1.1/(40*distances[e])))
            piece=node[4]&255 if loop else plc[2*(base+j)]
            full=(orders[256*stage+piece] in (2,3) if loop else
                  plc[2*(base+j)+1])
            for scale in (1,.7,.4):
                k=((1+.9*scale)*.5+.3)*slope/(.4/(3*e+6)*6+1)/(1+.4*penalty)
                values.append(1 if full else min(1,k))
    for stage in range(len(LEVELS)):
        starts.append(len(values)//3)
        raw=(work/f"stage{stage}_line.bin").read_bytes()
        lines.append(list(struct.iter_unpack("<hhhHHBbbB",raw[8:])))
        append(lines[-1],stage,True)
    starts.append(len(values)//3)
    side=list(struct.iter_unpack("<hhhHHBbbB",(work/"side_line.bin").read_bytes()))
    assert len(plc)==2*len(side)
    forks=(work/"cpu_forks.bin").read_bytes()
    for i,(a,b,base,*_) in enumerate(struct.iter_unpack("<5H4B",forks)):
        if b:
            assert base==len(values)//3-starts[-1]
            append(side[base:base+b-a+1],i//3,False,base,lines[i//3])
    assert len(values)//3==starts[-1]+len(side)<65536
    # Store the rank of each factor. For a given km/h, binary search
    # only the twenty thresholds that actually change airborne RPM.
    factors=sorted(set(values))
    assert len(factors)<65536
    rank={k:i for i,k in enumerate(factors)}
    cuts=[]
    for v in range(157):
        r=(156-v)/156*.6*1.5+1
        cuts.extend(bisect_left(factors,p,key=lambda k:(k*r+(r-1)*.25)*100)
                    for p in range(81,101))
    # Two four-bit class masks per byte, measured in the PC race.
    codes=pc_pace.boost_mask()
    assert len(codes)==len(values)//3
    codes.append(0)
    packed=[a|(b<<4) for a,b in zip(codes[::2],codes[1::2])]
    boxes=[]
    for model,_,verts,_ in sorted(meshes(ROOT/"CARS/Cars")):
        if model%10: continue
        x,_,z=zip(*verts)
        boxes.append((min(x),max(x),min(z),max(z)))
    assert len(boxes)==11
    radii=[math.ceil(math.hypot(max(-a,b),max(-c,d))) for a,b,c,d in boxes]
    with (work/"air_throttle.h").open("w") as out:
        out.write('static const struct jump_zone { unsigned short stage,first,last,base; } jump_zones[] __attribute__((section(".tracks")))={\n')
        for j,(stage,index,_) in enumerate(jumps):
            if j and jumps[j-1][:2]==(stage,index-1): continue
            last=j
            while last+1<len(jumps) and jumps[last+1][:2]==(stage,index+last+1-j):
                last+=1
            out.write('{%d,%d,%d,%d},\n'%(stage,index,index+last-j,j))
        out.write('};\nstatic const uint8_t jump_gap[][32] __attribute__((section(".tracks")))={\n')
        for _,_,row in jumps: out.write('{'+','.join(map(str,row))+'},\n')
        out.write('};\n')
        out.write('static const uint8_t wall_radius[] __attribute__((section(".tracks")))={'+','.join(map(str,radii))+'};\n')
        out.write('static const int8_t wall_box[][4] __attribute__((section(".tracks")))={\n')
        for box in boxes:
            out.write('{%d,%d,%d,%d},\n'%box)
        out.write('};\n')
        assert len(retention)==len(values)//3 and max(retention)<256
        assert len(margins)==len(retention)
        for name,data in (("boost_window",packed),("bend_hold",retention),("wall_margin",margins)):
            out.write(f'static const uint8_t {name}[] __attribute__((section(".tracks")))={{\n')
            for i in range(0,len(data),32):
                out.write(','.join(map(str,data[i:i+32]))+',\n')
            out.write('};\n')
        pc_pace.headers(out,len(values)//3)
        for name,data in (("air_base",starts),("air_rank",[rank[k] for k in values]),
                          ("air_cut",cuts)):
            out.write(f'static const uint16_t {name}[] __attribute__((section(".tracks")))={{\n')
            for i in range(0,len(data),32):
                out.write(','.join(map(str,data[i:i+32]))+',\n')
            out.write('};\n')


def side_orders(read,detours):
    """Signed order of every side-road node, in side_line order."""
    orders=[]
    for stage,name in enumerate(LEVELS):
        track=("Iceland","Canada","USA","Carib","Austria","Japan","Brazil").index(name)
        limits={read(i,"<h"):read(i+2,"<h") for i in range(0x493880+32*track,0x4938a0+32*track,4)}
        for row in detours:
            if row[0]!=stage: continue
            nodes=row[6]
            for j,p in enumerate(nodes):
                order=limits.get((-p[4])&~1,0) if 0<j<len(nodes)-1 else 0
                orders.append(3 if order==500 else order or 1)
    return orders


def fork_tables(read,detours,codes,steps,work):
    # 4134e0, lane 1 follows PLC type 5. All eleven PC drivers share f20.
    assert all(read(0x493960+72*i+32,"<d")==.75 for i in range(11))
    table=bytearray()
    stream=bytearray()
    plc=bytearray()
    for stage,name in enumerate(LEVELS):
        track=("Iceland","Canada","USA","Carib","Austria","Japan","Brazil").index(name)
        rules=[(read(i,"<h"),read(i+2,"<h")) for i in range(0x4937d8+24*track,0x4937f0+24*track,6)]
        limits={read(i,"<h"):read(i+2,"<h") for i in range(0x493880+32*track,0x4938a0+32*track,4)}
        rows=[row for row in detours if row[0]==stage]
        line=list(struct.iter_unpack("<hhhHHBbbB",(work/f"stage{stage}_line.bin").read_bytes()[8:]))
        for split,(_,a,b,start,end,ratio,nodes,pieces) in enumerate(rows):
            # Retain the last choice until the next real decision marker.
            trigger,chance=max(pair for pair in rules if pair[0]<=start)
            # The drawn chance is not the share of cars that end up on the
            # side road: fast classes overshoot some turns.
            share=pc_pace.table["share"][stage][split].clip(0,255) if chance else [0]*4
            table.extend(struct.pack("<5H4B",a,b,len(stream)//14,ratio,trigger,*map(int,share)))
            sight=pieces_ahead(steps,line,nodes,[p[4] for p in nodes])
            steering=[r[3] for r in look_ahead(nodes,sight,False)]
            for j,p in enumerate(nodes):
                order=limits.get((-p[4])&~1,0) if 0<j<len(nodes)-1 else 0
                plc.extend((p[4],order==500))
                p[4]=pieces[j]
                assert 0<=p[4]<256
                p[4]|=(steering[j]&255)<<8
                p[5]=codes[len(stream)//14]
                stream.extend(struct.pack("<hhhHHBbbB",*p))
        table.extend(bytes(14*(3-len(rows))))
    (work/"side_plc.bin").write_bytes(plc)
    assert len(codes)==len(stream)//14
    return dict(cpu_forks=table,side_line=stream)


def driver_tables(read,work,detours):
    # Race/cars.c pick_ai_cars. With one human the reserve is always row[5].
    def ints(start,n):
        return [read(start+4*i,"<i") for i in range(n)]
    order=ints(0x4997e0,40)
    rank=ints(0x499a90,11)
    engine=ints(0x499880,44)
    assert sorted(rank)==list(range(11))
    roster=bytearray()
    for tier in range(4):
        row=order[tier*10:tier*10+10]
        for player in range(11):
            field=[player]+[car if car!=player else row[5] for car in row[:5]]
            assert len(set(field))==6 and max(field)<11
            roster.extend(field)
    # Replace the speed byte in the temporary CD build only. A single
    # 16-bit lookup now includes class, model, speed limit and boost flags.
    plan=ai_orders(work,read)
    steps=[read(0x4937c8+2*i,"<h") for i in range(6)]
    assert all(read(0x493960+72*i+48,"<d")==5 and
               read(0x493960+72*i+16,"<d")==.4 for i in range(11))
    lines=[bytearray((work/f"stage{stage}_line.bin").read_bytes()) for stage in range(len(LEVELS))]
    orders=[plan[stage*256+struct.unpack_from("<H",line,offset+8)[0]]
            for stage,line in enumerate(lines) for offset in range(8,len(line),14)]
    orders+=side_orders(read,detours)
    rows=np.concatenate([pc_pace.nodes(i)[:,:4] for i in (*range(len(LEVELS)),None)])
    assert len(rows)==len(orders)
    codes=pc_pace.Codes(rows,orders)
    code=iter(codes.lookup.tolist())
    for stage,line in enumerate(lines):
        file=work/f"stage{stage}_line.bin"
        nodes=list(struct.iter_unpack("<hhhHHBbbB",line[8:]))
        steering=[r[3] for r in look_ahead(nodes,pieces_ahead(steps,nodes))]
        for offset,aim in zip(range(8,len(line),14),steering):
            piece=struct.unpack_from("<H",line,offset+8)[0]
            assert piece<256
            line[offset+9]=aim&255
            line[offset+10]=next(code)
        file.write_bytes(line)
    forks=fork_tables(read,detours,list(code),steps,work)
    limits=bytearray()
    lateral=bytearray()
    assert read(0x492358+11*8,"<d")==1.3
    assert [read(0x4972d0+8*i,"<d") for i in range(30)]==[4.5,4,4.5,4.5,3.5,3.5,3.5,4.5,4.5,.01]*3
    for tier in range(4):
        gear=read(0x4929e8+tier*8,"<d")
        grip=read(0x492a08+tier*8,"<d")
        assert gear==grip==(1,1.15,1.3,1.3)[tier]
        for slot in rank:
            i=11*tier+slot
            curve=round(100*read(0x499930+8*i,"<d"))
            lateral.append(curve)
            for speeds,order in zip(codes.centres,codes.orders):
                pace=pc_pace.pace(speeds[tier],tier,slot)
                assert pace<0x4000
                if order>=40:
                    pace=min(pace,order*5501>>8)|0x4000
                elif order&1 or (order==2 and tier==0):
                    pace|=0x8000
                limits+=struct.pack("<H",pace)
            limits.extend(bytes(2*(256-len(codes.centres))))
    # The capped target alone cannot distinguish a slow bend from a
    # signed track limit, especially on the second PLC lane.
    caps=bytes(limit if limit>=40 else 0 for limit in codes.orders).ljust(256,b'\0')
    return dict(driver_order=roster,driver_pace=limits,driver_grip=lateral,ai_plan=plan,
                cpu_limits=caps,**forks)


def share_audio(directory,bank,stride):
    # Share byte-identical clips including their full PCM/DMA loop tails.
    # A local sound can have several emitters referencing the same offset.
    result=bytearray(directory)
    clips=[struct.unpack_from("<I",directory,j)[0] for j in range(0,len(result),stride)]
    offsets=sorted(set(clips+[len(bank)]))
    samples=bytearray()
    remap,seen={},{}
    for a,b in zip(offsets,offsets[1:]):
        raw=bytes(bank[a:b])
        if raw not in seen:
            seen[raw]=len(samples)
            samples.extend(raw)
        remap[a]=seen[raw]
        if samples[remap[a]:remap[a]+b-a]!=raw: raise ValueError("Invalid shared sound")
    for j,a in enumerate(clips):
        struct.pack_into("<I",result,j*stride,remap[a])
    return result,samples


def pack(work):
    if (not (work/"garage_slide.bin").exists() or
        (work/"garage_slide.bin").stat().st_size!=136*44+184*60+11*4096 or
        (work/"pc_thumbs.bin").stat().st_size!=1728+11*48*768):
        raise ValueError("Garage cache outdated. Run build_cd.py without --reuse.")
    from vehicles import car_views, car_zoom
    from route import order
    parts=sorted(meshes(ROOT/"CARS/Cars"))
    flips=b"".join(car_views([p for p in parts if p[0]//10==i],ROOT,LEVELS,24,flip=True,tumble=True)
                   for i in range(11))
    graphics=compact_cars(work,(work/"cars.bin").read_bytes(),
                          [car_zoom([p for p in parts if p[0]//10==i]) for i in range(11)],flips)
    graphics["flip_views"]=compressed(flips[i:i+4096] for i in range(0,len(flips),4096))
    # race_weather places the bolt relative to the PLC origin, not the
    # centre of its triangles. The rain zone spans 46..119 incl. in Canada.
    objs=list(meshes(ROOT/"LEVELS/Canada/Canada"))
    xyz,path,_,_=order(objs)
    x0,_,z0=xyz[path[0]]
    graphics["bolt_sites"]=b"".join(struct.pack("<hhh",x-x0,-y,z-z0)
        for _,(x,y,z),_,_ in (objs[q] for q in path[46:123]))
    graphics["dial_masks"]=dial_masks((work/"dials.bin").read_bytes())
    graphics.update(compact_clock(work))
    graphics.update(compact_position(work,ROOT,check.executable_reader()))
    graphics.update(compact_start(work,ROOT))
    from pursuit_assets import chase_assets
    graphics.update(chase_assets(work,ROOT))
    from pc_fx import pc_effects, smoke_sources, enforcer_lights
    graphics.update(enforcer_lights(work,ROOT,check.executable_reader()))
    graphics.update(smoke_sources(ROOT,LEVELS,meshes,centre))
    graphics.update(pc_effects(ROOT,check.executable_reader()))
    menu=work/"menu_pages.bin"
    bank,overlays=menu_deltas(menu.read_bytes())
    menu.write_bytes(bank)
    graphics.update(overlays)
    pack_results(work)
    garage=work/"garage_views.bin"
    garage.write_bytes(garage_bank(garage.read_bytes()))
    thumbs=work/"pc_thumbs.bin"
    thumbs.write_bytes(thumb_bank(thumbs.read_bytes()))
    for name,size in (("cars",4096),("shadows",512),("movie",0)):
        path=work/(name+".bin")
        raw=path.read_bytes()
        path.write_bytes(compressed((raw[j:j+size] for j in range(0,len(raw),size))
                                    if size else film_blocks(raw)))
    data=scenery(work)
    # Exact modulo for animated props, hazards and their positional sounds.
    periods={a[1] for a in struct.iter_unpack("<8H",data["actors"])}
    periods.update(v[3] for v in struct.iter_unpack("<II4H",data["voices"]))
    periods.update(e[1] for e in struct.iter_unpack("<4H",graphics["smoke_plc"]))
    data["motion_inv"]=b"".join(struct.pack("<I",0xffffffff//max(n,1))
                                for n in range(max(periods)+1))
    data.update(graphics)
    data.update(driver_tables(check.executable_reader(),work,data.pop("detours")))
    banks=bytearray()
    lengths=bytearray()
    for stream in disc():
        lengths.extend(struct.pack("<II",len(banks),len(stream)*2))
        banks.extend(stream)
    data.update(ima_steps=ima_table(),tracks=lengths,cd_audio=banks,stage_music=bytes(CD))
    from impact_assets import impact_assets
    data.update(impact_assets(work,ROOT,check.executable_reader()))
    from cue_assets import race_cues
    data["voices"],data["local_sound"],rain=race_cues(work,ROOT,data["voices"],data["local_sound"])
    (work/"rain_voice.h").write_text(f"enum {{ RAIN_VOICE={rain} }};\n")
    data["voices"],data["local_sound"]=share_audio(data["voices"],data["local_sound"],16)
    sounds=work/"sounds.bin"
    bank=work/"wave_bank.bin"
    directory,samples=share_audio(sounds.read_bytes(),bank.read_bytes(),12)
    sounds.write_bytes(directory)
    bank.write_bytes(samples)
    with (work/"level.s").open("a") as out:
        for name,value in data.items():
            (work/(name+".bin")).write_bytes(value)
            out.write(f'\n.balign 4\n.global {name}\n{name}: .incbin "{name}.bin"\n')
    read=check.executable_reader()
    points=tuple(read(0x492a28+4*i,"<i") for i in range(6))
    if points!=(10,7,5,3,2,1): raise ValueError(points)
    (work/"place_points.h").write_text("static const uint8_t place_points[6]={"+",".join(map(str,points))+"};\n")
    print("Data bytes",sum(p.stat().st_size for p in work.glob("*.bin")))


def wheel_bank(work):
    from vehicles import car_views
    parts=sorted(meshes(ROOT/"CARS/Cars"))
    def frames():
        for count,flip in ((64,False),(24,True)):
            for model in range(11):
                group=[p for p in parts if p[0]//10==model]
                assert [p[0]%10 for p in group[:5]]==list(range(5))
                data=car_views(group,ROOT,LEVELS,count,flip=flip,wheels=True,tumble=flip)
                for i in range(0,len(data),4096):
                    yield data[i:i+4096]
    return compressed(frames())

def pack_results(work):
    path=work/"ch_results.bin"
    raw=path.read_bytes()
    split=36096+13*2048
    solo=split+16*2048
    ending=solo+8*2048+2560
    assert len(raw)==ending+12*2048+256+3072
    path.write_bytes(compressed([raw[:36096],raw[36096:split],raw[split:solo],
                                 raw[solo:ending],raw[ending:]]))

def rolling_assets(work):
    # Average four signed samples before decimation. Preserve the two
    # complete source loops, including when rebuilding from an old cache.
    from opening_assets import adjust
    # CD_AUDIO uses the continuous loops below. Keep cue numbering stable
    # and remove only the old asphalt one-shot and its DMA padding, once.
    directory=work/"sounds.bin"
    bank=work/"wave_bank.bin"
    entries=list(struct.iter_unpack("<III",directory.read_bytes()))
    # Attenuated DMA voices share the menu and sprite workspace.
    if any(n+8000>4*4608 for _,n,_ in entries[2:5]):
        raise ValueError("Menu cue too large for volume buffer")
    for j in range(22,44,2):
        if sum(n+1792 for _,n,_ in entries[j:j+2])>14*4608:
            raise ValueError("Engine loops too large for volume buffer")
    start,size,_=entries[5]
    if size:
        end=entries[6][0]
        pcm=bank.read_bytes()
        if (pcm[start:start+size]!=adjust(sample(ROOT/"GENERAL/SOUND/SKID/00_S_ASF.XI"),78)
            or end<start+size or any(start<=a<end for i,(a,_,_) in enumerate(entries) if i!=5)):
            raise ValueError("Unexpected skid cue layout")
        entries[5]=(0,0,761)
        bank.write_bytes(pcm[:start]+pcm[end:])
        directory.write_bytes(b"".join(struct.pack("<III",a-(end-start if a>=end else 0),n,p)
                                       for a,n,p in entries))
    asm=['.section .tracks,"a"']
    from race_assets import podium_art
    # Keep every original trophy shade. Use only menu palette slots that
    # the podium panels leave unused, including their transparent margins.
    art=podium_art(ROOT)
    menu=bytearray((work/"menu_palette.bin").read_bytes())
    track=(work/"stage0_palette.bin").read_bytes()
    charts=(work/"ch_results.bin").read_bytes()
    start,end=struct.unpack_from("<II",charts,8)
    used=set(block.decompress(charts[start:end],uncompressed_size=16*2048))
    start,end=struct.unpack_from("<II",charts,16)
    used.update(block.decompress(charts[start:end],uncompressed_size=38400)[:11*2048])
    used.update((work/"pc_letters.bin").read_bytes())
    available=iter(sorted(set(range(1,256))-used))
    lut=bytearray(256)
    for i in sorted(set(art)-{0}):
        j=lut[i]=next(available)
        menu[2*j:2*j+2]=track[2*i:2*i+2]
    art=art.translate(lut)
    (work/'podium.bin').write_bytes(menu+compressed(art[j:j+4096] for j in range(0,len(art),4096)))
    asm.extend(['.balign 4','.global podium_art','podium_art: .incbin "podium.bin"'])
    wheels=work/'wheels64.bin'
    if not wheels.exists() or struct.unpack_from('<I',wheels.read_bytes())[0]!=4*(11*(64+39)+1):
        wheels.write_bytes(wheel_bank(work))
    asm.extend(['.balign 4','.global wheel_views','wheel_views: .incbin "wheels64.bin"'])
    curves=bytearray()
    for model in ("COOPER","PORSCHE","JEEP","Cop","Mustang","School","Van","VW","Truck","Dodge","Nascar"):
        inf=(ROOT/"CARS"/model/"SOUND/ENGINE.INF").read_bytes()
        for offset in (200,600):
            curve=inf[offset:offset+200]
            if len(curve)!=200 or max(curve)>100: raise ValueError(model)
            curves.extend(curve)
    (work/"motor_gain.bin").write_bytes(curves)
    asm.extend(['.balign 4','.global motor_gain','motor_gain: .incbin "motor_gain.bin"'])
    for i,name in enumerate(("00_R_ASF.XI","01_R_GRA.XI")):
        raw=np.frombuffer(sample(ROOT/"GENERAL/SOUND/ROLL"/name),dtype="i1")
        data=raw[:len(raw)&~3].reshape(-1,4).mean(axis=1).round().astype("i1")
        (work/f"rolling{i}.bin").write_bytes(adjust(data.tobytes(),92))
        asm.extend(['.balign 4',f'.global rolling{i}',f'rolling{i}: .incbin "rolling{i}.bin"',
                    '.balign 4',f'.global roll_len{i}',f'roll_len{i}: .word {len(data)}'])
    # PC bank 0, group 4, sample 4. Keep a complete cycle at one third rate.
    raw=np.frombuffer(sample(ROOT/"GENERAL/SOUND/Div/04_ghost.wav"),dtype="i1")
    data=raw[:len(raw)//3*3].reshape(-1,3).mean(axis=1).round().astype("i1")
    if not 0<len(data)<65536: raise ValueError("04_ghost.wav")
    (work/"ghost_pcm.bin").write_bytes(adjust(data.tobytes(),92))
    asm.extend(['.balign 4','.global ghost_pcm','ghost_pcm: .incbin "ghost_pcm.bin"',
                '.balign 4','.global ghost_len',f'ghost_len: .word {len(data)}'])
    # 42bc80: skip silent entries in the PC skid bank. Slots 7 and 9
    # reuse the asphalt and snow loops respectively on the handheld.
    read=check.executable_reader()
    loops=bytearray()
    clips={}
    for i,name in ((0,"00_S_ASF.XI"),(1,"01_s_gra.pat"),(4,"04_s_sno.pat")):
        raw=np.frombuffer(sample(ROOT/"GENERAL/SOUND/SKID"/name),dtype="i1")
        data=raw[:len(raw)&~3].reshape(-1,4).mean(axis=1).round().astype("i1")
        clips[i]=(len(loops),len(data))
        loops.extend(adjust(data.tobytes(),92))
    table=bytearray()
    for i in range(10):
        j=4 if i==9 else i
        rate=read(0x497458+4*j,"<i")
        volume=read(0x497480+4*j,"<i")
        clip=clips[0 if j==7 else j] if volume else (0,0)
        table.extend(struct.pack("<4H",*clip,rate,volume*160//65536))
    for label,content in (("skid_pcm",loops),("skid_bank",table)):
        (work/f"{label}.bin").write_bytes(content)
        asm.extend(['.balign 4',f'.global {label}',f'{label}: .incbin "{label}.bin"'])
    (work/"rolling.s").write_text("\n".join(asm)+"\n")

def finish_views(work):
    # Three camera eyes per course, in PC championship order.
    read=check.executable_reader()
    order=("Canada","USA","Carib","Brazil","Austria","Iceland","Japan")
    with (work/"finish_views.h").open("w") as out:
        print('static const struct finish_view { int16_t x,y,z,yaw,c,s; } views[7][3] __attribute__((section(".tracks")))={',file=out)
        for name in LEVELS:
            ox,oy,oz=centre(next(o for o in meshes(ROOT/"LEVELS"/name/name) if o[0]==0))
            print('{',file=out)
            for i in range(3):
                addr=0x498538+20*(3*order.index(name)+i)
                x,y,z,pitch,yaw=(read(addr+4*j,'<f') for j in range(5))
                pose=(x-25600-ox,-oy-y,z-25600-oz,(512-yaw*512/math.pi)%1024,
                      256*math.sin(pitch),256*math.cos(pitch))
                print('{%d,%d,%d,%d,%d,%d},'%tuple(map(round,pose)),file=out)
            print('},',file=out)
        print('};',file=out)


def build(work,source=None):
    check.WORK=work
    air_throttle(work,check.executable_reader())
    finish_views(work)
    rolling_assets(work)
    # Keep the 1 KiB sine table in ROM to leave room for the hot drawing path.
    sine=work/"sine.h"
    sine.write_text(sine.read_text().replace('sine[257] =','sine[257] __attribute__((section(".tracks"))) ='))
    unit=HERE/"view.c"
    if source:
        unit=work/"test.c"
        unit.write_text(source)
    # IGNITION_CFLAGS adds test-only switches, e.g. "-DPERF_PILOT" for
    # gba/pruebas/rendimiento/medir.py. Leave it unset for normal builds.
    check.build_arm(["-O3",*os.environ.get("IGNITION_CFLAGS","").split(),"-DSIX_CARS","-DCD_AUDIO","-ffunction-sections","-fdata-sections",
                     "-I",work,"-I",HERE,"-I",check.HERE,unit,HERE/"raster.s",
                     check.HERE/"fixed.c",check.HERE/"ground.c",work/"level.s",work/"rolling.s"])
    # La demo de los menús copia compose_core encima de
    # mix_samples en la IWRAM: los dos tamaños tienen que seguir cuadrando.
    if not source:
        nm=check.TOOLS/"bin"/"arm-none-eabi-nm.exe"
        sizes={}
        for line in subprocess.run([nm,"-S",work/"physics.elf"],capture_output=True,text=True,check=True).stdout.splitlines():
            part=line.split()
            if len(part)==4 and part[3] in ("compose_core","mix_samples"):
                sizes[part[3]]=int(part[1],16)
        slot=int(re.search(r"CORE_BYTES\s*=\s*(\d+)",(HERE/"demo.h").read_text(encoding="utf8"))[1])
        if slot%4 or sizes.get("compose_core",0)>slot or sizes.get("mix_samples",0)<slot or len(sizes)!=2:
            raise ValueError(f"Menu demo core does not fit over mix_samples: {sizes}")
    rom=bytearray((work/"physics.gba").read_bytes())
    rom[160:172]=b"IGNITION CD "
    rom[188]=4  # Down now looks back. Down + Select changes circuit.
    rom[189]=(-sum(rom[160:189])-25)&255
    if len(rom)>32*1024*1024: raise ValueError(f"Oversize ROM: {len(rom)}")
    print("Bytes free",32*1024*1024-len(rom))
    (work/"physics.gba").write_bytes(rom.ljust(32*1024*1024,b"\xff"))


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reuse",action="store_true",help="Use the prepared original seven-track cache")
    parser.add_argument("--fresh",action="store_true",help="Crear una ROM nueva sin sustituir archivos")
    parser.add_argument("--output",type=Path,help="ROM alternativa, sin importar ni sobrescribir partidas")
    args=parser.parse_args()
    output=args.output or HERE/"Ignition.gba"
    if output.suffix.lower()!=".gba": parser.error("Se requiere una ruta .gba")
    if args.fresh:
        base=output
        i=1
        while output.exists() or output.with_suffix(".sav").exists():
            i+=1
            output=base.with_name(f"{base.stem}-{i}.gba")
    if not args.reuse: prepare()
    with replay_assets(check.WORK,6):
        pack(check.WORK)
        build(check.WORK)
        import tempfile
        with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as f:
            temp=Path(f.name)
        try:
            shutil.copyfile(check.WORK/"physics.gba",temp)
            if args.fresh and os.name=="nt": temp.rename(output)
            elif args.fresh: os.link(temp,output)
            else: temp.replace(output)
        finally:
            temp.unlink(missing_ok=True)
    print(output)
    if args.output or args.fresh: sys.exit(0)
    for name in ("anteriores/Ignition-CD.sav","Ignition-6.sav","Ignition-2coches.sav"):
        legacy=HERE/name
        if legacy.is_file() and legacy.stat().st_size==32768:
            data=legacy.read_bytes()
            if len(data)!=32768: continue
            try:
                with output.with_suffix(".sav").open("xb") as target:
                    target.write(data)
            except FileExistsError: pass
            break
