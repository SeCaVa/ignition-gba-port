"""Gráficos del panel de Persecución tomados del CD instalado."""
import struct
import numpy as np
from PIL import Image


def chase_assets(work,root):
    raw=(root/"N_pangfx.pic").read_bytes()
    def cut(at,w,h,dw,dh):
        b=b"".join(raw[at+227*j:at+227*j+w] for j in range(h))
        return Image.frombytes("L",(w,h),b).resize((dw,dh),Image.Resampling.NEAREST)
    def letter(font,c):
        f=(root/"fonts"/(font+".lft")).read_bytes()
        i=ord(c)-32
        h=struct.unpack_from("<H",f,10)[0]
        w=struct.unpack_from("<h",f,0x68c+i*2)[0]
        a=0x84c+struct.unpack_from("<i",f,12+i*4)[0]
        assert a>=0x84c and w>0
        return Image.frombytes("L",(w,h),f[a:a+w*h])
    def centre(im,w,h):
        dst=Image.new("L",(w,h))
        dst.paste(im,((w-im.width)//2,(h-im.height)//2))
        return dst
    def msg(s):
        dst=Image.new("L",(128,8))
        txt=[letter("mini",c) if c!=" " else Image.new("L",(4,8)) for c in s]
        x=(128-sum(i.width for i in txt))//2
        assert x>=0
        for im in txt:
            dst.paste(im,(x,0))
            x+=im.width
        return dst

    icons=[centre(cut(0x7e98+i//4*12+i%4*0xf13,12,17,10,14),16,16) for i in range(11)]
    icons.append(cut(0xbae4,17,12,16,12).crop((0,-2,16,14)))
    # Four 8x32 sprites, with 8 pixels of transparent padding.
    rail=centre(cut(0x7e8f,7,120,6,108),8,128)
    digits=[centre(letter("pos_s",c),16,32) for c in "123456/"]
    blasts=[cut(0x3a1+i//5*0x1465+i%5*24,24,23,16,16) for i in range(10)]
    codes="COO BAN VAC ENF RED BUS MON BUG SMO VEG IGN PL1".split()
    messages=[msg("AVISO ERES EL ULTIMO")]+[msg(c+" ESTA FUERA") for c in codes]
    messages=[m.crop((16,0,112,8)) for m in messages]
    pal=np.fromfile(work/"stage0_palette.bin",dtype="<u2").astype(np.int32)
    rgb=(pal[:,None]>>np.array([0,5,10]))&31
    def pack(images):
        count=np.bincount(np.concatenate([np.asarray(i).ravel() for i in images]),minlength=256)
        count[0]=0
        idx=[int(count.argmax())]
        error=np.full(256,4096)
        for _ in range(14):
            error=np.minimum(error,((rgb-rgb[idx[-1]])**2).sum(axis=1))
            idx.append(int(np.argmax(error*np.sqrt(count))))
        m=(1+np.argmin(((rgb[:,None]-rgb[idx])**2).sum(axis=2),axis=1)).astype("u1")
        m[0]=0
        data=bytearray()
        for im in images:
            a=m[np.asarray(im)].reshape(im.height//8,8,im.width//8,8).transpose(0,2,1,3).ravel()
            data.extend((a[::2]|(a[1::2]<<4)).tobytes())
        return bytes(data),pal[[0]+idx].astype("<u2").tobytes()
    data={}
    banks=bytearray()
    for name,group in (("ch_icons",icons+[rail]),("ch_digits",digits),
                       ("ch_blasts",blasts),("ch_msg",messages)):
        data[name],p=pack(group)
        banks.extend(p)
    data["ch_banks"]=banks
    wanted=np.array([[30,14,1],[31,26,2],[28,29,31],[15,17,20],[4,4,5],[5,18,31]])
    data["fx_ink"]=b""
    for stage in range(7):
        pal=np.fromfile(work/f"stage{stage}_palette.bin",dtype="<u2").astype(np.int32)
        rgb=(pal[:,None]>>np.array([0,5,10]))&31
        data["fx_ink"]+=(1+np.argmin(((wanted[:,None]-rgb[1:])**2).sum(axis=2),axis=1)).astype("u1").tobytes()
    # S_pangfx 4..12. 13x22 fits as 16x16 plus 8x8, as the bottom
    # six lines only contain the LO label in the rightmost seven columns.
    from hud_assets import _tiles
    from build_scene import check
    read=check.executable_reader()
    small=(root/"S_pangfx.pic").read_bytes()
    lever=bytearray()
    for i in range(9):
        x,y,w,h=[read(0x4974f8+16*(4+i)+4*j,"<i") for j in range(4)]
        assert (w,h)==(13,22)
        p=[small[846+(y+j)*123+x:846+(y+j)*123+x+w] for j in range(h)]
        assert not any(any(row[:6]) for row in p[16:])
        lever+=_tiles(b"".join(row+bytes(3) for row in p[:16]),16)
        lever+=b"".join(row[6:]+bytes(1) for row in p[16:])+bytes(16)
    data["gear_art"]=lever
    return data
