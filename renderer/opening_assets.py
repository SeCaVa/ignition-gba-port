"""Pack the two opening sequences and signed Direct Sound samples for GBA."""
import wave
from array import array
from pathlib import Path
import struct

# Intro recortada (SeCaVa, 15-dic: «que dure lo menos posible, pero que quede
# bien»). Se salta los logotipos de Virgin y UDS y el blanco de después, y
# empieza al sonar el motor (19 s, fotograma 286), justo antes de las marcas de
# derrape. Acaba al apagarse el sonido (33,3 s, fotograma 500) con el logotipo
# ya quieto. FILM_SKIP=0 y FILM_END=522 la dejan entera.
FILM_SKIP=286
FILM_END=500
FILM_FRAMES=FILM_END-FILM_SKIP
FILM_PERIOD=1115267  # ciclos de 16,78 MHz por fotograma (15 fps)

# The six CDP streams share a canvas. Decode the installed deltas offline,
# retaining the screen across files. Format reference: xesf/ignition, cdp.c.

def frames(root):
    pixels=bytearray(64000)
    for name in ("Ign1","Ign2","Ign3_0","Ign3_1","Ign3_2","Ign3_3"):
        raw=(root/"Baltazar/data"/(name+".cdp")).read_bytes()
        if raw[:6]!=b'CDP\0d\0' or struct.unpack_from("<HH",raw,10)!=(320,200):
            raise ValueError(f"Unknown CDP format: {name}")
        pal=raw[16:784]
        i=784
        n=0
        while i<len(raw):
            pos=0
            while i<len(raw):
                op=raw[i]
                i+=1
                if op==255:
                    break
                if op<=246:
                    if op==246:
                        op=raw[i]
                        i+=1
                    if pos<64000:
                        pixels[pos]=op
                    pos+=1
                elif op<=250:
                    pos+=op-245
                else:
                    count=raw[i]
                    i+=1
                    if op in (252,254):
                        count+=raw[i]*256
                        i+=1
                    if op>=253:
                        count=count or (256 if op==253 else 65536)
                        if pos<64000:
                            pixels[pos:pos+count]=raw[i:i+1]*min(count,64000-pos)
                        i+=1
                    pos+=count
            n+=1
            yield name,pal,pixels
        if n!=struct.unpack_from("<H",raw,6)[0]:
            raise ValueError(f"Incomplete animation: {name}")

