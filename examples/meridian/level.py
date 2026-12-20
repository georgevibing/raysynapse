# SPDX-License-Identifier: MIT
"""Blender 5.1. All dimensions below are metres, Y up. Export one original GLB."""
import bpy
import sys
import random
from math import sin, cos, pi, tau, exp, sqrt
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
random.seed(47)
out = sys.argv[sys.argv.index('--') + 1]
scene = bpy.context.scene
scene.unit_settings.system = 'METRIC'
def pos(x,y,z):
    return (x,-z,y)

def link(obj):
    scene.collection.objects.link(obj)
    return obj

# A small, seamless hammered finish. Preserve its UVs for the game texture packer.
noise = bpy.data.images.new("Hammer", width=128, height=128)
pixels = []
for j in range(128):
    for i in range(128):
        v = .81 + .09 * sin(tau*j/8) * sin(tau*i/16) + random.uniform(-.09,.09)
        pixels.extend((v,v,v,1))
noise.pixels[:] = pixels
noise.pack()

mats, parts = {}, {}
def mat(name, rgb, rough=.54, metal=0, glow=0, grain=False):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes.get('Principled BSDF')
    b.inputs['Base Color'].default_value = (*rgb,1)
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metal
    if glow:
        b.inputs['Emission Color'].default_value = (*rgb,1)
        b.inputs['Emission Strength'].default_value = glow
    if grain:
        node = m.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = noise
        mul = m.node_tree.nodes.new('ShaderNodeMixRGB')
        mul.blend_type='MULTIPLY'
        mul.inputs[0].default_value=1
        mul.inputs[2].default_value=(*rgb,1)
        m.node_tree.links.new(node.outputs['Color'],mul.inputs[1])
        m.node_tree.links.new(mul.outputs[0],b.inputs['Base Color'])
    mats[name] = m
    return name

slate = mat("Obsidian",(.035,.058,.081),.23,.29)
ink = mat("Enamel",(.021,.055,.083),.32,.42)
gold = mat("Brass",(.88,.40,.086),.32,.78)
copper = mat("Copper",(.52,.136,.045),.42,.65,grain=True)
aqua = mat("Verdigris",(.024,.218,.221),.47,.38)
ivory = mat("Limestone",(.64,.48,.316),.7,grain=True)
stone = mat("Masonry",(.46,.29,.198),.68)
brick = mat("Clay",(.435,.093,.052),.65)
saffron = mat("Pennant",(.84,.141,.032),.63)
silk = mat("Velvet",(.37,.021,.036),.7)
silver = mat("Porcelain",(.92,.762,.462),.35)
glow = mat("Filament",(1,.302,.044),.38,0,6)
blue = mat("Phosphor",(.049,.713,.91),.22,0,3.8)
glass = mat("Crystal",(.24,.57,.65),.14)
core = mat("Helios",(1,.362,.06),.25,0,1.1)
sand = [mat('Travertine'+str(i),(.36+i*.035,.295+i*.03,.25+i*.025),.72) for i in range(4)]

# Mesh batches are separated by surface and courtyard, for culling.
area = 'Court'
def mesh(m, vs, fs):
    points, faces = parts.setdefault((area,m),([],[]))
    n = len(points)
    points.extend(pos(*v) for v in vs)
    faces.extend(tuple(i+n for i in f) for f in fs)

def box(m,x,y,z,w,h,d,angle=0):
    c,s = cos(angle),sin(angle)
    mesh(m,[(x+u*c-v*s,y+u*s+v*c,z+t) for t in (-d/2,d/2)
          for u,v in ((-w/2,-h/2),(w/2,-h/2),(w/2,h/2),(-w/2,h/2))],
          [(3,2,1,0),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)])

# Profile is (axis offset, radius), increasing along Y or +Z.
def lathe(m,x,y,z,profile,n=32,front=False,arc=tau,start=0,twist=0):
    vs,fs=[],[]
    for h,r in profile:
        for i in range(n+1):
            t=start+arc*i/n
            a,b=r*cos(t),r*sin(t)
            v=(a,b,h) if front else (a,h,-b)
            u,w=v[0]*cos(twist)-v[1]*sin(twist),v[1]*cos(twist)+v[0]*sin(twist)
            vs.append((x+u,y+w,z+v[2]))
    for j in range(len(profile)-1):
        for i in range(n):
            a=j*(n+1)+i
            fs.append((a,a+1,a+n+2,a+n+1))
    mesh(m,vs,fs)

def band(m,x,y,z,r,w,h,front=False,n=48,arc=tau,twist=0):
    d=h/2
    lathe(m,x,y,z,[(-d,r-w),(-d,r),(d,r),(d,r-w),(-d,r-w)],n,front,arc,twist=twist)

