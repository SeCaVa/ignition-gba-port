"""Pack the installed tracks for the ARM renderer."""
from pathlib import Path
import struct
import sys
from collections import Counter

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0,str(HERE.parent/"physics"))
import check
import surfaces
from route import centre, route
from hud_assets import hud_assets, car_shadows
from signs import sign_assets, read_hints
from seams import backing
from vehicles import car_views, car_zoom, cover_radii, ground_shade
from visibility import bounds as clip_bounds, grid
from walls import wall_grid
from opponent import opponents, racing_line
from menu_assets import menu_assets
from opening_assets import opening_assets

WORK = check.WORK
CAR_ANGLES = 128
BACKING_DEPTH = 1 << 23
LEVELS = ("Austria","Brazil","Canada","Carib","Iceland","Japan","USA")


def meshes(base):
    plc = base.with_suffix(".plc").read_bytes()
    msh = base.with_suffix(".msh").read_bytes()
    if len(plc) != 4 + 20*struct.unpack_from("<I",plc)[0]:
        raise ValueError(base)
    for offset,kind,x,y,z in struct.iter_unpack("<5i",plc[4:]):
        start = 4*offset
        nv,nf = struct.unpack_from("<II",msh,start)
        points = [struct.unpack_from("<iii",msh,start+8+12*i) for i in range(nv)]
        faces = [struct.unpack_from("<I9iHH",msh,start+8+12*nv+44*i) for i in range(nf)]
        yield kind & 4095,(x,-y,z),points,faces


class Reel:
    """Moving textures (PC 0x401a50). Each leading face of a type 250 mesh is
    a key frame: a 64 x 64 cell. The faces inside a cell advance together, so
    they get a page of their own, 32 + slot, resolved on every frame."""
    def __init__(self,objects):
        self.keys,self.cells,self.slots = [],{},{}
        for kind,_,_,faces in objects:
            if kind != 250:
                continue
            cells = []
            for face in faces:
                if not 17 <= (face[0]&255) <= 23 or (face[0]&255) == 20:
                    break
                cells.append((face[-1],(face[5]&0xc000)>>8,(face[4]&0xc000)>>8))
            for i,cell in enumerate(cells):
                self.cells.setdefault(cell,(len(self.keys),len(cells),i))
            self.keys.extend(cells)

    def page(self,face):
        for (page,v,u),turn in self.cells.items():
            if page == face[-1] and all(0 <= face[4+2*i]-u*256 <= 0x4000 and
                                        0 <= face[5+2*i]-v*256 <= 0x4000 for i in range(3)):
                return 32+self.slots.setdefault(turn,len(self.slots))
        return face[-1]


def triangle(vertices,face,lookup,reel=None):
    kind = face[0]&255
    page = face[-1]
    if not 0 <= page < 22 or kind not in (17,18,19,21,22,23):
        raise ValueError((kind,page))
    if reel:
        page = reel.page(face)
    packed = bytearray()
    for i, index in enumerate(face[1:4]):
        u,v = face[4+2*i:6+2*i]
        pin = lookup.setdefault(vertices[index],len(lookup))
        packed.extend(struct.pack("<3H",pin,u&65535,v&65535))
    return packed + bytes([page,2 if kind in (19,23) else int(kind in (18,22))])


def mark_boundaries(packed):
    # Bit 15 of a corner identifies an exposed edge opposite this corner.
    # Count by world position (including joins between different objects).
    def edges():
        for offset in range(0,len(packed),20):
            if packed[offset+19]:
                continue
            indices = struct.unpack_from("<H4xH4xH", packed, offset)
            for i in range(3):
                a,b = indices[i-1],indices[i-2]
                yield offset+6*i,(a,b) if a<b else (b,a)
    counts = Counter(pair for _,pair in edges())
    for offset,pair in edges():
        if counts[pair]==1:
            packed[offset+1] |= 128


