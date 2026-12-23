# SPDX-License-Identifier: MIT
"""Build a small 1930s night station in Blender 5.1. Dimensions are metres.
blender -b -t 4 --factory-startup --python examples/night-line/station.py -- out/hall
"""
import sys
import math
from math import sin, cos, pi, tau
from collections import defaultdict
from pathlib import Path
import random

import bpy
from mathutils import Vector, Matrix

dest = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
dest.mkdir(parents=True, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
rng = random.Random(1907)
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'
materials = {}
parts = defaultdict(lambda: ([], []))
Y = (0, 1, 0)
X = (1, 0, 0)
Z = (0, 0, 1)


def mat(name, rgb, rough=.42, metal=0, emission=None):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes.get('Principled BSDF').inputs
    b['Base Color'].default_value = (*rgb, 1)
    b['Roughness'].default_value = rough
    b['Metallic'].default_value = metal
    if emission:
        power = max(emission)
        b['Emission Color'].default_value = (*(c/power for c in emission), 1)
        b['Emission Strength'].default_value = power
    materials[name] = m
    return name


gold = mat('Brushed brass', (.90,.57,.21), .21,1)
# Solid castings. A back-facing rim can otherwise win a coverage sample
# at grazing angles and reflect light through the outside wall.
materials[gold].use_backface_culling=True
amber = mat('Bronze fillet', (.66,.38,.135), .28,1)
gilt = mat('Gilt lettering', (.60,.39,.12), .42)
aged = mat('Aged bronze', (.30,.18,.07), .52,1)
black = mat('Blued steel', (.03,.043,.05), .3,.62)
ink = mat('Black lacquer', (.013,.018,.022), .28,.2)
iron = mat('Gunmetal', (.067,.082,.08), .29,.53)
blue = mat('Peacock enamel', (.005,.038,.036), .2,.1)
deep = mat('Bottle enamel', (.004,.026,.026), .2,.1)
cream = mat('Ivory porcelain', (.71,.59,.395), .31)
clay = mat('Sienna', (.35,.061,.021), .34)
paper = mat('Vellum', (.67,.49,.25), .71)
wall = mat('Stone joints', (.10,.13,.115),.78)
sign = mat('Satin enamel', (.009,.061,.071), .49,.16)
leather = mat('Chestnut hide', (.22,.048,.012), .55)
cover = mat('Navy cloth', (.022,.040,.090),.6)
thread = mat('Waxed linen', (.53,.28,.086), .72)
marble = mat('Green marble', (.023,.049,.043),.17)
wood = mat('Walnut', (.214,.059,.022),.34)
worktop = mat('Counter walnut', (.205,.098,.046),.24)
red = mat('Oxide red', (.31,.032,.017),.27)
glass = mat('Night panes', (.007,.021,.033),.12,.42)
hide = mat('Black hide', (.016,.017,.020),.46)
shade = mat('Green glass', (.008,.19,.055),.1,0,(.012,.23,.055))
light = mat('Opal glass', (.87,.62,.3), .32,0,(4.9,2.1,.62))
pearl = mat('Lit dial', (.7,.55,.3), .42,0,(1.48,.93,.45))
orange = mat('Incandescent type', (.69,.19,.026),.27,0,(2.7,.63,.084))
mint = mat('Neon', (.046,.53,.42),.2,0,(.11,4.2,3.55))
cool = mat('Platform skylight', (.042,.19,.28),.3,0,(.016,.085,.25))
tiles = [mat('Glaze %d' % i, (.017+i*.002,.111+i*.012,.113+i*.009),.18+i*.033) for i in range(6)]
floor = [mat('Terrazzo %d' % i, (.077+i*.009,.077+i*.009,.071+i*.009), .19+i*.014) for i in range(4)]


def geo(m, vs, fs, bevel=0, smooth=False, name=''):
    vertices, faces = parts[(m,bevel,smooth,name)]
    base = len(vertices)
    vertices.extend(vs)
    faces.extend(tuple(base+i for i in f) for f in fs)


def box(m,x,y,z,w,d,h,b=.002,angle=0,name=''):
    ca,sa=cos(angle),sin(angle)
    pts=[(x+u*ca+v*sa,y+t,z+v*ca-u*sa)
         for v in (-h/2,h/2) for t in (-d/2,d/2) for u in (-w/2,w/2)]
    geo(m,pts,[(0,2,3,1),(4,5,7,6),(0,1,5,4),(1,3,7,5),(3,2,6,7),(2,0,4,6)],
        min(b,min(w,d,h)*.42),False,name)


def rod(m,a,b,r,n=12,r2=None,name=''):
    a,b=Vector(a),Vector(b)
    axis=(b-a).normalized()
    u=axis.orthogonal().normalized()
    v=axis.cross(u)
    points=[p+size*(u*cos(tau*i/n)+v*sin(tau*i/n))
            for p,size in [(a,r),(b,r if r2 is None else r2)] for i in range(n)]
    faces=[(i,(i+1)%n,n+(i+1)%n,n+i) for i in range(n)]
    faces.extend([tuple(reversed(range(n))),tuple(range(n,n*2))])
    geo(m,points,faces,0,True,name)


def post(m,x,y,z0,z1,r,n=24,r2=None):
    rod(m,(x,y,z0),(x,y,z1),r,n,r2)


def dial(m,x,y,z,r,d,n=64):
    rod(m,(x,y-d/2,z),(x,y+d/2,z),r,n)


def lathe(m,x,y,profile,n=32):
    pts=[(x+r*cos(tau*i/n),y+r*sin(tau*i/n),z) for z,r in profile for i in range(n)]
    fs=[(j*n+i,j*n+(i+1)%n,(j+1)*n+(i+1)%n,(j+1)*n+i)
        for j in range(len(profile)-1) for i in range(n)]
    fs.extend([tuple(reversed(range(n))),tuple(range(len(pts)-n,len(pts)))])
    geo(m,pts,fs,0,True)


def ring(m,x,y,z,r,t,start=0,end=tau,n=96):
    # Round moulding swept around the station clock or arch, facing -Y.
    k=8
    vs=[]
    closed=abs(end-start-tau)<1e-5
    for i in range(n if closed else n+1):
        a=start+(end-start)*i/n
        for j in range(k):
            b=tau*j/k
            vs.append((x+(r+cos(b)*t)*cos(a), y+sin(b)*t,z+(r+cos(b)*t)*sin(a)))
    fs=[(i*k+j,i*k+(j+1)%k,((i+1)*k+(j+1)%k)%len(vs),((i+1)*k+j)%len(vs))
        for i in range(n) for j in range(k)]
    if not closed:
        # The end faces point away from the sweep and stay flat.
        fs.extend([tuple(reversed(range(k))),tuple(range(n*k,(n+1)*k))])
    geo(m,vs,fs,0,True)


def text(m,letters,x,y,z,height,width=None,spacing=1.1):
    curve=bpy.data.curves.new('Cast lettering','FONT')
    curve.body=letters
    curve.size=height
    curve.align_x='CENTER'
    curve.align_y='CENTER'
    curve.space_character=spacing
    curve.extrude=.0028
    curve.bevel_depth=.0006 if height>.12 else 0
    curve.bevel_resolution=1
    curve.resolution_u=4
    obj=bpy.data.objects.new('Lettering',curve)
    scene.collection.objects.link(obj)
    bpy.context.view_layer.update()
    w=min(1.,width/max(obj.dimensions.x,.001)) if width else 1.
    ev=obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh=ev.to_mesh()
    geo(m,[(x+v.co.x*w,y-v.co.z,z+v.co.y) for v in mesh.vertices],
        [tuple(p.vertices) for p in mesh.polygons])
    ev.to_mesh_clear()
    bpy.data.objects.remove(obj,do_unlink=True)
    bpy.data.curves.remove(curve)


def fluted(x,y,top=4.96):
    lathe(black,x,y,[(0,.292),(.08,.292),(.115,.26),(.17,.24),(.22,.225),
                     (.75,.21),(.79,.237),(.86,.235),(.91,.182),(top-.4,.16),
                     (top-.36,.19),(top-.28,.21),(top-.24,.26),(top-.16,.28),(top,.32)])
    for h,r in [(.09,.27),(.22,.232),(.78,.238),(.848,.24),(.948,.196),
                (top-.42,.19),(top-.365,.201),(top-.22,.28),(top-.145,.296)]:
        post(gold,x,y,h,h+.025,r,32)
    for i in range(20):
        u,v=cos(tau*i/20),sin(tau*i/20)
        rod(amber,(x+.18*u,y+.18*v,.94),(x+.16*u,y+.16*v,top-.4),.012,8)
    box(iron,x,y,top-.065,.73,.73,.13,.022)


def pendant(x,y,z,ceiling=5.28,r=.225):
    post(black,x,y,z+.25,ceiling,.015)
    post(gold,x,y,z+.24,z+.4,.033)
    post(gold,x,y,ceiling-.04,ceiling,.118)
    lathe(amber,x,y,[(z+.14,.158),(z+.18,.155),(z+.23,.095),(z+.29,.044)])
    lathe(light,x,y,[(z+sin(a)*r, max(r*cos(a),.002)) for a in
                    [-pi/2+pi*i/16 for i in range(17)]])
    # Rolled rims and six curved supports around the opal shade.
    for a in range(6):
        def arc(h):
            radius=(r+.002)*cos(h)
            return (x+radius*cos(a*tau/6),y+radius*sin(a*tau/6),z+(r+.002)*sin(h))
        for j in range(10):
            rod(amber,arc(-1.06+j*.19),arc(-1.06+(j+1)*.19),.004,6)
    for h,rad in [(-.223,.066),(-.203,.118),(-.16,.172),(.13,.189),(.15,.177),(.17,.152)]:
        post(gold,x,y,z+h,z+h+.023,rad)
    post(amber,x,y,z-.257,z-.21,.036)
    post(gold,x,y,z-.277,z-.254,.023)


def panel(x,w,y,z,h,m=blue):
    box(m,x,y,z,w,.16,h,.016)
    for dx in [-w/2+.033,w/2-.033]:
        box(gold,x+dx,y-.083,z,.023,.013,h-.05)
    for dz in [-h/2+.034,h/2-.034]:
        box(gold,x,y-.083,z+dz,w-.05,.013,.024)
    for dx in [-w/2+.082,w/2-.082]:
        for dz in [-h/2+.082,h/2-.082]:
            dial(amber,x+dx,y-.084,z+dz,.011,.014,10)


# Entrance floor. Recessed brass tracks meet the base of each column.
box(wall,0,-.8,-.095,14,9,.17)
for row in range(14):
    for col in range(22):
        x=(col-10.5)*.62
        y=(row-8.5)*.62
        m=rng.choice(floor) if (col+row)%2==0 else marble
        box(m,x,y,-.021,.617,.617,.042,.003)
for y in [-.98,-1.05,-3.72,-3.80]:
    box(amber,0,y,.001,13.7,.027,.003,0)
for x in [-2.49,-2.56,2.49,2.56]:
    box(gold,x,-2.388,.0015,.028,2.67,.003,0)

# Counter and glazed ceramic wall.
for side in [-1,1]:
    box(wall,3.59*side,.26,2.6,5.82,.44,5.2,.01)
box(wall,0,.26,.65,1.36,.44,1.3,.01)
box(wall,0,.26,3.85,1.36,.44,2.7,.01)
for row in range(26):
    for col in range(-16,17):
        x=col*.4+(row%2)*.2
        if abs(x)<2.05 and row<14:continue
        tile=cream if row in (4,20) else amber if row==5 else rng.choice(tiles)
        box(tile,x,.019,.101+row*.2,.396,.049,.196,.006)
box(marble,0,-.013,.11,13,.105,.22,.006)
box(amber,0,-.032,.225,13,.08,.019)
for x in [-2.42,2.42,-5.96,5.96]:
    fluted(x,-.29)
    fluted(x if abs(x)>5 else 1.53*x,-4.47)
for z,w,y,m,h in [(4.85,13,-.03,amber,.082),(4.94,13,-.08,black,.13),
                   (5.06,13,-.115,gold,.044),(5.16,13,-.17,deep,.15)]:
    box(m,0,y,z,w,.56,h,.016)
box(deep,0,-2.45,5.44,14,6,.32)
for x in range(-6,7):
    box(wood,x,-2.49,5.21,.153,5.87,.153,.015)
    box(amber,x,-2.49,5.12,.088,5.87,.036,.007)
for y in [-4.47,-2.45,-.29]:
    box(deep,0,y,5.08,13.8,.42,.26,.025)
    box(amber,0,y,4.949,13.85,.45,.026)
for x in [-4.8,4.8,-1.64,1.64]:
    pendant(x,-1.08,3.87 if abs(x)>2 else 3.91)
for x in [-3.63,3.63]:
    pendant(x,-3.5,4.23)

# Vaulted fanlight, with gold ribs and scalloped enamel trim.
# A semicircle keeps the open service window below it unobstructed.
for m,y,r,t in [(black,-.029,2.12,.095),(cool,-.086,2.01,.026)]:
    edge=[(r*cos(tau*i/128),2.42+r*sin(tau*i/128)) for i in range(65)]
    n=len(edge)
    geo(m,[(x,y+offset,z) for offset in (-t/2,t/2) for x,z in edge],
        [tuple(range(n)),tuple(reversed(range(n,n*2)))] +
        [(i,i+n,(i+1)%n+n,(i+1)%n) for i in range(n)])
for r in [.43,.52,1.18,1.24,1.94,2.,2.075,2.13]:
    ring(gold if r in [.52,1.24,2.075,2.13] else black,0,-.14,2.42,r,.022,0,pi)
for i in range(29):
    a=pi*i/28
    u,v=cos(a),sin(a)
    rod(black,(u*.25,-.138,2.42+v*.25),(u*2.03,-.138,2.42+v*2.03),.025 if i%2==0 else .013,10)
    if i%2:
        dial(amber,1.82*u,-.164,2.42+1.82*v,.061,.025,24)
        dial(light,1.82*u,-.18,2.42+1.82*v,.041,.018,24)
for i in range(14):
    a=pi*(i+.5)/14
    ring(amber,1.58*cos(a),-.166,2.42+1.58*sin(a),.161,.012,0,tau,28)

books=random.Random(23)
def parcel(x,y,z,w,d,h):
    box(paper,x,y,z+h/2,w,d,h,.006)
    box(thread,x,y,z+h/2,.0045,d+.004,h+.004,0)
    box(thread,x,y,z+h/2,w+.004,.0045,h+.004,0)
    # A flat bow at the front knot.
    for s in (-1,1):
        rod(thread,(x,y-d/2-.004,z+h*.62),(x+s*.026,y-d/2-.006,z+h*.62+.012),.0028,6)
        rod(thread,(x,y-d/2-.004,z+h*.62),(x+s*.017,y-d/2-.006,z+h*.62-.018),.0022,6)


def shelf(left,right,z,front,room):
    """Fill one shelf from left to right with bound volumes, ledgers lying flat and parcels."""
    x=left+.01
    while x<right-.05:
        kind=books.random()
        if kind<.58:
            cloth=books.choice([red,deep,cover,leather])
            for _ in range(books.randint(3,7)):
                w,h=books.uniform(.024,.043),room*books.uniform(.62,.92)
                if x+w>right:
                    break
                y=front+books.uniform(.0,.012)
                box(cloth,x+w/2,y+.07,z+h/2,w-.0012,.14,h,.005)
                for k,band in ((.13,.0050),(.21,.0022),(.80,.0060)):
                    box(gilt,x+w/2,y+.069,z+h*k,w-.0006,.1408,band,0)
                x+=w
            x+=.012
        elif kind<.80:
            w,h=books.uniform(.17,.24),0
            for _ in range(books.randint(2,4)):
                t=books.uniform(.018,.034)
                box(books.choice([red,paper,cover,leather]),x+w/2,front+.08,z+h+t/2,w-books.uniform(0,.03),.15,t-.001,.003)
                h+=t
            x+=w+.02
        else:
            w=books.uniform(.15,.21)
            if x+w<right:
                parcel(x+w/2,front+.08,z,w,.15,room*books.uniform(.45,.68))
            x+=w+.02


def lamp(x,y,z):
    """A banker's lamp. The shade is green glass over a lit bowl."""
    lathe(gold,x,y,[(z,.076),(z+.010,.078),(z+.016,.070),(z+.030,.030),(z+.046,.017),(z+.070,.020),(z+.082,.013),
                    (z+.150,.010),(z+.163,.017),(z+.176,.011),(z+.228,.010)],32)
    lathe(shade,x,y,[(z+.216,.150),(z+.219,.153),(z+.236,.150),(z+.262,.136),(z+.285,.110),(z+.301,.074),(z+.309,.034)],40)
    lathe(gold,x,y,[(z+.306,.034),(z+.313,.036),(z+.318,.022),(z+.326,.012),(z+.338,.014),(z+.346,.004)],24)
    post(light,x,y,z+.212,z+.222,.140,32)
    ring_=[(x+.151*cos(tau*i/40),y+.151*sin(tau*i/40),z+.217) for i in range(40)]
    for a,b in zip(ring_,ring_[1:]+ring_[:1]):
        rod(gold,a,b,.0032,6)
    # Pull chain.
    for k in range(12):
        lathe(gold,x+.075,y-.05,[(z+.206-k*.0085+.003*sin(a),max(.003*cos(a),.0004)) for a in (-pi/2,-.6,.6,pi/2)],6)


def rest(x,half):
    """A padded leather roll on a brass stand with a shallow tray."""
    for side in (-1,1):
        box(aged,x+side*half,-.425,1.163,.014,.120,.110,.005)
    box(hide,x,-.425,1.221,2*half+.030,.110,.038,.017)
    box(gold,x,-.425,1.112,2*half+.036,.150,.008,.0025)
    box(aged,x,-.495,1.117,2*half+.030,.014,.014,.006)


# Oak ticket office. Three bays, black inset shutters, grille, slot and fluted pilasters.
box(wood,0,-.134,.665,4.21,.22,1.33,.012)
box(wood,-1.374,-.134,1.885,1.444,.22,1.113,.012)
# The right bay is open to a shallow case of shelves.
box(wood,1.374,.026,1.885,1.444,.024,1.113)
for x in [.70,2.075]:
    box(wood,x,-.134,1.885,.05,.22,1.113,.006)
box(wood,0,-.134,2.56,4.21,.22,.24,.012)
for x in [-1.34,0,1.34]:
    panel(x,1.236,-.253,.51,.89,deep)
    panel(x,.986,-.342,.51,.68,blue)
    if x == 0:
        # A night window with files, parcels and a desk lamp.
        box(wood,0,.604,1.87,1.3,.04,1.32)
        for side in (-1,1):
            box(wood,side*.634,.096,1.87,.05,1.016,1.32)
        for z in [1.32,1.62,1.91,2.2]:
            box(wood,0,.42,z,1.225,.323,.024,.003)
        for z in [1.332,1.632,1.922]:
            shelf(-.60,.60,z,.27,.25)
        lamp(-.33,-.10,1.361)
        box(marble,0,.047,1.324,1.215,.71,.075,.005)
    elif x > 0:
        for z in [1.345,1.655,1.94,2.2]:
            box(wood,x,-.10,z,1.31,.21,.022,.003)
        for z in [1.356,1.666,1.951]:
            shelf(x-.61,x+.61,z,-.19,.24)
    else:
        box(glass,x,-.253,1.888,1.24,.037,1.527,.009)
    # Slatted shutters. Two are half raised.
    for i in range(0 if x<0 else 9,12):
        box(iron if i%4 else black,x,-.29,1.374+i*.105,1.164,.043,.091,.009)
    for h in [1.32,2.505]:
        box(amber,x,-.36,h,1.207,.08,.055,.006)
    for i in range(-7,8):
        post(gold,x+i*.074,-.355,1.34,2.5,.008,8)
    for h in [1.49,2.37]:
        box(gold,x,-.366,h,1.156,.027,.029)
    dial(black,x,-.397,1.865,.233,.051)
    dial(amber,x,-.433,1.865,.21,.038)
    dial(ink,x,-.454,1.865,.174,.022)
    for i in range(-4,5):
        h=math.sqrt(.157**2-(i*.034)**2)
        box(gold,x+i*.034,-.474,1.865,.012,.02,h*2)
    # Under the grille, a pass-through behind a padded rest. The monitor stands before the right one.
    box(black,x,-.31,1.196,.64,.10,.140,.016)
    box(ink,x,-.363,1.190,.56,.012,.085,.004)
    if x<=0:
        rest(x+(.02 if x==0 else 0),.215 if x==0 else .30)
for i in range(4):
    x=(i-1.5)*1.34
    box(deep,x,-.367,1.861,.137,.175,1.51,.018)
    for t in range(-1,2):
        post(gold,x+t*.036,-.461,1.19,2.579,.009,8)
    for z in [1.175,2.517]:
        box(amber,x,-.37,z,.176,.222,.068,.008)
for z,h,w,d,m in [(.977,.083,4.23,.7,amber),(1.05,.085,4.27,.85,marble),
                   (1.097,.022,4.29,.866,worktop),(2.552,.126,4.25,.68,black),(2.627,.037,4.31,.72,gold)]:
    box(m,0,-d*.5,z,w,d,h,.008)

# A brass nosing guards the walnut edge, with a fine bead below it.
for y,z,r in [(-.8655,1.0962,.0126),(-.859,1.0775,.0052)]:
    rod(gold,(-2.152,y,z),(2.152,y,z),r,20)
for x in (-2.145,2.145):
    rod(gold,(x,-.8655,1.0962),(x,-.012,1.0962),.0126,20)

# Enamel fascia and winged station clock.
panel(0,4.3,-.481,2.882,.515,deep)
# Recess the packing strip between the enamel and the underside of the bronze cap.
# The fascia ends at 3.1395 m and the moulding starts at 3.1455 m.
box(black,0,-.481,3.1425,4.282,.115,.006,.0008)
# The stacked cap mouldings have a one-millimetre bedding strip.
box(black,0,-.33,3.195,4.281,.60,.001,0)
text(light,'N I G H T    L I N E',0,-.577,2.892,.368,3.02,1.055)
for side in [-1,1]:
    for k in range(3):
        box(mint,side*1.806,-.583,2.819+k*.061,.155+k*.077,.026,.014)
for z,d in [(3.17,.72),(3.22,.66)]:
    box(amber,0,-d/2,z,4.32,d,.049,.009)
for i in range(35):
    x=-2.037+i*.1198
    dial(gold,x,-.688,2.556,.020,.026,12)
    # The bulbs hang a little below their caps.
    lathe(light,x,-.712,[(2.552+.030*sin(a),max(.030*cos(a),.001)) for a in [-pi/2+pi*j/7 for j in range(8)]],12)
for x in (-1,1):
    for i in range(4):
        width=.68-i*.107
        box(gold,x*(.407+width/2),-.406,3.681-i*.082,width,.138,.057,.006)
        box(black,x*(.403+width/2),-.418,3.721-i*.082,width,.109,.019)
cz=3.625
for y,r,d,m in [(-.302,.514,.343,black),(-.483,.499,.048,gold),
                 (-.513,.457,.057,deep),(-.55,.427,.026,pearl)]:
    dial(m,0,y,cz,r,d,96)
for r in [.365,.414,.451,.48]:
    ring(amber,0,-.569,cz,r,.009)
for i in range(60):
    a=i*tau/60
    box(black,.334*sin(a),-.574,cz+.334*cos(a),.015 if i%5==0 else .007,.015,
        .068 if i%5==0 else .028,.001,a)
for i in range(1,13):
    a=i*tau/12
    text(ink,str(i),.246*sin(a),-.582,cz+.246*cos(a),.076,.12)
for a,length,w in [(tau*10.15/12,.211,.036),(tau*9/60,.292,.022)]:
    box(ink,sin(a)*length*.41,-.601,cz+cos(a)*length*.41,w,.023,length*1.18,.003,a)
box(red,0,-.625,cz+.121,.009,.009,.393,.002,0,'Seconds')
dial(gold,0,-.637,cz,.039,.037,24)
dial(ink,0,-.66,cz,.019,.015,24)

# Recessed route diagram, numbered enamel plates and departure board.
for x in [-4.18,4.18]:
    panel(x,2.52,-.122,2.016,1.63,ink)
    panel(x,2.54,-.208,2.96,.355,red if x<0 else deep)
    text(pearl,'RAILWAY   MAP' if x<0 else 'DEPARTURES',x,-.302,2.967,.21,2.15,1.23)
    panel(x,.84,-.124,3.825,.749,sign)
    text(mint,'06' if x<0 else '07',x,-.225,3.83,.568,.703)
    for k in range(3):
        for side in (-1,1):
            box(gold,x+side*(.57+.032*k),-.087,3.9-.068*k,.218+.064*k,.086,.016,.005)
    for h in [.63,.86]:
        rod(amber,(x-1.42,-.225,h),(x+1.42,-.225,h),.028,14)
    for dx in [-1.34,0,1.34]:
        post(black,x+dx,-.225,.05,.92,.038,16)
        post(gold,x+dx,-.225,.89,.954,.05,16)
        post(black,x+dx,-.225,.0,.08,.096,24)

routes=[('22:12','PERSEID','06'),('22:28','LYRA BAY','07'),('22:36','EAST PORT','05'),
        ('22:44','CALLISTO','03'),('22:52','ORION','04'),('23:07','NORTH END','07')]
for i,(hour,city,track) in enumerate(routes):
    z=2.58-i*.227
    for j,c in enumerate(hour.ljust(6)+city.ljust(10)+track):
        x=4.18+(j-8.5)*.126
        box(iron,x,-.222,z,.119,.022,.205,.005)
        if c!=' ':
            text(orange if i==1 else pearl if j<16 else mint,c,x,-.242,z,.157,.108)
        box(ink,x,-.248,z,.12,.011,.007,0)

for i,m in enumerate([mint,orange,pearl]):
    pts=[]
    for j in range(9):
        x=-5.23+j*.264
        z=[1.58,2.0,2.47][i]
        z+=([0,.17,.17,0,.0,0,.23,.23,.11],
            [.2,.2,0,0,0,-.237,-.237,0,0],
            [0,0,-.19,-.19,-.48,-.48,-.28,-.28,-.28])[i][j]
        pts.append((x,-.236-i*.025,z))
    for a,b in zip(pts,pts[1:]):rod(m,a,b,.012,8)
    for x,y,z in pts:
        dial(black,x,y-.008,z,.049,.021,16)
        dial(m,x,y-.022,z,.031,.011,16)

# Two slatted benches, forged curved supports, and a travel case.
def bench(x,y):
    for dx in (-.96,.96):
        for depth in (-.18,.18):
            post(black,x+dx,y+depth,.033,.46,.042,12,.028)
            post(amber,x+dx,y+depth,.01,.063,.071)
        box(black,x+dx,y,.412,.092,.605,.08,.019)
        post(black,x+dx,y+.215,.12,.951,.038,16)
        rod(black,(x+dx,y-.205,.452),(x+dx,y-.205,.624),.028,12)
        rod(black,(x+dx,y-.205,.624),(x+dx,y+.215,.624),.029,12)
    for i in range(5):
        box(wood,x,y-.203+i*.091,.471,2.19,.079,.049,.012)
        box(wood,x,y+.212,.562+i*.086,2.19,.042,.071,.011)
        for dx in [-.96,.96]:dial(amber,x+dx,y+.185,.562+i*.086,.01,.013,12)

bench(-4.155,-.911)
bench(4.155,-.911)
for i,(x,y,z,w,h,d,m) in enumerate([(-2.914,-1.43,.234,.74,.46,.317,wood),
                                     (-2.67,-1.889,.174,.655,.336,.233,red)]):
    box(m,x,y,z,w,d,h,.033,name="CaseBody%d"%i)
    for side in (-1,1):
        edge=z+side*(h*.5-.035)
        box(leather,x,y-d*.5,edge,w-.051,.012,.026,.004)
        for stitch in range(34):
            box(thread,x+(stitch-16.5)*(w-.082)/34,y-d*.5-.0062,edge,.01,.0014,.002,0)
        box(leather,x+side*(w*.5-.034),y-d*.5,z,.025,.014,h-.081,.004)
    # The lid joint crosses behind the hasps. Keep the 07 plate below the bead.
    front=y-d*.5
    lid=z+.013
    top=z+.5*h
    box(leather,x,y,lid,w+.002,d+.003,.014,.005)
    for s in (-1,1):
        cx=x+s*w*.324
        # A continuous dark strap with two rows of saddle stitching.
        box(black,cx,y,z,.041,d+.016,h+.01,.009)
        for k in range(25):
            height=z+(k-12)*(h-.04)/24
            for side in (-1,1):
                box(leather,cx+side*.015,front-.0082,height,.0015,.0009,.006,.0003)
        # Paired latch plates, hinge knuckles, rolled lever and a recessed pin.
        for dz in (-.019,.019):
            box(amber,cx,front-.011,lid+dz,.052,.007,.035,.0028)
            box(gold,cx,front-.0147,lid+dz,.046,.0018,.030,.0007)
            for u in (-.017,.017):
                dial(iron,cx+u,front-.016,lid+dz,.0025,.0018,12)
        for u in (-.016,0,.016):
            rod(amber,(cx+u-.007,front-.017,lid+.015),(cx+u+.007,front-.017,lid+.015),.004,16)
        box(gold,cx,front-.020,lid-.002,.022,.006,.037,.002)
        dial(black,cx,front-.023,lid-.009,.005,.002,24)
        dial(amber,cx,front-.024,lid-.009,.0034,.002,16)
        box(ink,cx,front-.025,lid-.009,.001,.0008,.005,.0003,s*.43)
        box(amber,cx,front-.023,lid-.019,.026,.008,.006,.002)
        # Wrapped corner and two recessed feet. Both bases touch the floor.
        corner=x+s*(w*.5-.036)
        for signZ in (-1,1):
            cz0=z+signZ*(h*.5-.026)
            box(amber,corner,front-.007,cz0,.066,.013,.043,.005)
            for u in (-.021,.021):
                dial(gold,corner+u,front-.014,cz0,.0036,.003,16)
        for t in (-1,1):
            post(iron,corner,y+t*(d*.5-.043),0,z-h*.5+.003,.014,20,.017)
        # Handle pivots and ferrules. The leather grip has a crowned section.
        post(amber,x+s*.112,y,top-.002,top+.006,.021)
        post(gold,x+s*.112,y,top+.006,top+.045,.009)
        dial(amber,x+s*.112,y,top+.047,.014,.029,32)
        dial(gold,x+s*.112,y-.015,top+.047,.006,.004,20)
        rod(gold,(x+s*.083,y,top+.047),(x+s*.107,y,top+.047),.013,24)
    # Sweep one continuous grip with a gradual swell and rounded ends.
    rings=32
    sides=24
    points=[]
    for j in range(rings+1):
        u=2*j/rings-1
        radius=.014+.0025*cos(1.45*pi*u)+.002*abs(u)**8
        for k in range(sides):
            a=tau*k/sides
            points.append((x+.092*u,y+radius*cos(a),top+.047+radius*sin(a)))
    faces=[(j*sides+k,j*sides+(k+1)%sides,(j+1)*sides+(k+1)%sides,(j+1)*sides+k)
           for j in range(rings) for k in range(sides)]
    faces.extend([tuple(reversed(range(sides))),tuple(range(rings*sides,len(points)))])
    geo(leather,points,faces,0,True)

# An enamelled 'closed' plate hangs from the first grille.
for x in (-1.51,-1.17):
    rod(amber,(x,-.511,1.596),(-1.34,-.487,1.76),.004,8)
box(red,-1.34,-.51,1.542,.479,.03,.146,.011,-.038)
text(cream,'CLOSED',-1.34,-.538,1.546,.094,.405)
# Group static objects by material. Keep glass and edge profiles intact.
for (key, bevel, smooth, name), (pts, faces) in parts.items():
    mesh=bpy.data.meshes.new(key)
    mesh.from_pydata(pts,[],faces)
    mesh.update()
    obj=bpy.data.objects.new(name or key,mesh)
    scene.collection.objects.link(obj)
    mesh.materials.append(materials[key])
    if name=='Seconds':
        pivot=Vector((0,-.625,cz))
        mesh.transform(Matrix.Translation(-pivot))
        obj.location=pivot
    if smooth:
        for p in mesh.polygons:
            p.use_smooth=len(p.vertices)==4
    if bevel:
        b=obj.modifiers.new('Rolled edge','BEVEL')
        b.width=bevel
        b.segments=8 if name.startswith('CaseBody') else 1 if key in (*tiles,*floor,marble,cream) else 2
        b.use_clamp_overlap=True
        b.harden_normals=True
        n=obj.modifiers.new('Face normals','WEIGHTED_NORMAL')
        n.keep_sharp=True
    if key in (gold,iron,blue,marble,wood,worktop,red,leather,deep,*tiles,*floor):
        # Box projection in physical units. No shared grain aligned to screen space.
        uv=mesh.uv_layers.new(name='Surface')
        for p in mesh.polygons:
            axis=max(range(3),key=lambda j: abs(p.normal[j]))
            for index in p.loop_indices:
                a=mesh.vertices[mesh.loops[index].vertex_index].co
                u,v=[(a.y,a.z),(a.x,a.z),(a.x,a.y)][axis]
                uv.data[index].uv=(u/1.1,v/1.1) if key==worktop else (u/.85,v/.85)

# Macro and micro variation from original periodic Blender-authored maps.
import numpy as np
rng2=np.random.default_rng(2461)
def field(n):
    v=rng2.normal(0,1,(n,n))
    s=np.arange(512)*n/512
    a=s.astype(int)
    b=(a+1)%n
    t=s-a
    t=t*t*(3-2*t)
    row=v[:,a]*(1-t)+v[:,b]*t
    return row[a]*(1-t[:,None])+row[b]*t[:,None]


def tex(name, rgb, data):
    img=bpy.data.images.new(name,512,512,alpha=True)
    if data:img.colorspace_settings.name='Non-Color'
    rgba=np.ones((512,512,4),dtype=np.float32)
    # Byte buffers are already encoded when passed to Blender's image API.
    pixels=np.clip(rgb,0,1)
    if not data:
        pixels=np.where(pixels<=.0031308,12.92*pixels,1.055*pixels**(1/2.4)-.055)
    rgba[:,:,:3]=pixels
    img.pixels.foreach_set(rgba.flatten())
    img.file_format='PNG'
    img.pack()
    return img


def attach(keys,name,noise,relief):
    dx=(np.roll(noise,-1,axis=1)-np.roll(noise,1,axis=1))*relief
    dy=(np.roll(noise,-1,axis=0)-np.roll(noise,1,axis=0))*relief
    normals=np.stack((-dx,-dy,np.ones_like(dx)),axis=-1)
    normals=normals/np.linalg.norm(normals,axis=-1,keepdims=True)
    bump=tex(name+' normal',normals*.5+.5,True)
    for key in keys:
        m=materials[key]
        nodes=m.node_tree.nodes
        links=m.node_tree.links
        p=nodes.get('Principled BSDF')
        color=np.array(p.inputs['Base Color'].default_value[:3])
        img=tex(key+' base',color*(np.maximum(.3,1+noise))[:,:,None],False)
        orig=nodes.new('ShaderNodeTexImage')
        orig.image=img
        orig.location=(-520,300)
        links.new(orig.outputs[0],p.inputs['Base Color'])
        norm=nodes.new('ShaderNodeNormalMap')
        norm.location=(-240,-80)
        normal=nodes.new('ShaderNodeTexImage')
        normal.image=bump
        normal.location=(-520,-90)
        links.new(normal.outputs[0],norm.inputs[1])
        links.new(norm.outputs[0],p.inputs['Normal'])


stone=.09*field(12)+.09*field(72)+.115*field(260)+.075*field(512)
metal=.074*field(35)+.056*field(256)+.055*field(512)
vein=np.sin(np.arange(512)[None,:]*tau/512*3+field(7)*1.3+field(31)*.4)
attach([marble,*floor],'Terrazzo',stone+.17*np.power(vein,14),.12)
attach([gold,iron],'Foundry',metal,.105)
attach([deep,blue,*tiles],'Glaze',.063*field(9)+.035*field(94)+.04*field(512),.17)
grain=np.sin(np.arange(512)[:,None]*tau/512*29+field(6)*2.1+field(51)*.46)
attach([red,leather],'Hide',.065*field(56)+.1*field(260)+.075*field(512),.42)
# The counter is seen from arm's length, so its veneer is a picture. See art/sources.json.
def veneer(m,name):
    nodes=materials[m].node_tree.nodes
    image=nodes.new('ShaderNodeTexImage')
    image.image=bpy.data.images.load(str(Path(__file__).resolve().parent/'art'/name))
    image.location=(-520,300)
    materials[m].node_tree.links.new(image.outputs[0],nodes.get('Principled BSDF').inputs['Base Color'])


veneer(worktop,'walnut.png')
attach([wood],'Oak',.154*grain+.07*field(150)+.06*field(512),.16)
# Back wall toward +Y. Camera at negative Y matches the public +Z viewer.
bpy.ops.object.camera_add(location=(.29,-6.47,2.03),rotation=(pi/2+.033,0,.043))
scene.camera=bpy.context.object
scene.camera.data.lens=27
scene.render.resolution_x=1672
scene.render.resolution_y=941
bpy.ops.wm.save_as_mainfile(filepath=str(dest/'night-line.blend'))
# Keep the editable Blender file untouched. Evaluate the export copy once
# and store UVs on a binary grid. Bevel interpolation can otherwise vary by
# one float step between processes. At 512 px this rounds by at most 1/256 texel.
graph=bpy.context.evaluated_depsgraph_get()
copies=[]
for obj in scene.objects:
    if obj.type=='MESH' and obj.data.uv_layers:
        evaluated=obj.evaluated_get(graph)
        mesh=bpy.data.meshes.new_from_object(evaluated,preserve_all_data_layers=True,depsgraph=graph)
        for layer in mesh.uv_layers:
            uv=np.empty(len(layer.data)*2,dtype=np.float32)
            layer.data.foreach_get('uv',uv)
            uv=np.rint(uv*65536.)/65536.
            layer.data.foreach_set('uv',uv)
        copies.append((obj,mesh))
for obj,mesh in copies:
    obj.modifiers.clear()
    obj.data=mesh
bpy.ops.export_scene.gltf(filepath=str(dest/'night-line.glb'),export_format='GLB',export_apply=True,
    export_yup=True,export_cameras=False,export_lights=False,export_animations=False,
    export_image_format='AUTO',export_extras=False,export_normals=True,export_tangents=False)
print('Built Night Line',len(parts),'batches')