def globe(m,x,y,z,r,sy=1):
    lathe(m,x,y,z,[(sy*r*sin(i*pi/16),r*cos(i*pi/16)) for i in range(-8,9)])

def pillar(x,z,h):
    lathe(ivory,x,0,z,[(0,.52),(.36,.52),(.48,.39),(h-.46,.31),(h-.32,.49),(h,.49)],16)
    for y,r,t in ((.1,.55,.18),(.53,.43,.09),(.72,.41,.075),(h-.51,.36,.15),(h-.19,.52,.11)):
        band(gold,x,y,z,r,.07,t,n=16)
    box(ink,x,h,z,1.16,.22,1.16)

def lamp(x,z,y=0):
    lathe(ink,x,y,z,[(0,.25),(.21,.25),(.32,.13),(1.02,.09),(1.09,.235),(1.21,.23)],12)
    lathe(glow,x,y,z,[(1.2,.18),(1.65,.18)],12)
    for i in range(4):
        box(gold,x+.181*cos(i*pi/2),y+1.43,z+.181*sin(i*pi/2),.034,.49,.034)
    lathe(gold,x,y,z,[(1.65,.25),(1.7,.25),(1.89,.02)],12)

def dome(x,y,z,r):
    lathe(aqua,x,y,z,[(r*sin(t*pi/20),r*cos(t*pi/20)) for t in range(11)],40)
    for t in (0,.12,.43,.77):
        band(gold,x,y+r*t,z,r*sqrt(1-t*t)+.06,.1,.102)
    lathe(gold,x,y+r,z,[(-.16,.2),(.05,.18),(.62,.052),(.83,.01)],16)
    globe(glow,x,y+r+.32,z,.133)

# The causeway and the star path.
box(ink,0,-.55,9,16,1,20)
for i in range(-6,6):
    for j in range(14):
        box(random.choice(sand),(i+.5)*1.3,-.069,(j+.5)*1.35,1.284,.138,1.333)
for s in (-1,1):
    for x,w,m in ((1.85,.29,ink),(1.76,.045,gold),(1.98,.034,gold),(6.64,.12,copper)):
        box(m,s*x,.007,9.45,w,.012,18.9)
    for j in range(14):
        z=.67+1.35*j
        box(gold,s*1.867,.018,z,.113,.024,.19)
    for j in range(6):
        z=1.7+3.1*j
        box(stone,s*7.42,.35,z,1,.7,3)
        box(ivory,s*7.42,.72,z,1.14,.11,3.08)
        lamp(s*7.42,z,.77)
    for j in range(3):
        z=4+j*5.45
        pillar(s*5.56,z,5.1)
        box(gold,s*4.76,4.78,z,2.1,.067,.067)
        # Flexible panels share a local axis. Keep the top edge fixed.
        x0=s*4.4
        for i in range(15):
            yy=4.75-.155*i
            for k in range(6):
                xx=x0-.53+k*.175
                def cloth(a,b):
                    return (a,b,z+.082*sin(6*a+b))
                h=.155 if i<14 else .155+.104*min(k,5-k)
                mesh(saffron,[cloth(xx,yy),cloth(xx,yy-h),cloth(xx+.175,yy-h),cloth(xx+.175,yy)],[(0,1,2,3)])
        for k in (-1,1):
            box(gold,x0+.43*k,4.8,z,.071,.18,.11)
    box(aqua,s*5.56,5.26,9.45,.82,.39,11.98)
    box(gold,s*5.56,5.47,9.45,.93,.055,12)
for z in (4,13.445):
    for r,w,m in ((1.45,.07,ink),(1.28,.046,gold),(.55,.048,ink),(.24,.14,copper)):
        band(m,0,.014,z,r,w,.018,n=64)
    for i in range(12):
        t=tau*i/12
        box(gold,1.05*cos(t),.012,z+1.05*sin(t),.048,.025,.048)

area='Meridian'
# Portico. Two circular turrets flank the central horseshoe arch.
for s in (-1,1):
    x=s*5.53
    box(stone,x,3.8,-.4,6.35,7.6,.8)
    box(ink,x,.48,.06,6.32,.96,.25)
    box(copper,x,6.58,.04,6.42,.39,.2)
    for k in range(3):
        q=s*(3.25+k*1.65)
        box(aqua,q,3.27,.065,1.04,4.14,.18)
        box(silk,q,3.27,.166,.81,3.85,.042)
        band(gold,q,4.62,.24,.31,.05,.08,True,24)
        box(gold,q,3.24,.233,.042,2.13,.07)
    for y,r,t,m in ((0,2.08,8.35,brick),(0,2.22,1,slate),(1,2.19,.15,ivory),
                     (6.2,2.15,.85,aqua),(7,2.22,.13,gold),(8,2.25,.25,ink),(8.2,2.32,.11,gold)):
        band(m,s*8.15,y+t/2,-1.7,r,.19,t,n=32)
    dome(s*8.15,8.31,-1.7,2.15)
    for k in range(9):
        box(gold,s*8.15+(k-4)*.36,6.64,.52,.06,.69,.08)
    pillar(s*2.7,.64,4)
    for v in range(6):
        box(ivory,s*2.29,.35+v*.65,.05,.32,.61,.49)
    for v in range(4):
        box(gold,s*2.15,.5+v*.85,.35,.08,.56,.11)
    lamp(s*3.47,1.13)
