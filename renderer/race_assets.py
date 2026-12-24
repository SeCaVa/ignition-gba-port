"""Race-only OBJ graphics for the CD cartridge."""
import struct
import numpy as np


def podium_art(root):
    from PIL import Image
    raw=(root/"Pokal.pic").read_bytes()
    if struct.unpack_from("<HH",raw,6)!=(207,426):
        raise ValueError("Pokal.pic: formato desconocido")
    art=bytearray()
    for offset,w,h in [(0x34e,61,103),(0x5697,61,94),(0xa299,69,136),(0x11091,61,93)]:
        sheet=np.frombuffer(raw,"u1",207*h,offset).reshape(h,207)
        for i in range(3):
            statue=Image.fromarray(sheet[:,i*w:(i+1)*w])
            statue.thumbnail((48,64),Image.Resampling.NEAREST)
            obj=Image.new("L",(64,64))
            obj.paste(statue,((64-statue.width)//2,(64-statue.height)//2))
            art.extend(np.asarray(obj).reshape(8,8,8,8).transpose(0,2,1,3).tobytes())
    return art


def compact_cars(work,atlas,zooms,flips=None):
    # The road and all car views share the same RGB555 car colours.
    pal=np.fromfile(work/"stage0_palette.bin",dtype="<u2").astype(np.int32)
    rgb=((pal[:,None]>>np.array([0,5,10]))&31).astype(float)
    frames=np.frombuffer(atlas,dtype="u1").reshape(11,128,8,8,8,8)
    if flips is not None:
        extra=np.frombuffer(flips,dtype="u1").reshape(11,-1,8,8,8,8)
        frames=np.concatenate([frames,extra],axis=1)
    frames=frames.transpose(0,1,2,4,3,5).reshape(11,-1,32,2,32,2)
    tiles,meta,colors=bytearray(),bytearray(),bytearray()
    for model,zoom in zip(frames,zooms):
        # Match the player's silhouette at half resolution, retaining
        # chrome and glass by averaging in approximately linear light.
        count=(model!=0).sum(axis=(2,4))
        occupied=count>=2
        samples=np.sqrt((rgb[model]**2).sum(axis=(2,4))/np.maximum(count,1)[...,None])
        histogram=np.bincount(model[:128].ravel(),minlength=256)
        histogram[0]=0
        # Fit 15 opaque colours per car, shared by all its angles.
        weight=np.sqrt(histogram)
        centers=[rgb[histogram.argmax()]]
        error=np.full(256,np.inf)
        for _ in range(14):
            error=np.minimum(error,((rgb-centers[-1])**2).sum(axis=1))
            centers.append(rgb[(error*weight).argmax()])
        centers=np.array(centers)
        for _ in range(6):
            assign=((rgb[:,None]-centers)**2).sum(axis=2).argmin(axis=1)
            for i in range(15):
                w=weight*(assign==i)
                if w.sum(): centers[i]=w@rgb/w.sum()
        centers=np.rint(centers).astype(np.int32)
        colors.extend(struct.pack("<16H",0,*(centers@np.array([1,32,1024]))))
        img=np.zeros(occupied.shape,dtype="u1")
        img[occupied]=1+((samples[occupied][:,None]-centers)**2).sum(axis=2).argmin(axis=1)
        for frame,source in zip(img,model):
            # Compare opaque extents independently, including asymmetric
            # silhouettes. Recenter long vehicles to use the whole OBJ.
            y,x=np.nonzero(frame)
            sy,sx=np.nonzero(source.reshape(64,64))
            def axis(small,large):
                a,b=int(small.min()),int(small.max())
                shift=(a+b+1)//2-16 if a<4 or b>=28 else 0
                floor=8*max(16-a+shift,b+1-shift-16)
                return shift,floor,round(2*zoom*(b+1-a)/(int(np.ptp(large))+1))
            dx,mx,kx=axis(x,sx)
            dy,my,ky=axis(y,sy)
            if dx or dy: frame=np.roll(frame,(-dy,-dx),axis=(0,1))
            offset=len(tiles)
            mask=0
            for i,tile in enumerate(frame.reshape(4,8,4,8).transpose(0,2,1,3).reshape(16,64)):
                if not tile.any(): continue
                mask|=1<<i
                tiles.extend((tile[::2]|(tile[1::2]<<4)).tobytes())
            meta.extend(struct.pack("<IHBBbbHHxx",offset,mask,mx,my,dx,dy,kx,ky))
    (work/"rivals.bin").write_bytes(tiles)
    return dict(rival_frames=meta,rival_colors=colors)


def compact_clock(work):
    # Each horizontal strip uses at most 15 opaque indices. Store them
    # losslessly in separate banks for headings, digits and status text.
    heading=(work/"clock_art.bin").read_bytes()[:2048]
    pairs=(work/"time_pairs.bin").read_bytes()
    def convert(raw):
        palette=sorted(set(raw))
        assert palette[0]==0 and len(palette)<=16
        index={v:i for i,v in enumerate(palette)}
        packed=bytes(index[a]|index[b]<<4 for a,b in zip(raw[::2],raw[1::2]))
        return palette+[0]*(16-len(palette)),packed
    head,labels=convert(heading)
    digits,times=convert(pairs)
    banks=bytearray()
    for stage in range(7):
        p=np.fromfile(work/f"stage{stage}_palette.bin",dtype="<u2")
        # Field panel fills the per-course player ink at run time.
        banks.extend(p[head+digits+[0,230,251]+[0]*13].tobytes())
    return dict(clock4=labels,pairs4=times,clock_banks=banks)


def compact_position(work,root,read):
    # Indicador POS del PC: rótulo de S_pangfx (índice 2, 23x8) y cifra
    # grande de fonts/POS_S.LFT (19 px). Un OBJ 32x32 de 4 bpp por puesto.
    pic=(root/"S_pangfx.pic").read_bytes()
    width=struct.unpack_from("<H",pic,6)[0]
    x,y,w,h=[read(0x4974f8+2*16+j*4,"<i") for j in range(4)]
    label=[[pic[0x34e+(y+r)*width+x+c] for c in range(w)] for r in range(h)]
    raw=(root/"fonts"/"POS_S.LFT").read_bytes()
    gh=struct.unpack_from("<H",raw,10)[0]
    images=[]
    for char in "123456":
        index=ord(char)-32
        offset=struct.unpack_from("<i",raw,12+index*4)[0]
        gw=struct.unpack_from("<h",raw,0x68c+index*2)[0]
        img=[[0]*32 for _ in range(32)]
        for r in range(h):
            img[r][:w]=label[r]
        left=(w-gw)//2
        for r in range(gh):
            for c in range(gw):
                img[10+r][left+c]=raw[0x84c+offset+r*gw+c]
        images.append(img)
    # La cifra usa 20 tonos; se quedan los 15 más frecuentes y el resto
    # toma el más cercano (los colores del panel son iguales en las 7 fases).
    pal=np.fromfile(work/"stage0_palette.bin",dtype="<u2").astype(np.int32)
    rgb=((pal[:,None]>>np.array([0,5,10]))&31)
    counts=np.bincount([v for img in images for row in img for v in row if v],minlength=256)
    keep=sorted(int(v) for v in np.argsort(-counts)[:15] if counts[v])
    palette=[0]+keep
    index={0:0}
    for v in np.nonzero(counts)[0]:
        index[int(v)]=1+int(np.argmin(((rgb[keep]-rgb[v])**2).sum(axis=1)))
    tiles=bytearray()
    for img in images:
        for ty in range(4):
            for tx in range(4):
                for r in range(8):
                    row=img[ty*8+r][tx*8:tx*8+8]
                    tiles.extend(index[row[c]]|index[row[c+1]]<<4 for c in range(0,8,2))
    banks=bytearray()
    for stage in range(7):
        p=np.fromfile(work/f"stage{stage}_palette.bin",dtype="<u2")
        banks.extend(p[palette+[0]*(16-len(palette))].tobytes())
    print("POS",len(palette),"colores")
    return dict(position4=bytes(tiles),position_banks=bytes(banks))


def compact_start(work,root):
    # Semáforo de salida (N_pangfx, recorte 33: 4 fases de 104x33) y laurel
    # de llegada (N_Sysg_2, 1.º a 3.º de 89x84), como los recorta race/hud.c.
    # Se reducen a la escala del mapa de bits FULL (160x106 para 240x160).
    pal=np.fromfile(work/"stage0_palette.bin",dtype="<u2").astype(np.int32)
    rgb=((pal[:,None]>>np.array([0,5,10]))&31)
    def pic(name):
        raw=(root/name).read_bytes()
        return raw,struct.unpack_from("<H",raw,6)[0]
    def cut(name,x,y,w,h):
        raw,width=pic(name)
        return [[raw[0x34e+(y+r)*width+x+c] for c in range(w)] for r in range(h)]
    def reduce(img):
        h,w=len(img),len(img[0])
        ow,oh=round(w*160/240),round(h*106/160)
        return [[img[int((y+.5)*h/oh)][int((x+.5)*w/ow)] for x in range(ow)] for y in range(oh)]
    def pack(images,name):
        # Cada imagen lleva sus 15 tonos, para que la luz encendida de
        # cada fase conserve su color.
        data,luts=bytearray(),bytearray()
        for img in images:
            counts=np.bincount([v for row in img for v in row if v],minlength=256)
            keep=sorted(int(v) for v in np.argsort(-counts)[:15] if counts[v])
            index={0:0}
            for v in np.nonzero(counts)[0]:
                index[int(v)]=1+int(np.argmin(((rgb[keep]-rgb[v])**2).sum(axis=1)))
            luts.extend([0]+keep+[0]*(15-len(keep)))
            for row in img:
                row=row+[0]*(len(row)&1)
                data.extend(index[a]|index[b]<<4 for a,b in zip(row[::2],row[1::2]))
        h,w=len(images[0]),len(images[0][0])
        print(name,w,"x",h,len(data),"bytes")
        return bytes(data),bytes(luts),(w,h)
    lights=[reduce(cut("N_pangfx.pic",123,139+33*k,104,33)) for k in range(4)]
    laurels=[reduce(cut("N_Sysg_2.pic",x,y,89,84)) for x,y in ((153,0),(0,88),(89,88))]
    a,alut,adim=pack(lights,"Semaforo")
    b,blut,bdim=pack(laurels,"Laurel")
    assert adim==(69,22) and bdim==(59,56),(adim,bdim)
    return dict(start_lights=a,lights_lut=alut,laurels=b,laurel_lut=blut)