def film(root):
    # Copy runs of changed 32-bit words. Merge single-word gaps so the
    # decoder is linear even for high-contrast checkerboard textures.
    previous = array("I",[0])*9000
    data = bytearray()
    last = None
    cols = [(4*i+2)//3 for i in range(240)]
    lookup = [(4*y+2)//3*320+x for y in range(150) for x in cols]
    for n,(name,pal,canvas) in enumerate(frames(root)):
        if n<FILM_SKIP:
            continue
        if n>=FILM_END:
            break
        if name!=last:
            data.extend(struct.pack("<I",0xffffffff))
            for r,g,b in struct.iter_unpack("BBB",pal):
                data.extend(struct.pack("<H",(r>>3)+(g>>3)*32+(b>>3)*1024))
            last = name
        pixels = array("I",bytes(map(canvas.__getitem__,lookup)))
        changed = [i for i,(a,b) in enumerate(zip(previous,pixels)) if a!=b]
        if changed:
            start = end = changed[0]
            for i in changed[1:]+[9999]:
                if i>end+2:
                    data.extend(struct.pack("<HH",start,end-start+1))
                    data.extend(pixels[start:end+1].tobytes())
                    start = i
                end = i
        data.extend(bytes(4))
        previous = pixels
    return data


def sample(path):
    if path.suffix.lower()==".xi":
        b = path.read_bytes()
        size = struct.unpack_from("<I",b,298)[0]
        wide = b[312]&16
        out = bytearray()
        v = 0
        for delta in array("h" if wide else "b",b[338:338+size]):
            v += delta
            out.append((v>>8 if wide else v)&255)
        return bytes(out)
    if path.suffix.lower()==".pat":
        b = path.read_bytes()
        if not b.startswith(b"GF1PATCH110") or b[0x126]&1:
            raise ValueError(path)
        size = struct.unpack_from("<I",b,0xf7)[0]
        u = b[335:335+size]
        unsigned = b[0x126]&2
    else:
        with wave.open(str(path),"rb") as wav:
            if wav.getsampwidth()!=1 or wav.getnchannels()!=1:
                raise ValueError(path)
            u = wav.readframes(wav.getnframes())
            unsigned = True
    if not u:
        raise ValueError(path)
    return bytes(x^128 for x in u) if unsigned else u


def adjust(u,peak):
    a = array("b",u)
    dc = sum(a)/len(a)
    k = peak/max(1,max(a)-dc,dc-min(a))
    return bytes(round((x-dc)*k)&255 for x in a)


def opening_assets(root):
    brand = Path(__file__).parent/"brand"
    data = root/"Baltazar/data"
    splash = bytearray((brand/"gold.gbapal").read_bytes())
    for name in ("glow_a","glow_b"):
        packed = (brand/(name+".4bpp")).read_bytes()
        for v in packed:
            splash.extend((v&15,v>>4))
    if len(splash)!=76832:
        raise ValueError("Invalid credit tiles")
    movie = film(root)
    bank = bytearray()
    entries = bytearray()
    def clip(raw,period=761,padding=8192,loop=False):
        while len(bank)%4:
            bank.append(0)
        entries.extend(struct.pack("<III",len(bank),len(raw),period))
        bank.extend(raw)
        bank.extend((raw*(1+padding//len(raw)))[:padding] if loop else bytes(padding))
    menu = data/"Sound/0_grp0"
    clip((brand/"signature.pcm").read_bytes(),1024)
    # El audio se recorta igual que la imagen para que sigan sincronizados.
    clip(sample(menu/"3_intro.wav")[round(FILM_SKIP*FILM_PERIOD/16777216*22050):
                                     round((FILM_END+1)*FILM_PERIOD/16777216*22050)])
    for name in ("0_sel","1_flip","2_no"):
        clip(adjust(sample(menu/(name+".wav")),74))
    general = root/"GENERAL/SOUND"
    for name in ("SKID/00_S_ASF.XI","COLL/00_me_me.pat","COLL/09_landa.wav",
                 "Boost/02_ok.wav","COLL/03_duns.pat","Div/02_gear.pat"):
        clip(adjust(sample(general/name),78))
    for i in range(4,15):
        sound = next((general/"Boost").glob(f"{i:02}_*"))
        raw = sample(sound)
        if sound.suffix.lower()==".wav":
            with wave.open(str(sound),"rb") as wav:
                hz = wav.getframerate()
        else:
            hz = struct.unpack_from("<H",sound.read_bytes(),0x103)[0]
        clip(adjust(raw,78),round(16777216/hz),padding=4096)
    # Each engine has a low and high voice. Precompute timer divisors
    # from the signed pitch curves in the installed ENGINE.INF files.
    pitch = bytearray()
    cars = ("COOPER","PORSCHE","JEEP","Cop","Mustang","School","Van","VW","Truck","Dodge","Nascar")
    for model in cars:
        folder = root/"CARS"/model/"SOUND"
        inf = (folder/"ENGINE.INF").read_bytes()
        for voice in range(2):
            file = next(folder.glob(f"0{voice}_a.*"))
            engine = adjust(sample(file),43)
            engine = engine[:len(engine)&~3]
            clip(engine,padding=16384,loop=True)
            for x in array("b",inf[voice*400:voice*400+200]):
                hz = max(6000,min(64000,20000+600*x))
                pitch.extend(struct.pack("<H",round(16777216/hz)))
    # Salida y llegada del PC (GENERAL\SOUND\DIV, grupo 4 de race/sound.c):
    # pitido de rojo y ámbar, pitido de verde y vítores del puesto.
    for name in ("00_redye.pat","01_green.pat","05_swosh.wav"):
        sound = general/"Div"/name
        if sound.suffix.lower()==".wav":
            with wave.open(str(sound),"rb") as wav:
                hz = wav.getframerate()
        else:
            hz = struct.unpack_from("<H",sound.read_bytes(),0x103)[0]
        clip(adjust(sample(sound),78),round(16777216/hz),padding=1024)
    for sound in (general/"COLL/04_EXPLO.wav",root/"LEVELS/Canada/Sound/02_light.pat"):
        if sound.suffix.lower()==".wav":
            with wave.open(str(sound),"rb") as wav:
                hz=wav.getframerate()
        else:
            hz=struct.unpack_from("<H",sound.read_bytes(),0x103)[0]
        clip(adjust(sample(sound)[:64000],78),round(16777216/hz),padding=1024)
    return {"signatures":splash,"movie":movie,"sounds":entries,
            "wave_bank":bank,"motor_period":pitch}