box(stone,0,6.98,-.4,5.25,1.24,.8)
for r,w,m,z in ((3.28,.97,stone,-.4),(3.1,.38,aqua,.07),(2.77,.16,gold,.19),
                (2.59,.18,ink,.2),(2.45,.077,glow,.26),(2.32,.21,ivory,.18)):
    band(m,0,3.83,z,r,w,.83 if z<0 else .4,True,48,pi)
for i in range(19):
    a=pi*(i+.5)/19
    box(ivory,2.95*cos(a),3.83+2.95*sin(a),.31,.27,.112,.12,a)
for y,h,w,m in ((7.14,.24,16,copper),(7.51,.49,17,ink),(7.81,.16,17.4,gold)):
    box(m,0,y,-.27,w,h,1.39)
dome(0,7.9,-6.8,5.1)
for r,w,m in ((1.69,.13,gold),(1.4,.15,ink),(.83,.065,gold)):
    band(m,0,8.36,.41,r,w,.29,True,64)
globe(glow,0,8.36,.48,.53)
for i in range(16):
    t=i*tau/16
    box(gold,1.18*cos(t),8.36+1.18*sin(t),.4,.58,.095,.16,t)
# Hall. Polished basalt, radial brass inlay and deep turquoise aisles.
area='Hall'
box(slate,0,-.31,-8.5,17,.62,17)
box(ink,0,7.73,-8.5,17,.46,16.3)
for j in range(6):
    z=-1.13-2.85*j
    box(gold,0,7.4,z,16,.21,.17)
    for s in (-1,1):
        x=s*7.9
        box(ink,x,3.85,z,.39,7.7,2.88)
        box(aqua,s*7.61,3.74,z,.27,5.7,2.32)
        box(gold,s*7.43,3.75,z,.1,4.43,.06)
        box(blue,s*7.36,3.65,z,.07,2.82,.086)
        pillar(s*5.38,z,7.31)
        lamp(s*4.79,z)
        box(gold,s*3.78,.008,z,.064,.012,2.77)
        box(copper,s*4.01,.009,z,.22,.012,2.77)
for s in (-1,1):
    box(stone,s*5.34,3.75,-16.53,6.42,7.5,.9)
    box(silk,s*4.78,4,-16,3.2,6.38,.22)
    for k in range(5):
        box(gold,s*4.78+(k-2)*.65,4,-15.86,.049,6.42,.1)
    box(gold,s*2.12,3.6,-16.01,.16,7.16,.19)
box(ink,0,6.4,-16.55,5,2.4,.88)
for r,w,m in ((3.62,.043,gold),(3.44,.09,copper),(2.48,.038,glow),(1.9,.13,gold)):
    band(m,0,.011,-10,r,w,.018,n=80)
for k in range(36):
    t=tau*k/36
    r=2.89
    box(gold,r*sin(t),.009,r*cos(t)-10,.145,.013,.145)
# Armillary instrument. Rings tilted on three distinct axes.
area='Lens'
for y,r,h,m in ((.09,1.72,.18,copper),(.26,1.56,.31,ink),(.44,1.63,.068,gold),(.67,1.38,.42,aqua),
                (.9,1.39,.068,glow),(1.02,1.48,.17,gold),(1.14,1.32,.09,slate)):
    band(m,0,y,-10,r,r-.04,h)
for r,w,m in ((2.34,.14,gold),(2.15,.07,blue),(1.76,.115,copper),(1.23,.046,gold)):
    band(m,0,3.3,-10,r,w,.146,True,80)
for a in (-.53,.61):
    band(gold,0,3.3,-10,1.93,.117,.15,n=72,twist=a)
for i in range(24):
    t=i*tau/24
    box(gold,2.51*cos(t),3.3+2.51*sin(t),-10,.245 if i%3 else .65,.09,.13,t)
for i in range(5):
    t=i*tau/5+.47
    globe(blue if i%2 else silver,1.75*cos(t),3.3+1.75*sin(t),-9.86,.178)
globe(core,0,3.3,-10,.76)
globe(glass,0,3.3,-10,1.02)
# Back platform and mountain heightfield in three bands of detail.
area='Overlook'
box(stone,0,-.45,-21.5,14,.9,9)
for i in range(9):
    box(copper,(i-4)*1.46,.01,-21.5,.044,.02,8.94)