def mark_jumps(start, course, cells, records):
    """Find long breaks in the upper deck and flag their launch waypoints."""
    data = bytearray(course)
    points = list(struct.iter_unpack("<ihhhBB", course[1216:]))
    gaps = []
    for i, (a, b) in enumerate(zip(points, points[1:])):
        x, y, z = a[1:4]
        u, h, v = b[1:4]
        if (x-u)**2 + (z-v)**2 < 600**2:
            continue
        def surface(n):
            return surfaces.reference_at(cells, records, start[0]+x+(u-x)*n//16,
                                         y+50+(h-y)*n//16, start[2]+z+(v-z)*n//16)
        if not 10 <= surface(0) < 20 or not 0 <= surface(16) < 30:
            continue
        if not any(surface(n) in (110,131) for n in range(1,16)):
            continue
        # Map Z needs five bits. Leave X, Z and the course stride intact.
        data[1216+i*12+11] |= 128
        gaps.append((x,z,u,v,max(y,h)+128))
    return data, gaps


def scene(name,objects,records,gaps,falls=False,reel=None):
    start = centre(next(obj for obj in objects if obj[0]==0))
    faces = []
    lookup = {}
    packed = bytearray()
    bounds = bytearray()
    materials = []
    for kind,origin,vertices,polygons in objects:
        if kind >= 300:
            continue
        points = [tuple(a+b-c for a,b,c in zip(p,origin,start)) for p in vertices]
        blended = set()
        for face in polygons:
            if (face[0]&255) in (19,23):
                key = tuple(sorted(face[1:4]))
                if key in blended:
                    continue
                blended.add(key)
            coords = [points[i] for i in face[1:4]]
            # Convert the PC draw-order offsets from buckets (sum/4)
            # to units of mean depth. The actual depth depends on yaw.
            bias = 92 if kind>=100 else 0
            if (face[0]&255) in (21,22,23):
                bias += 80
            y = round(sum(v for _,v,_ in coords)/3)
            bounds.extend(clip_bounds(coords,205*y-256*round(4*bias/3)))
            packed.extend(triangle(points,face,lookup,reel if kind!=250 else None))
            faces.append(coords)
            materials.append(face[0]>>16)
    # Preserve the original edge flags and order. The extra faces go into
    # a separate list drawn before the original depth buckets.
    patches = list(backing(name,packed,lookup,materials))
    mark_boundaries(packed)
    vertices = list(lookup)
    for page,tri in patches:
        coords = [vertices[j] for j,u,v in tri]
        faces.append(coords)
        bounds.extend(clip_bounds(coords,BACKING_DEPTH))
        packed.extend(struct.pack("<9HBB",*tri[0],*tri[1],*tri[2],page,4))
    if len(faces)>12288 or len(lookup)>9216:
        raise ValueError("Track exceeds the GBA geometry cache")
    locations = b"".join(struct.pack("<3h",*v) for v in lookup)
    print("Scene",start,len(faces),"triangles")
    return {"world":packed,"vertices":locations,"bounds":bounds,**grid(start,records,faces,gaps,falls)}


def tiled(pixels,width,height):
    return bytes(pixels[(y+dy)*width+x+dx]
                 for y in range(0,height,8) for x in range(0,width,8)
                 for dy in range(8) for dx in range(8))


def instruments():
    read = check.executable_reader()
    pic = (ROOT/"S_pangfx.pic").read_bytes()
    width,height = struct.unpack_from("<HH",pic,6)
    if (width,height) != (123,139):
        raise ValueError("Unexpected HUD sprite sheet")
    def cut(index):
        x,y,w,h = [read(0x4974f8+index*16+j*4,"<i") for j in range(4)]
        return bytes(pic[0x34e+(y+row)*width+x+col] for row in range(h) for col in range(w))
    def glyphs(font, chars, stride):
        raw = (ROOT/"fonts"/(font+".lft")).read_bytes()
        atlas = bytearray()
        for char in chars:
            index = ord(char)-32
            offset = struct.unpack_from("<i",raw,12+index*4)[0]
            w = struct.unpack_from("<h",raw,0x68c+index*2)[0]
            h = struct.unpack_from("<H",raw,10)[0]
            if offset<0 or w>stride or h>8:
                raise ValueError((font,char))
            for row in range(8):
                begin = 0x84c+offset+row*w
                atlas.extend(raw[begin:begin+w].ljust(stride,b"\0") if row<h else bytes(stride))
        return atlas

    # Static portions of the native-resolution OBJ layers.
    clock = bytearray(4096)
    dial = bytearray(4096)
    def paste(target,x,y,index):
        w,h = [read(0x4974f8+index*16+j*4,"<i") for j in (2,3)]
        data = cut(index)
        for row in range(h):
            start = (y+row)*64+x
            target[start:start+w] = data[row*w:(row+1)*w]
    paste(clock,0,0,0)
    paste(clock,0,16,1)
    paste(dial,23,31,3)
    paste(dial,54,1,27)
    return hud_assets(dial, glyphs("yellow_s","0123456789:-",8),
                      glyphs("speed_s","0123456789",4),
                      cut(28)+cut(29), cut(26), clock, read)


def torque_curve(points):
    xs,ys = points[::2],points[1::2]
    slopes = [1.2000000476837158, (ys[2]-ys[0])/(xs[2]-xs[0]),
              (ys[3]-ys[1])/(xs[3]-xs[1]), 0]
    curve = []
    for i in range(3):
        length = xs[i+1]-xs[i]
        change = ys[i+1]-ys[i]
        a = ((slopes[i]+slopes[i+1])*length - 2*change)/length**3
        b = (3*change-(2*slopes[i]+slopes[i+1])*length)/length**2
        curve.extend(int(((a*j+b)*j+slopes[i])*j+ys[i]) for j in range(length))
    curve.append(ys[-1])
    if len(curve) != 200:
        raise ValueError("Invalid torque curve")
    return curve


def engine_index(read,curves):
    # PC 444e20 uses car zero's torque before applying the class scale.
    # The AI rev multipliers in cd_sound.h assume the two forward anchors.
    if [read(0x492988+32*g+16,"<i") for g in (1,2)] != [100,135]:
        raise ValueError("Unexpected AI torque anchors")
    table=[]
    for scale in (100,115,130):
        for v in range(256):
            k=min(v,199)
            high=curves[200+k]<=curves[400+k]
            table.append(min(199,v*100//scale) | (high<<8))
    return struct.pack("<768H",*table)


def vehicles():
    read = check.executable_reader()
    parts = sorted(meshes(ROOT/"CARS/Cars"))
    atlas = bytearray()
    specs = []
    curves = []
    for i in range(11):
        model = [part for part in parts if part[0]//10 == i]
        if [part[0]%10 for part in model] != list(range(5)):
            raise ValueError("Missing chassis or wheel")
        atlas.extend(car_views(model, ROOT, LEVELS, angles=CAR_ANGLES))
        x,_,z = model[0][1]
        wheels = [(pos[0]-x,pos[2]-z) for _,pos,_,_ in model[1:]]
        length = (1.5*abs(wheels[0][0])+2*abs(wheels[2][0]))*.04596
        mass = read(0x4923b8+4*i,"<i")
        code = read(0x497200+4*i,"<3s").decode("ascii")
        if not code.isalpha():
            raise ValueError("Invalid car identifier")
        values = [mass, round(2**20/length), round(read(0x492358+8*i,"<d")*2**20),
                  read(0x4923e8+4*i,"<i"), round(read(0x492418+8*i,"<d")),
                  round(read(0x492478+8*i,"<d")),read(0x4924d8+4*i,"<i"),
                  round(read(0x492508+8*i,"<d")*100)]
        params = ",".join(map(str,values))
        offsets = ",".join("{%d,%d}" % wheel for wheel in wheels)
        specs.append('{"'+code+'",'+params+',{'+offsets+'}}')
        for gear in range(3):
            base = 0x492568+32*(3*i+gear)
            curve = torque_curve([read(base+4*j,"<i") for j in range(8)])
            curves.extend(curve)
    # PC cars.c:221 builds models 1-5 from the computer drivers' curves in
    # a race of six, also for the player. Entry 11 holds that shared set.
    for gear in range(3):
        curves.extend(torque_curve([read(0x492988+32*gear+4*j,"<i") for j in range(8)]))
    (WORK/"models.h").write_text('static const struct model models[] __attribute__((section(".tracks"))) = {'+
                                 ",\n".join(specs)+"};\n")
    return {"cars":atlas,"rivals":opponents(atlas,CAR_ANGLES),"shadows":car_shadows(atlas),
            "torque":struct.pack("<7200h",*curves),"engine_index":engine_index(read,curves)}


def prepare():
    check.WORK.mkdir(exist_ok=True)
    check.parameters()
    assembly = ['.section .tracks,"a"']
    def emit(name, payload):
        (WORK/(name+".bin")).write_bytes(payload)
        assembly.extend([".balign 4",".global "+name,name+': .incbin "'+name+'.bin"'])
    garage = vehicles()
    parts = sorted(meshes(ROOT/"CARS/Cars"))
    zooms = [car_zoom([p for p in parts if p[0]//10==i]) for i in range(11)]
    shades = [ground_shade([p for p in parts if p[0]//10==i]) for i in range(11)]
    radii = list(cover_radii(garage["cars"],CAR_ANGLES,zooms))
    for name,payload in {**garage,**instruments(),
                         **sign_assets(ROOT, check.executable_reader(), tiled)}.items():
        emit(name,payload)
    directory = []
    inks = []
    levels = LEVELS[:1] if "--austria" in sys.argv else LEVELS
    for i,name in enumerate(levels):
        base = ROOT/"LEVELS"/name/name
        colors = base.with_suffix(".col").read_bytes()[8:776]
        palette = [r//8 + (g//8)*32 + (b//8)*1024 for r,g,b in struct.iter_unpack("BBB",colors)]
        rgb = list(struct.iter_unpack("BBB",colors))
        def nearest(target):
            return min(range(1,256),key=lambda j: sum((a-b)**2 for a,b in zip(target,rgb[j])))
        ui = [nearest(c) for c in [(255,208,42),(54,180,255),(255,70,30)]]
        inks.append("{"+",".join(map(str,ui))+"}")
        objects = list(meshes(base))
        start,segments,course = route(objects, read_hints(base.with_suffix(".plc")))
        cells,records = surfaces.resolve(base.with_suffix(".srf"),segments)
        course,gaps = mark_jumps(start,course,cells,records)
        geometry = scene(name,objects,records,gaps)
        # Outline the track against both dark and bright road surfaces.
        chart = bytearray(64*32)
        # Two map inks in OBJ bank 1, plus transparent index zero.
        # The 4 bpp map leaves a full 64x64 OBJ window for overpasses.
        for color,offsets in [(1,(-64,-1,1,64)),(2,(0,))]:
            for j,on in enumerate(course[16:1216]):
                if on:
                    for offset in offsets:
                        chart[(1+j//40)*64+22+j%40+offset] = color
        tiles = tiled(chart,64,32)
        geometry["chart"] = bytes(a | (b<<4) for a,b in zip(tiles[::2],tiles[1::2]))
        image = base.with_suffix(".tex").read_bytes()
        pages = max(geometry["world"][18::20])+1
        data = {"course":course,"palette":struct.pack("<256H",*palette),
                "texture":image[:pages*65536].ljust(pages*65536,b"\0"),
                "shade":base.with_suffix(".shd").read_bytes(),
                "track":surfaces.pack(cells,records),
                "walls":wall_grid(objects,centre(next(o for o in objects if o[0]==0))),
                "line":racing_line(start,course,cells,records),**geometry}
        symbols = []
        for field in ("palette","texture","shade","track","world","vertices","bounds","blocks","offsets","indices","course","chart","walls","line"):
            symbol = f"stage{i}_{field}"
            emit(symbol,data[field])
            symbols.append(symbol)
        directory.append(".word "+",".join(symbols+list(map(str,start))))
    assembly.extend([".balign 4",".global stages","stages:",*directory])
    for symbol,payload in menu_assets(ROOT,levels,meshes).items():
        emit(symbol,payload)
    for symbol,payload in opening_assets(ROOT).items():
        emit(symbol,payload)
    (WORK/"level.s").write_text("\n".join(assembly)+"\n")
    (WORK/"stages.h").write_text(f"#define STAGE_COUNT {len(levels)}\n#define CAR_ANGLES {CAR_ANGLES}\n"+
        f"#define CARIB_STAGE {LEVELS.index('Carib')}\n"+
        f"#define BACKING_DEPTH {BACKING_DEPTH}\n"+
        "static const unsigned char vehicle_radius[] = {"+",".join(map(str,radii))+"};\n"+
        "static const unsigned short vehicle_zoom[] = {"+",".join(map(str,zooms))+"};\n"+
        "static const short vehicle_shade[][5] = {"+",".join("{"+",".join(map(str,s))+"}" for s in shades)+"};\n"+
        "static const unsigned char ink_table[][3] = {"+",".join(inks)+"};\n")
    reciprocals = [0]+[round(2**20/i) for i in range(1,1025)]
    # Interpolate between the Q20 reciprocals once for each focal length.
    # Depth is clamped to 160..4095 in project(). Keep these tables in ROM.
    scales = []
    for mode,focal in (("FULL",204),("MEDIUM",184),("HALF",153)):
        table = []
        for depth in range(4096):
            i,f = divmod(depth,4)
            table.append(((4-f)*reciprocals[i]+f*reciprocals[i+1])*focal>>4)
        scales.append(f"[{mode}]={{"+",".join(map(str,table))+"}")
    (WORK/"reciprocal.h").write_text(
        "static const int inv[] = {"+",".join(map(str,reciprocals))+"};\n"
        'static const int scales[][4096] __attribute__((section(".tracks"))) = {\n'+
        ",\n".join(scales)+"};\n")


def build():
    prepare()
    check.build_arm(["-O3","-ffunction-sections","-fdata-sections","-I",WORK,"-I",check.HERE,HERE/"view.c",HERE/"raster.s",check.HERE/"fixed.c",check.HERE/"ground.c",WORK/"level.s"])
    rom = bytearray((WORK/"physics.gba").read_bytes())
    single = "--austria" in sys.argv
    rom[160:172] = b"AUSTRIA 3D  " if single else b"IGNITION GBA"
    rom[188] = 3  # SeCaVa, CDP opening and Direct Sound.
    rom[189] = (-sum(rom[160:189])-25)&255
    if len(rom)>32*1024*1024:
        raise ValueError("GBA cartridge exceeds 32 MiB")
    rom = rom.ljust(1 << (len(rom)-1).bit_length(),b"\xff")
    (WORK/"physics.gba").write_bytes(rom)
    output = HERE/("Austria.gba" if single else "Ignition-2coches.gba")
    tmp = output.with_suffix(".tmp")
    tmp.write_bytes(rom)
    tmp.replace(output)
    print(output)


if __name__ == "__main__":
    build()
