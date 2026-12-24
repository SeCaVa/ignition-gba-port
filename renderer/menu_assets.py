"""Build native Mode 4 menu pages and the rotating garage from the installed PC data."""
from functools import lru_cache
from math import cos, sin, tau, hypot
import struct

from vehicles import _triangle

# Indexed by the GBA circuit directory. The PC sheet and name table use
# different orders. Keep the PC place names alongside the translated regions.
ROUTES = ((4,4,"AUSTRIA"), (6,3,"BRASIL"), (1,0,"CANADA"), (3,2,"CARIBE"),
          (0,5,"ISLANDIA"), (5,6,"JAPON"), (2,1,"EE UU"))
FRAMES = 48


def menu_assets(root, levels, meshes):
    data = root/"Baltazar/data"
    colors = list(struct.iter_unpack("BBB",(data/"Menu.col").read_bytes()[8:]))
    if len(colors)!=256:
        raise ValueError("Invalid menu palette")
    palette = struct.pack("<256H",*(r//8+32*(g//8)+1024*(b//8) for r,g,b in colors))

    @lru_cache(None)
    def rgb(r,g,b):
        return min(range(256),key=lambda j:sum((v-w)**2 for v,w in zip(colors[j],(r,g,b))))

    gold, ice, white = rgb(255,200,0), rgb(55,185,253), rgb(255,255,255)
    navy, blue, red = rgb(0,22,57),rgb(0,78,134),rgb(185,16,8)
    steel, grey = rgb(110,110,110),rgb(50,50,50)
    def pic(path,w,h):
        raw = path.read_bytes()
        if struct.unpack_from("<HH",raw,6)!=(w,h) or len(raw)!=846+w*h:
            raise ValueError(f"Unexpected menu image {path}")
        return raw[846:]
    logo = pic(data/"Ign_logo.pic",173,57)
    charts = pic(data/"Trk_spr.pic",115,693)
    cards = pic(data/"bilar.pic",186,671)
    arrows = pic(data/"Car_sel.pic",255,74)
    raw = (root/"Ign_win.exe").read_bytes()
    base = raw.index(b"MOOSEJAW FALLS\0GOLD RUSH")
    names = [raw[base+i*15:base+i*15+15].split(b"\0")[0].decode("ascii") for i in range(7)]
    fonts = [(folder/(name+".lft")).read_bytes() for folder,name in
             ((data,"bluelite"),(data,"red_lite"),(root/"fonts","small"),(root/"fonts","mini"),
              (data,"red_dark"),(data,"red_grey"))]

    @lru_cache(None)
    def glyph(font,c):
        if c==" ":
            return (6 if font<2 else 4),0,b""
        b = fonts[font]
        i = ord(c)-32
        h = struct.unpack_from("<H",b,10)[0]
        offset = struct.unpack_from("<i",b,12+i*4)[0]
        w = struct.unpack_from("<h",b,0x68c+i*2)[0]
        if offset<0 or w<=0:
            raise ValueError(f"Missing menu glyph {c} in {font}")
        return w,h,b[0x84c+offset:0x84c+offset+w*h]

    page = bytearray(240*160)
    def rect(x,y,w,h,ink):
        for j in range(y,y+h):
            page[j*240+x:j*240+x+w] = bytes([ink])*w

    def paste(pixels,w,h,x,y):
        if x<0 or y<0 or x+w>240 or y+h>160 or len(pixels)!=w*h:
            raise ValueError((x,y,w,h,len(pixels)))
        for j in range(h):
            for i,c in enumerate(pixels[j*w:j*w+w]):
                if c:
                    page[(y+j)*240+x+i] = c

    def text(line,cx,y,font=2,ink=None):
        letters = [glyph(font,c) for c in line]
        x = cx-sum(w for w,h,img in letters)//2
        for w,h,img in letters:
            if ink:
                img = bytes(ink if v and sum(colors[v])>210 else v for v in img)
            paste(img,w,h,x,y)
            x += w

    def stripe(y):
        for i in range(60):
            for j in range(2):
                rect(i*4,y+j*4,4,4,grey if (i+j)&1 else 230)

    def bar(cy,w,active):
        # Chrome edge, rounded ends and a specular stripe.
        for j in range(-9,10):
            dx = w//2-9+round((81-j*j)**.5)
            tone = (white,steel,230) if j<0 else (steel,230,grey)
            for k,t in enumerate(tone):
                rect(120-dx+k,cy+j,2*(dx-k),1,t)
            if abs(j)<8:
                shine = j in (-6,-5)
                body = (gold if shine else red) if active else (ice if shine else blue)
                rect(123-dx,cy+j,2*(dx-3),1,body)
        if active:
            for d in range(6):
                for x in (120-w//2-10+d,119+w//2+10-d):
                    rect(x,cy-5+d,1,11-2*d,gold)

    @lru_cache(None)
    def photo(name):
        base = root/"LEVELS"/name/name
        pix = pic(base.with_suffix(".pic"),320,200)
        pal = struct.iter_unpack("BBB",base.with_suffix(".col").read_bytes()[8:])
        tones = [rgb(r*5//8,g*5//8,18+b*5//8) for r,g,b in pal]
        return bytes(tones[pix[(y*5//4)*320+10+x*5//4]] for y in range(160) for x in range(240))

    # Las páginas que no son de pausa van sobre la demo en movimiento, como
    # el PC: CLEAR deja ver la demo y DIM la oscurece con menu_dim. Son dos
    # índices que no usa ningún gráfico ni texto del menú.
    dim = bytes(rgb(r//4,g//4,18+b//4) for r,g,b in colors)
    used = set(logo)|set(charts)|set(cards)|set(arrows)|set(dim)|{0,230}
    used |= set((data/"Menucar.tex").read_bytes())
    for b in fonts:
        used |= set(b[0x84c:])
    free = sorted(set(range(256))-used)
    CLEAR, DIM = free[-1], free[-2]
    dim_demo = bytearray(dim)
    dim_demo[CLEAR] = dim_demo[DIM] = DIM
    over_demo = [False]

    def backdrop():
        over_demo[0] = True
        return bytes([CLEAR])*38400

    def shade(x,y,w,h):
        table = bytes(dim_demo) if over_demo[0] else dim
        for j in range(y,y+h):
            a = j*240+x
            page[a:a+w] = page[a:a+w].translate(table)

    def footer(*hints):
        rect(0,145,240,15,0)
        rect(0,145,240,1,ice)
        for i,(button,action) in enumerate(hints):
            cx = (2*i+1)*120//len(hints)
            bw = max(11,len(button)*5+4)
            ax = sum(glyph(3,c)[0] for c in action)
            left = cx-(bw+4+ax)//2
            rect(left,148,bw,10,blue if button!="B" else red)
            text(button,left+bw//2,149,3,white)
            text(action,left+bw+4+ax//2,149,3)

    def title(label,index,count):
        stripe(0)
        stripe(8)
        rect(0,16,240,3,0)
        rect(0,18,240,1,ice)
        text(label,120,1,0)
        text(f"{index+1:02} DE {count:02}",210,4,3,white)

    def direction(y):
        for side in range(2):
            # Sample only the two blue arrow buttons around the centre badge.
            icon = bytes(arrows[(j*2+1)*255+side*179+i*2] for j in range(37) for i in range(38))
            paste(icon,38,37,4+194*side,y-18)

    pages = bytearray()
    for paused in (False,True):
        labels = (("CONTINUAR","REINICIAR","CONTROLES","MENU PRINCIPAL") if paused else
                  ("CAMPEONATO" if len(levels)==7 else "AUSTRIA",
                   "CARRERA UNICA","CONTRARRELOJ","CONTROLES"))
        for index in range(4):
            over_demo[0] = False
            page[:] = photo(levels[min(3,len(levels)-1)]) if paused else backdrop()
            if paused:
                shade(0,0,240,145)
                text("PAUSA",120,17,1)
            else:
                paste(logo,173,57,34,1)
            for i,line in enumerate(labels):
                cy = 67+i*22
                bar(cy,212 if paused else 194,i==index)
                text(line,120,cy-7,1 if i==index else 0)
            footer(("A","ELEGIR"),*((("B","VOLVER"),) if paused else ()))
            pages.extend(page)

    def controls(manual,paused=False):
        page[:] = backdrop()
        shade(0,0,240,160)
        text("CAMBIO MANUAL" if manual else "CAMBIO AUTOMATICO",120,3,0)
        for i,(button,label) in enumerate((("IZQ  DER","GIRAR"),("A","ACELERAR"),("B","FRENAR" if manual else "FRENAR Y MARCHA ATRAS"),
                ("ARRIBA","TURBO"),("L   R","BAJAR   SUBIR MARCHA" if manual else "CAMARA CERCA   LEJOS"),("L Y R","VOLVER A PISTA"),
                ("ABAJO","MIRAR ATRAS"),("START","PAUSA"))):
            y = 22+15*i
            rect(7,y,65,10,blue)
            text(button,39,y+1,3,white)
            text(label,153,y+1,3)
        footer(("SEL","CAMBIO"),("B","VOLVER")) if not paused else footer(("B","VOLVER"))
        pages.extend(page)

    controls(False)

    for i,name in enumerate(levels):
        frame,place,country = ROUTES[i]
        page[:] = backdrop()
        title("CIRCUITO",place if len(levels)>1 else 0,len(levels))
        shade(118,43,122,75)
        paste(charts[frame*11385:(frame+1)*11385],115,99,5,27)
        text(country,178,49,2,white)
        for j,line in enumerate(names[place].split()):
            text(line,178,65+j*17,0)
        for j in range(len(levels)):
            rect(180-7*len(levels)+14*j,105,10,4,gold if j==place or len(levels)==1 else steel)
        bar(132,182,True)
        text("ELEGIR CIRCUITO",120,127,2)
        footer(("B","VOLVER"),("A","COCHE"),("START","CORRER"))
        pages.extend(page)

    turns = bytearray()

    models = sorted(meshes(data/"Menucar"))
    texture = (data/"Menucar.tex").read_bytes()
    if [m[0] for m in models]!=list(range(11)):
        raise ValueError("Missing garage car")
    for i,_,vertices,faces in models:
        pages.extend(bytes(38400))  # Garaje: se compone después de generar los 48 ángulos.
        mx = (min(v[0] for v in vertices)+max(v[0] for v in vertices))/2
        # Bound the vertical projection over a whole turn, including wheels.
        top = min(.925*y-.38*hypot(x-mx,z) for x,y,z in vertices)
        bottom = max(.925*y+.38*hypot(x-mx,z) for x,y,z in vertices)
        my = (top+bottom)/(2*.925)
        scale = min(1.24,58/(bottom-top),54/max(hypot(x-mx,z) for x,y,z in vertices))
        for frame in range(FRAMES):
            angle = tau*frame/FRAMES+2.55
            c,s = cos(angle),sin(angle)
            points = []
            for x,y,z in vertices:
                rx,rz = c*(x-mx)-s*z,s*(x-mx)+c*z
                points.append((64+rx*scale,64+(.38*rz+.925*(y-my))*scale,.38*(y-my)-.925*rz))
            pixels = bytearray(128*128)
            depth = [float("inf")]*(128*128)
            for face in faces:
                _triangle(points,face,pixels,depth,texture,230)
            for row in range(60):
                src = (row+34)*128+8
                turns.extend(pixels[src:src+112])
    # Keep locked previews separate so the ROM needs no runtime text renderer.
    for i,league in ((4,"NOVATO"),(5,"AMATEUR")):
        start = (9+i)*38400
        page[:] = pages[start:start+38400]
        shade(0,19,240,100)
        rect(0,62,240,23,0)
        text("BLOQUEADO",120,66,1)
        bar(132,182,True)
        text("GANA "+league,120,127,2)
        footer(("B","VOLVER"),("IZQ  DER","CAMBIAR"))
        pages.extend(page)

    for i,league in enumerate(("NOVATO","AMATEUR","PRO")):
        for state in range(4):
            page[:] = backdrop()
            shade(0,0,240,145)
            title("CAMPEONATO",i,3)
            direction(52)
            text(league,120,35,0)
            text(f"{5+i} CARRERAS",120,57,2,white)
            text("3 VUELTAS POR CARRERA",120,73,3)
            text(("PREMIO   CAPE THOR","PREMIO   TOKYO BULLET","TODOS LOS CIRCUITOS")[i],120,91,3,white)
            bar(122,184,True)
            label = ("ELEGIR COCHE","GANA "+("NOVATO" if i==1 else "AMATEUR"),
                     "CONTINUAR COPA","COPA GANADA")[state]
            text(label,120,117,2)
            if state==2:
                footer(("B","VOLVER"),("A","SEGUIR"),("START","NUEVA"))
            elif state==1:
                footer(("B","VOLVER"),("IZQ DER","CAMBIAR"))
            else:
                footer(("B","VOLVER"),("A","COCHE"))
            pages.extend(page)

    # Copa Espejo (4.ª del PC, tras ganar Pro) y contadores «DE 04»: solo se
    # guardan los rectángulos que cambian respecto a las páginas de copa.
    def league_page(i,count,name,prize):
        page[:] = backdrop()
        shade(0,0,240,145)
        title("CAMPEONATO",i,count)
        direction(52)
        text(name,120,35,0)
        text(f"{5+min(i,2)} CARRERAS",120,57,2,white)
        text("3 VUELTAS POR CARRERA",120,73,3)
        text(prize,120,91,3,white)
        return bytes(page)

    def diff(base,variant):
        rows = [y for y in range(160) if base[y*240:y*240+240]!=variant[y*240:y*240+240]]
        out = bytearray()
        while rows:
            band = [rows.pop(0)]
            while rows and rows[0]<=band[-1]+2:
                band.append(rows.pop(0))
            y0,y1 = band[0],band[-1]+1
            xs = [x for y in range(y0,y1) for x in range(240) if base[y*240+x]!=variant[y*240+x]]
            x0,x1 = min(xs),max(xs)+1
            out += bytes((x0,y0,x1-x0,y1-y0))
            for y in range(y0,y1):
                out += variant[y*240+x0:y*240+x1]
        return bytes(out+bytes(4))

    prizes = ("PREMIO   CAPE THOR","PREMIO   TOKYO BULLET","TODOS LOS CIRCUITOS")
    leagues = ("NOVATO","AMATEUR","PRO")
    patches = [diff(league_page(i,3,leagues[i],prizes[i]),league_page(i,4,leagues[i],prizes[i]))
               for i in range(3)]
    patches.append(diff(league_page(2,3,"PRO",prizes[2]),league_page(3,4,"MODO ESPEJO","PREMIO   NUEVO COCHE")))
    blob = bytearray(8)
    for i,p in enumerate(patches):
        struct.pack_into("<H",blob,2*i,len(blob))
        blob += p
    print("Parches de menu",[len(p) for p in patches])

    for choice in range(2):
        page[:] = backdrop()
        paste(logo,173,57,34,2)
        text("CARRERA UNICA",120,67,0)
        for i,line in enumerate(("NORMAL","PRO")):
            bar(100+i*26,170,i==choice)
            text(line,120,93+i*26,1 if i==choice else 0)
        footer(("B","VOLVER"),("A","ELEGIR"))
        pages.extend(page)
    if len(pages)!=(36+len(levels))*38400 or len(turns)!=11*FRAMES*112*60:
        raise ValueError("Menu packing error")
    from pc_menu import pc_assets
    pc=pc_assets(raw,colors,glyph,rgb,logo,charts,arrows,cards,names,pages,turns,page,
                 backdrop,paste,footer,text,len(levels),root)
    controls(True)
    controls(False,True)
    controls(True,True)
    print("Menu sobre la demo: CLEAR",CLEAR,"DIM",DIM)
    return {**pc,"menu_keys":bytes((CLEAR,DIM,0,0)),"menu_dim":dim,"menu_palette":palette,"menu_pages":pages,"garage_views":turns,"menu_patches":bytes(blob)}
