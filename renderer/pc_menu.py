"""Paneles de un jugador de la grabación DOS, adaptados a 240 × 160."""
import struct
from PIL import Image


def pc_assets(raw,colors,glyph,rgb,logo,charts,arrows,cards,names,pages,turns,page,
              backdrop,paste,footer,text,level_count,root):
    def scale(p,w,h,dw,dh):
        return bytes(p[min(h-1,(2*y+1)*h//(2*dh))*w+min(w-1,(2*x+1)*w//(2*dw))]
                     for y in range(dh) for x in range(dw))

    def badge():
        page[:]=backdrop()
        paste(scale(logo,173,57,126,40),126,40,57,1)

    def word(s,font=1):
        letters=[glyph(font,c) for c in s]
        fill=glyph(font,"A")[2][0]
        return b"".join(b"".join(img[y*w:y*w+w] if h else bytes([fill])*w
                           for w,h,img in letters) for y in range(15))

    def panel(x,y,s,font=1,w=None,h=16,centre=False):
        # Original LFTs include the red/blue field behind the letter.
        line=word(s,font) if s else b""
        n=len(line)//15
        tw=min((n*3+2)//4,(w or 240)-h+3)
        w=w or tw+h
        if centre: x-=w//2
        assert x>=0 and x+w<=240 and y>=0 and y+h<=160,(x,y,w,h,s)
        edge=[rgb(*c) for c in [(20,12,8),(255,255,255),(85,88,102)]]
        fill=glyph(font,"A")[2][0]
        for j in range(h):
            r=h/2
            dx=round(r-(r*r-(j+.5-r)**2)**.5)
            a=(y+j)*240+x
            for i in range(dx,w-dx):
                k=min(i-dx,w-1-i-dx,j,h-1-j)
                page[a+i]=fill if k>=3 else edge[k]
        if n:
            th=h-4
            paste(scale(line,n,15,tw,th),tw,th,x+(w-tw)//2,y+2)

    # Bases relativas a 36 + STAGE_COUNT. Las páginas antiguas se mantienen
    # para el cartucho de dos coches y para no renumerar las copas.
    for lines in (("CAMPEONATO","CARRERA UNICA","TIEMPO","PERSECUCION"),
                  ("UN JUGADOR","OPCIONES","MEJORES TIEMPOS","CONTROLES")):
        for i in range(4):
            badge()
            for j,s in enumerate(lines):
                panel(48,50+j*20,s,1 if i==j else 4,h=19)
            footer(("A","ELEGIR"),*((("B","VOLVER"),) if lines[0]=="CAMPEONATO" else ()))
            pages.extend(page)

    # 8..28. Mapa circular y lista simultánea, en el orden de las copas.
    for unlock in range(3):
        for i in range(7):
            badge()
            for j,name in enumerate(names):
                panel(5,40+j*15,name,5 if j>=5+unlock else 1 if i==j else 4,h=15)
            f=(1,2,3,6,4,0,5)[i]*11385
            paste(scale(charts[f:f+11385],115,99,81,73),81,73,157,48)
            if i>=5+unlock:
                text(("GANA NOVATO","GANA AMATEUR")[i-5],196,126,3)
                footer(("B","VOLVER"),("IZQ  DER","CAMBIAR"))
            else:
                footer(("B","VOLVER"),("A","CORRER"))
            pages.extend(page)

    # 29..42. 7 pistas, total y vuelta. Las letras azules de la tabla
    # se copian al abrir la página para poder intercalar marcas de la SRAM.
    records=bytearray()
    a=raw.index(b"OSK\0TOM\0UDS\0EMP\0D S\0")
    for i in range(14):
        page[:]=backdrop()
        panel(12,5,"PISTA",1,77)
        panel(90,5,names[i//2],0,140)
        panel(12,22,"TIEMPO",1,77)
        panel(90,22,"VUELTA" if i%2 else "TOTAL",0,91)
        ini,*times=struct.unpack_from("<20s5d",raw,a+60*i)
        assert sorted(times)==times and 0<times[0]<=times[4]<900
        for j,t in enumerate(times):
            panel(27,46+19*j,str(j+1),0,26,18)
            panel(54,46+19*j,"",0,57,18)
            panel(112,46+19*j,"",0,100,18)
            records+=struct.pack("<H4s",round(t*72),ini[j*4:j*4+4])
        footer(("IZQ DER","PISTA"),("A","TIEMPO"),("B","VOLVER"))
        pages.extend(page)
    letters=bytearray(96*8*10)
    for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:":
        img=word(c,0)
        k=(ord(c)-32)*80
        letters[k:k+80]=scale(img,len(img)//15,15,8,10)

    # Seven settings. Keep the existing credits at 48..60.
    def options(i):
        badge()
        for j,s in enumerate(("MAPA","OBSTACULOS","CLIMA","AUTO ACC","PISTA CD","EFECTOS","DIFICULTAD")):
            panel(17,40+15*j,s,1 if i==j else 4,128,15)
            panel(148,40+15*j,"",0,74,15)
        footer(("SEL","MUSICA"),("A","CAMBIAR"),("B","VOLVER"))
        pages.extend(page)

    for i in range(5):options(i)

    # Garaje. Ficha arriba, el coche girando en el disco central y los dos
    # vecinos seleccionables sobre las flechas de Car_sel.pic.
    thumbnails=bytearray()
    panels=bytearray()
    def obj_tiles(im):
        return b"".join(im.crop((x,y,x+8,y+8)).tobytes()
                        for y in range(0,im.height,8) for x in range(0,im.width,8))
    for i in range(11):
        badge()
        if not i:
            empty=Image.frombytes("L",(240,160),bytes(page)).crop((52,40,188,84))
            panels+=empty.tobytes()
        paste(scale(cards[i*11346:(i+1)*11346],186,61,136,44),136,44,52,40)
        paste(scale(arrows,255,74,210,61),210,61,15,84)
        footer(("B","VOLVER"),("A","ELEGIR"))
        dst=(9+level_count+i)*38400
        pages[dst:dst+38400]=page
        screen=Image.frombytes("L",(240,160),bytes(page))
        card=screen.crop((52,40,188,84)).resize((128,32),Image.Resampling.NEAREST)
        card=card.point(lambda c:0 if c==empty.getpixel((0,0)) else c)
        for x in (0,64): panels+=obj_tiles(card.crop((x,0,x+64,32)))
        if not i: strip=screen.crop((28,84,212,144)).tobytes()
        for f in range(48):
            k=(48*i+f)*6720
            src=Image.frombytes("L",(112,60),bytes(turns[k:k+6720]))
            if not f:
                sheet=Image.frombytes("L",(240,160),bytes(page))
                bg=b"".join(sheet.crop((x,100,x+36,124)).tobytes() for x in (28,176))
                if not i: thumbnails+=bg
                elif thumbnails[:1728]!=bg: raise ValueError("Garage side panels differ")
            thumb=src.resize((32,24),Image.Resampling.NEAREST)
            thumbnails+=thumb.tobytes()
            img=src.resize((79,47),Image.Resampling.NEAREST)
            alpha=img.point(lambda x:255 if x else 0)
            base=Image.frombytes("L",(240,160),bytes(page)).crop((64,84,176,144))
            base.paste(img,(17,6),alpha)
            turns[k:k+6720]=base.tobytes()
    slide=panels+strip
    # 48..60. Créditos al dejar el menú principal en reposo. El orden
    # de los rótulos es el del vídeo; los textos salen del ejecutable local.
    def strings(start,end):
        return [s.decode("latin1").replace("Ó","O") for s in raw[start:end].split(b"\0") if s]
    people=strings(raw.index(b"MARCUS IREMONGER\0"),raw.index(b"OSKAR BURMAN\0")+12)
    jobs=strings(raw.index(b"PRODUCTOR ASISTENTE\0"),raw.index(b"DISEfO DEL JUEGO\0")+16)
    assert len(people)==17 and len(jobs)==12
    badge()
    text("PULSA UNA TECLA",120,148,3)
    pages.extend(page)
    for job,team in ((9,[0]),(0,[8]),(8,[12]),(7,[16]),(11,[15]),(6,[14]),(4,[3]),
                     (5,[13,5,10]),(10,[7,6]),(1,[1]),(3,[11,9,4]),(2,[2])):
        badge()
        title=jobs[job]
        panel(7,50,title,1,min(225,len(word(title))//20+17),17)
        for k,id_ in enumerate(team):
            name=people[id_]
            w=min(220,len(word(name,0))//20+17)
            panel(233-w,125-(len(team)-1-k)*18,name,0,w,17)
        text("PULSA UNA TECLA",120,148,3)
        pages.extend(page)
    options(5)
    for unlocked in range(4):
        for i in range(4):
            badge()
            panel(120,40,"DIFICULTAD",0,116,17,True)
            for j,label in enumerate(("NOVATO","AMATEUR","PRO","ESPEJO")):
                panel(120,60+20*j,label,5 if j>unlocked else 1 if i==j else 4,108,18,True)
            footer(("B","VOLVER"),("A","ELEGIR"))
            pages.extend(page)
    options(6)
    assert len(pages)==(36+level_count+79)*38400
    # Results are native resolution 32x16 OBJ strips. The alternating
    # badges come from the same N_sysgfx sheet as the PC finish table.
    def tiles(w,h=16):
        return bytes(page[(j+y)*240+x] for i in range(0,w,32)
                     for j in range(0,h,8) for k in range(i,i+32,8)
                     for y in range(8) for x in range(k,k+8))
    def blank():
        page[:]=bytes(38400)
    blank()
    panel(0,0,"RESULTADO",1,96)
    header=tiles(96)
    blank()
    panel(0,0,"START REPETIR   A MENU",0,160)
    hint=tiles(160)
    rank=bytearray()
    for i in range(6):
        blank()
        panel(9,0,str(i+1),0,18)
        rank+=tiles(32)
    codes=bytearray()
    badges=bytearray()
    compact=bytearray()
    sysgfx=(root/"N_sysgfx.pic").read_bytes()
    for i,c in enumerate("COO BAN VAC ENF RED BUS MON BUG SMO VEG IGN PL1".split()):
        blank()
        panel(0,0,c,0 if i==11 else 1,32)
        codes+=tiles(32)
        blank()
        at=846+i//4*44*256+i%4*51
        art=b"".join(sysgfx[at+j*256:at+j*256+51] for j in range(44))
        paste(scale(art,51,44,19,16),19,16,6,0)
        badges+=tiles(32)
        if i<11:
            blank()
            paste(scale(art,51,44,16,16),16,16,0,0)
            strip=tiles(32)
            compact+=strip[:128]+strip[256:384]
    cup=bytearray()
    for text,font,width in [("PUNTOS PISTA",1,96),("TOTAL COPA",1,96),
                            ("A CONTINUAR",0,160),("A SIGUIENTE   B MENU",0,160),
                            ("",0,64),("",0,32),("NO SUMA   A SEGUIR",0,160)]:
        blank()
        panel(0,0,text,font,width)
        cup+=tiles(width)
    for i in range(6):
        blank()
        panel(0,0,str(i+1),0,20)
        paste(scale(b"".join(page[y*240:y*240+20] for y in range(16)),20,16,16,16),16,16,0,0)
        strip=tiles(32)
        compact+=strip[:128]+strip[256:384]
    assert len(header+hint+rank+codes+badges)==38*512 and len(cup)==24*512
    def panels(labels,narrow=0):
        out=bytearray()
        for i,label in enumerate(labels):
            blank()
            panel(0,0,label.lstrip("*"),int(label.startswith("*")),96 if i<narrow else 128)
            out+=tiles(128)
        return out
    retry=panels(["*PUESTO 4","*PUESTO 5","*PUESTO 6","*FIN DE COPA",
                  "SIN INTENTOS","1 INTENTO","2 INTENTOS","3 INTENTOS",
                  "REINTENTAR","*REINTENTAR","ABANDONAR","*ABANDONAR","A ACEPTAR"])
    podium=panels(["*ORO","*PLATA","*BRONCE","*FIN DE COPA","VICTORIA","NECESITAS ORO",
                   "CAPE THOR","TOKYO BULLET","MODO ESPEJO","TODO ABIERTO",
                   "COCHE BAN","COCHE MON","COCHE VEG","COCHE IGN","ERROR SRAM","A MENU"],narrow=4)
    ending=panels(["NOVATO","AMATEUR","PRO","ESPEJO","","A MENU",
                   "SIGUE AMATEUR","SIGUE PRO","SIGUE ESPEJO","COPA COMPLETA",
                   "PARA AVANZAR","ACABA EN EL TOP 3"],narrow=6)
    # race/hud.c cuts the retry token and the end-of-game banner from N_sysgfx.
    for at,w,h,dw,dh in [(0x41a,28,25,16,16),(0xc14e,153,50,96,32)]:
        blank()
        art=b"".join(sysgfx[at+j*256:at+j*256+w] for j in range(h))
        paste(scale(art,w,h,dw,dh),dw,dh,0,0)
        if dw==16:
            strip=tiles(32)
            ending+=strip[:128]+strip[256:384]
        else:
            ending+=tiles(dw,dh)
    solo=panels(["FANTASMA GUARDADO","SIN MEJORA","FUERA DE TIEMPO","ERROR SRAM",
                 "SIN GUARDAR","VUELTAS","*CONTRARRELOJ","*MIS VUELTAS"],narrow=5)
    blank()
    panel(0,0,"B MAS  START REP  A MENU",0,160)
    solo+=tiles(160)
    charts=header+hint+rank+codes+badges+cup+compact
    assert len(charts)==36096 and len(retry)==13*2048 and len(podium)==16*2048
    return dict(pc_records=records,pc_letters=letters,pc_thumbs=thumbnails,
                garage_slide=slide,
                ch_results=charts+retry+podium+solo+ending)