for s in (-1,1):
    for j in range(4):
        lamp(6.32*s,-18-2.44*j)
    pillar(s*4.68,-23,5.55)
for k in range(3):
    rocks = [mat('Basalt%d%d'%(k,v),tuple(x*(.86+.093*v) for x in
            ((.075,.125,.166),(.18,.212,.293),(.38,.342,.425))[k])) for v in range(4)]
    snow = mat('Snow'+str(k),(.74,.67,.64))
    n = [244,192,136][k]
    def height(i,j):
        a,b=i*tau/n,j/8
        radius=56+42*k+j*3+7*sin(11*a+k)
        ridge=.26+.36*abs(sin(4*a+5*k))+.29*cos(9*a+2*k)+.1*sin(17*a)
        y=-16+(22+21*k)*ridge*(1-abs(b-.5)*1.84)+random.uniform(-1.4,1.4)
        if j in (0,8):
            y=-85
        return (radius*cos(a),y,radius*sin(a))
    grid=[[height(i,j) for i in range(n)] for j in range(9)]
    for j in range(8):
        for i in range(n):
            quad=[grid[j][i],grid[j][(i+1)%n],grid[j+1][(i+1)%n],grid[j+1][i]]
            for a,b,c in ((0,1,2),(0,2,3)):
                m=snow if sum(quad[l][1] for l in (a,b,c))>3*(8+10*k) else random.choice(rocks)
                mesh(m,[quad[a],quad[b],quad[c]],[(0,1,2)])
# Directional sun disk and sky, far behind the ridge.
sun=mat("Daystar",(1,.61,.236),.4,0,4)
globe(sun,-56,30,-151,10)
# A basalt basin closes the void below the three ridge skirts.
box(ink,0,-12,0,320,1,320)
for (zone,m), (verts,faces) in parts.items():
    data=bpy.data.meshes.new(zone+'_'+m)
    data.from_pydata(verts,[],faces)
    data.materials.append(mats[m])
    data.update()
    uv=data.uv_layers.new()
    for poly in data.polygons:
        axes=sorted(range(3),key=lambda j: abs(poly.normal[j]))[:2]
        for lid in poly.loop_indices:
            p=data.vertices[data.loops[lid].vertex_index].co
            uv.data[lid].uv=(p[axes[0]]*.42,p[axes[1]]*.42)
    obj=link(bpy.data.objects.new(data.name,data))
    if m in (ivory,stone,slate,copper,aqua) and zone!='Lens':
        bev=obj.modifiers.new('Soft edges','BEVEL')
        bev.segments=2
        bev.width=.026
        bev.limit_method='ANGLE'

def light(name,at,color,watts,reach):
    data=bpy.data.lights.new(name,'POINT')
    data.energy=watts
    data.color=color
    data.use_custom_distance=True
    data.cutoff_distance=reach
    emission=next(node for node in data.node_tree.nodes if node.type=='EMISSION')
    emission.inputs['Color'].default_value=(*color,1)
    link(bpy.data.objects.new(name,data)).location=pos(*at)

for s in (-1,1):
    for j in range(3):
        light('Aisle',(s*4.31,2,-2.16-5.67*j),(1,.305,.076),125,5.4)
    light('Entrance',(s*2.03,2,1.18),(1,.53,.26),91,4)
    light('Vault',(s*2.36,4.45,-10),(.1,.56,1),234,6)
spawn=link(bpy.data.objects.new('South',None))
spawn.location=pos(0,0,17)
spawn.rotation_euler[2]=pi
spawn['spawn']='player'
for name,eye,target in [
    ('01_Ridge',(2.75,2.45,-17.5),(-3,3.8,-35)),('02_Portico',(1.75,2.12,15),(0,4.02,0)),
    ('03_Armillary',(-1.22,1.76,-.8),(0,2.98,-10)),('04_Basalt',(3.4,.51,-5.7),(-1,.82,-10)),
    ('05_Keeper',(-1.1,1.19,14.4),(0,1.06,17))]:
    data=bpy.data.cameras.new(name)
    data.lens=25
    data.clip_end=245
    camera=link(bpy.data.objects.new(name,data))
    camera.location=pos(*eye)
    camera.rotation_euler=(Vector(pos(*target))-camera.location).to_track_quat('-Z','Y').to_euler()
bpy.ops.export_scene.gltf(filepath=out, export_format='GLB', export_yup=True, export_apply=True,
    export_cameras=True, export_lights=True, export_extras=True, export_animations=False,
    export_import_convert_lighting_mode='COMPAT', export_gpu_instances=False)
print('Meridian meshes',len(parts),'triangles before bevels',sum(len(f)-2 for _,faces in parts.values() for f in faces))
