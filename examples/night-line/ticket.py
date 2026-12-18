# SPDX-License-Identifier: MIT
"""Blender 5.1. 184 by 92 mm ticket, rounded wood board and a brass spring clamp."""
import bpy
import math
import sys
import numpy as np
from pathlib import Path
from mathutils import Vector, Quaternion

args = sys.argv[sys.argv.index('--')+1:]
if len(args) != 1 and not (len(args) == 2 and args[1] == '--stress'):
    raise ValueError('Pass a fresh folder next to face.png and optionally --stress')
stress = len(args) == 2
dest = Path(args[0]).resolve()
if not (dest.parent / 'face.png').is_file():
    raise ValueError('Generate face.png with ticket-ink.mjs first')
dest.mkdir()
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.render.fps = 60
sc.frame_start, sc.frame_end = 0,120
def finish(name, rgb, rough, metallic=0):
    m=bpy.data.materials.new(name)
    m.use_nodes=True
    bs=m.node_tree.nodes.get('Principled BSDF').inputs
    bs['Base Color'].default_value=(*rgb,1)
    bs['Roughness'].default_value=rough
    bs['Metallic'].default_value=metallic
    return m

paper=finish('Security stock',(.8,.71,.51),.71)
walnut=finish('Walnut',(.143,.049,.022) if stress else (.102,.039,.017),.34)
metal=finish('Brass',(.88,.52,.197),.29,.91)
black=finish('Blued spring',(.043,.047,.05),.41,.84)
def stock(mat, timber):
    y, x = np.indices((256, 512))
    u, v = x / 512, y / 256
    noise = np.random.default_rng(907).standard_normal(x.shape)
    wave = v + .011 * np.sin(math.tau*u) + .0025 * np.sin(math.tau*(3*u + v))
    fleck = np.sin(math.tau*83*wave) * np.sin(math.tau*7*wave) + .25*noise
    # Curved growth rings and narrow pores. Local distortion around a knot.
    dx,dy=(u-.721)*1.95,v-.351
    r2=dx*dx+dy*dy
    knot=np.exp(-r2*52)
    phase=wave+.018*np.cos(math.tau*(u*.71+v*1.1))+.068*knot*np.arctan(7*dy)
    rings=phase*16+.54*np.sin(phase*30+u*1.2)+.32*np.sin(phase*106+u*3)+.14*np.sin(phase*264-u*6)
    late=(.5+.5*np.cos(math.tau*rings))**4
    pores=np.maximum(0,(np.sin(phase*549+4*u)*.55+.45*noise-.54))
    field = (.58*np.cos(phase*45+u*.85)+.32*fleck-.71*late-.81*pores-.68*knot) if timber else .35*fleck + .4*noise
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    bs = nodes.get('Principled BSDF').inputs
    def map_node(tag, rgb, linear):
        img = bpy.data.images.new(mat.name + tag, 512, 256, alpha=False)
        rgba = np.ones((256, 512, 4), dtype=np.float32)
        if linear:
            img.colorspace_settings.name = 'Non-Color'
        else:
            rgb = np.where(rgb <= .0031308, 12.92*rgb, 1.055*rgb**(1/2.4)-.055)
        rgba[:, :, :3] = np.clip(rgb, 0, 1)
        img.pixels.foreach_set(rgba.flatten())
        img.file_format = 'PNG'
        img.pack()
        node = nodes.new('ShaderNodeTexImage')
        node.image = img
        return node
    color = np.array(bs['Base Color'].default_value[:3])
    if stress:
        field = (np.sin(math.tau*(23*wave + .1*fleck)) + .65*fleck) if timber else field
    base = map_node(' colour', color*np.maximum(.3, 1+field[:, :, None]*((.24 if stress else .38) if timber else .10)), False)
    links.new(base.outputs[0], bs['Base Color'])
    rough = bs['Roughness'].default_value + field*(.044 if timber else .07)
    packed = np.stack((np.ones_like(rough), rough, np.full_like(rough, bs['Metallic'].default_value)), axis=2)
    response = map_node(' surface', packed, True)
    channels = nodes.new('ShaderNodeSeparateColor')
    links.new(response.outputs[0], channels.inputs[0])
    links.new(channels.outputs[1], bs['Roughness'])
    links.new(channels.outputs[2], bs['Metallic'])


stock(walnut,True)
stock(metal,False)
im=bpy.data.images.load(str(dest.parent/'face.png'))
im.pack()
pnode=paper.node_tree.nodes.new('ShaderNodeTexImage')
pnode.image=im
paper.node_tree.links.new(pnode.outputs[0],paper.node_tree.nodes.get('Principled BSDF').inputs['Base Color'])
def piece(name,mat,at,size,b,rot=0,cylinder=False):
    if cylinder:
        bpy.ops.mesh.primitive_cylinder_add(vertices=32,radius=1,depth=1,location=at)
    else:
        bpy.ops.mesh.primitive_cube_add(size=1,location=at)
    o=bpy.context.object
    o.name=name
    o.dimensions=size
    bpy.ops.object.transform_apply(location=False,rotation=False,scale=True)
    o.rotation_euler.x=rot
    if b:
        m=o.modifiers.new('Rolled rim','BEVEL')
        m.segments=4
        m.width=b
        bpy.ops.object.modifier_apply(modifier=m.name)
        for f in o.data.polygons:f.use_smooth=True
        m=o.modifiers.new('Normals','WEIGHTED_NORMAL')
        m.keep_sharp=True
        bpy.ops.object.modifier_apply(modifier=m.name)
    if cylinder:
        m=o.modifiers.new('Cap triangles','TRIANGULATE')
        m.keep_custom_normals=True
        bpy.ops.object.modifier_apply(modifier=m.name)
    o.data.materials.append(mat)
    return o

piece('Ledger base',walnut,(0,0,.006),(.218,.111,.012),.0025)
piece('Clamp heel',metal,(-.101,0,.013),(.012,.065,.002),.00065)
for sign in [-1,1]:
    piece('Socket',metal,(-.1,sign*.028,.0165),(.008,.003,.006),.001)
    piece('Slotted bolt',metal,(-.105,sign*.021,.0145),(.003,.003,.001),.00025,0,True)
    piece('Slot',black,(-.105,sign*.021,.015),(.0024,.00032,.00008),.00003)
piece('Hinge pin',black,(-.1,0,.018),(.002,.002,.064),.00018,math.pi/2,True)
piece('Sleeve',metal,(-.1,0,.018),(.005,.005,.051),.0004,math.pi/2,True)
for i in [-1,1]:
    for j in range(5):
        bpy.ops.mesh.primitive_torus_add(major_segments=24,minor_segments=8,major_radius=.00283,minor_radius=.00032,
             location=(-.1,i*(.018+j*.00067),.018),rotation=(math.pi/2,0,0))
        bpy.context.object.data.materials.append(black)
lever=piece('Press',metal,(-.092,0,.0165),(.0188,.031,.001),.00035)
lever.rotation_euler.y=.219
piece('Pressure bar',black,(-.0832,0,.01342),(.002,.002,.032),.00022,math.pi/2,True)

nx,ny=96,36
h=.01242
V=[]
for side in (0,1):
    for i in range(nx+1):
        a=i/nx
        x=(a-.5)*.184
        inset=max(0,abs(x)-.088)
        edge=.046-(.004-math.sqrt(max(0,.004**2-inset**2)))
        edge-=.002*max(0,1-abs(i-74)*.67)
        for j in range(ny+1):
            V.append((x,edge*(2*j/ny-1),h-side*.00042))
n=(nx+1)*(ny+1)
def idx(i,j):return i*(ny+1)+j
F=[]
for i in range(nx):
    for j in range(ny):
        quad=(idx(i,j),idx(i+1,j),idx(i+1,j+1),idx(i,j+1))
        F+=[quad,tuple(n+k for k in reversed(quad))]
perim=[idx(i,0) for i in range(nx)]+[idx(nx,j) for j in range(ny)]+[idx(i,ny) for i in range(nx,0,-1)]+[idx(0,j) for j in range(ny,0,-1)]
for a,b in zip(perim,perim[1:]+perim[:1]):F.append((a,a+n,b+n,b))
mesh=bpy.data.meshes.new('Ticket stock')
mesh.from_pydata(V,[],F)
mesh.update()
uv=mesh.uv_layers.new(name='Printing')
for f in mesh.polygons:
    f.use_smooth=f.index<2*nx*ny
    for k in f.loop_indices:
        vi=mesh.loops[k].vertex_index
        x,y,z=V[vi]
        u=x/.184+.5
        v=y/.184+.75
        if vi>=n:u,v=1-u,v-.5
        if not f.use_smooth:u,v=.01,.75
        uv.data[k].uv=(u,v)
obj=bpy.data.objects.new('Ticket',mesh)
sc.collection.objects.link(obj)
mesh.materials.append(paper)
obj.shape_key_add(name='Basis')
bend=obj.shape_key_add(name='Corner memory')
for pt in bend.data:
    x,y,z=pt.co
    pt.co.z+=(.0041 if stress else .00072)*max(0,(x-.014)/.078)**2*((y+.046)/.092)**2
bpy.ops.object.armature_add(enter_editmode=True)
arm=bpy.context.object
arm.name='Fold'
edit=arm.data.edit_bones
edit.remove(edit[0])
bones=[]
# Retain the sparse five-joint stress control to check surface reconstruction.
if stress:
    for i,x in enumerate((-.092,-.057,-.005,.035,.069)):
        b=edit.new('Bend'+str(i))
        b.head=(x,0,h)
        b.tail=(x+.02,0,h)
        if i:b.parent=bones[-1]
        bones.append(b)
    bpy.ops.object.mode_set(mode='OBJECT')
    mod=obj.modifiers.new('Bend','ARMATURE')
    mod.object=arm
    for i in range(5):obj.vertex_groups.new(name='Bend'+str(i))
    for k,(x,y,z) in enumerate(V):
        w=[1.,0.,0.,0.,0.]
        for i,c in enumerate((-.041,-.005,.035,.069),1):
            t=min(1.,max(0.,(x-c+.016)/.032))
            w[i-1]-=t
            w[i]+=t
        for i,q in enumerate(w):
            if q>.0000001:obj.vertex_groups[i].add([k],q,'REPLACE')
    for i,b in enumerate(arm.pose.bones):
        b.rotation_mode='QUATERNION'
        axis=b.bone.matrix_local.to_3x3().inverted() @ Vector((0,-1,0))
        for f,amount in [(0,0),(12,0),(35+i*2,1),(57+i, .52),(71+i,.77),(102+i,0),(120,0)]:
            b.rotation_quaternion=Quaternion(axis,math.radians([0,5,12,16,8][i]*amount))
            b.keyframe_insert(data_path='rotation_quaternion', frame=f)
else:
    # A circular bend with a flat clamped length. Four compact cubic weights
    # per point, including support knots past both ends of the paper.
    step=.184/24
    stations=[-.092+i*step for i in range(-1,26)]
    for i,x in enumerate(stations):
        b=edit.new('Bend'+str(i))
        b.head=(x,0,h)
        b.tail=(x+.005,0,h)
        bones.append(b)
    bpy.ops.object.mode_set(mode='OBJECT')
    mod=obj.modifiers.new('Bend','ARMATURE')
    mod.object=arm
    for i in range(len(stations)):obj.vertex_groups.new(name='Bend'+str(i))
    for k,(x,y,z) in enumerate(V):
        t=(x+.092)/step
        j=math.floor(t)
        f=t-j
        ws=((1-f)**3,4-6*f*f+3*f**3,1+3*f+3*f*f-3*f**3,f**3)
        for i,w in enumerate(ws):
            if w>1.e-7:obj.vertex_groups[j+i].add([k],w/6,'REPLACE')
    start=-.046
    for i,b in enumerate(arm.pose.bones):
        b.rotation_mode='QUATERNION'
        local=b.bone.matrix_local.to_3x3().inverted()
        axis=local @ Vector((0,-1,0))
        x=stations[i]
        s=max(0.,x-start)
        keys=[(0,0),(12,0),(41,1),(60,.52),(74,.77),(105,0),(120,0)]
        for f in range(121):
            (a,p),(e,q)=next((a,b) for a,b in zip(keys,keys[1:]) if a[0]<=f<=b[0])
            u=(f-a)/(e-a)
            amount=p+(q-p)*u*u*(3-2*u)
            kappa=5.7*amount
            angle=s*kappa
            lift=step*step*kappa*(.17 if abs(x-start)<.00001 else 1/6) if x>start-.00001 else 0
            dx=math.sin(angle)/kappa-s if kappa else 0
            dz=(1-math.cos(angle))/kappa if kappa else 0
            b.location=local @ Vector((dx-lift*math.sin(angle),0,dz+lift*math.cos(angle)))
            b.rotation_quaternion=Quaternion(axis,angle)
            b.keyframe_insert(data_path='rotation_quaternion', frame=f)
            b.keyframe_insert(data_path='location', frame=f)
for f,amount in [(0,0),(20,0),(38,.89),(61,.31),(76,1),(102,0),(120,0)]:
    bend.value=amount
    bend.keyframe_insert(data_path='value',frame=f)
sc.frame_set(0)
for o in sc.objects:
    if o.type=='MESH':
        assert min((o.matrix_world@v.co).z for v in o.data.vertices)>=-1.e-6, o.name
bpy.ops.wm.save_as_mainfile(filepath=str(dest/'ticket.blend'))
# Interior observations only. Do not mix the stock faces with the sharp cut edge.
slots=[idx(i,j) for i in range(1,nx) for j in range(1,ny)]
with (dest/'eval.txt').open('w',newline='\n') as stream:
    print(len(slots),121,file=stream)
    for f in range(121):
        sc.frame_set(f)
        deps=bpy.context.evaluated_depsgraph_get()
        inst=obj.evaluated_get(deps)
        v=inst.data.vertices
        assert min(pt.co.z for pt in v)>.011997,f'Paper penetrates ledger {f} {min(pt.co.z for pt in v)}'
        for k in slots:
            a,b,c=v[k].co
            d,e,g=v[k].normal
            stream.write('%.10g %.10g %.10g %.10g %.10g %.10g\n'%(a,c,-b,d,g,-e))
sc.frame_set(0)
bpy.ops.export_scene.gltf(filepath=str(dest/'ticket.glb'), export_format='GLB', export_apply=False,
    export_tangents=True, export_yup=True, export_animations=True, export_animation_mode='SCENE',export_anim_scene_split_object=False,
    export_force_sampling=True, export_frame_range=True, export_frame_step=1,export_morph=True,export_morph_normal=True)
