# SPDX-License-Identifier: MIT
"""Author Relay's two editable telegraph keys in Blender. Dimensions below in millimetres."""
import math
import sys
from pathlib import Path
import bpy
import numpy as np

dst = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
dst.mkdir(parents=True, exist_ok=True)
pi = math.pi


def finish(name, rgb, rough, metal=0, grain=False):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nodes, links = m.node_tree.nodes, m.node_tree.links
    bs = nodes.get('Principled BSDF').inputs
    bs['Base Color'].default_value = (*rgb, 1)
    bs['Roughness'].default_value = rough
    bs['Metallic'].default_value = metal
    if not grain:
        return m
    # Grain in UV space. The surface map varies roughness independently of exposure.
    y, x = np.indices((512, 1024)) / 512
    noise = np.random.default_rng(815).standard_normal(x.shape)
    radial = y + .021*np.cos(5*x + 7*y) + .002*np.sin(54*x) + .013*np.sin(11*x - 3*y)
    veins = np.sin(278*radial) + .35*np.cos(787*radial + noise) + .36*noise
    field = veins if grain == 'timber' else .43*noise + .13*np.sin(944*y)
    for surface in (False, True):
        pixels = np.ones((*x.shape, 4), dtype=np.float32)
        pic = bpy.data.images.new(name + (' finish' if surface else ' colour'), 1024, 512, alpha=False)
        if surface:
            pic.colorspace_settings.name = 'Non-Color'
            pixels[:,:,1] = rough + field*.066
            pixels[:,:,2] = metal
        else:
            c = np.maximum(0, np.array(rgb)*(1 + .26*field[:,:,None]))
            pixels[:,:,:3] = np.where(c < .0031308, c*12.92, 1.055*c**(1/2.4)-.055)
        pic.pixels.foreach_set(np.clip(pixels, 0, 1).flatten())
        pic.file_format = 'PNG'
        pic.pack()
        tex = nodes.new('ShaderNodeTexImage')
        tex.image = pic
        if surface:
            split = nodes.new('ShaderNodeSeparateColor')
            links.new(tex.outputs[0], split.inputs[0])
            links.new(split.outputs[1], bs['Roughness'])
            links.new(split.outputs[2], bs['Metallic'])
        else:
            links.new(tex.outputs[0], bs['Base Color'])
    return m


def metres(v):
    return tuple(i*.001 for i in v)


def part(o, mat, edge, moving=False):
    o.name = mat.name
    o.data.materials.append(mat)
    if moving:
        o.parent = lever
        o.location.z -= .069
    if edge:
        bevel = o.modifiers.new('Machined return', 'BEVEL')
        bevel.width, bevel.segments, bevel.harden_normals = edge*.001, 3, True
        for p in o.data.polygons:
            p.use_smooth = True
        o.modifiers.new('Face normals', 'WEIGHTED_NORMAL')
    return o


def block(mat, pos, size, edge=.6, moving=False):
    bpy.ops.mesh.primitive_cube_add(size=1, location=metres(pos))
    o = bpy.context.object
    o.dimensions = metres(size)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    data = o.data
    for face in data.polygons:
        for i in face.loop_indices:
            x,y,z = data.vertices[data.loops[i].vertex_index].co
            u,v = (y if abs(face.normal.x) > .5 else x), (y if abs(face.normal.z) > .5 else z)
            data.uv_layers.active.data[i].uv = (.5+u/.33,.5+v/.18)
    return part(o, mat, edge, moving)


def turn(mat, pos, r, h, edge=.25, moving=False, axis='z'):
    rot = {'z': (0,0,0), 'y': (pi/2,0,0), 'x': (0,pi/2,0)}[axis]
    bpy.ops.mesh.primitive_cylinder_add(vertices=64 if r >= 12 else 32 if r >= 4 else 20,
        radius=r*.001, depth=h*.001, location=metres(pos), rotation=rot)
    return part(bpy.context.object, mat, edge, moving)


def typeface(text, pos, width, material, front=False):
    bpy.ops.object.text_add(location=metres(pos), rotation=(pi/2 if front else 0,0,0))
    o = bpy.context.object
    c = o.data
    c.body, c.align_x, c.align_y = text, 'CENTER', 'CENTER'
    c.space_character, c.extrude, c.bevel_depth, c.bevel_resolution = 1.22, .006, .002, 1
    c.resolution_u = 7
    bpy.context.view_layer.update()
    o.scale = (width*.001/o.dimensions.x,) * 3
    part(o, material, 0)


def screw(x,y,z):
    turn(gilt, (x,y,z), 3.9, 1.5)
    block(black, (x,y,z+.755), (5.7,.76,.045), .012).rotation_euler.z = .077*x + y


def lead(points, mat, radius):
    wire = bpy.data.curves.new('Lead', 'CURVE')
    wire.dimensions, wire.bevel_depth, wire.bevel_resolution = '3D', radius*.001, 3
    path = wire.splines.new('BEZIER')
    path.bezier_points.add(len(points)-1)
    for p,co in zip(path.bezier_points, points):
        p.co = metres(co)
        p.handle_left_type = p.handle_right_type = 'AUTO'
    wire.resolution_u = 12
    obj = bpy.data.objects.new('Lead', wire)
    scene.collection.objects.link(obj)
    part(obj, mat, 0)


def model(spare):
    # Felt, layered plinth, rubber feet, binding posts and the engraved maker's plate.
    block(slate, (0,0,-13), (1120,830,26), 11)
    for x in (-117,117):
        for y in (-51,51):
            turn(black, (x,y,3), 9,6,1)
    block(black, (0,0,8), (284,148,4), 1.8)
    block(wood, (0,0,20), (288,152,21), 5)
    block(brass, (0,0,29), (285,149,1.7), .7)
    block(wood, (0,0,32), (279,143,6), 2)
    block(enamel, (0,0,36), (261,128,3), 1.35)
    for x in (-119,119):
        for y in (-53,53):
            screw(x,y,37.9)
    block(gilt, (0,-76,20), (109,1.2,15), .42)
    block(black, (0,-76.65,20), (107,.32,13), .13)
    typeface('R E L A Y   /   0 2' if spare else 'R E L A Y   /   0 1', (0,-76.9,20), 71, ivory, True)
    for x in (-48,48):
        turn(gilt,(x,-77,20),2.3,.7,.15,axis='y')
    # Split yoke and transverse journal. Pivot at Z=69.
    block(brass,(0,0,40),(42,71,5),1)
    for side in (-1,1):
        y = 19*side
        block(brass,(0,y,56),(23,11,30),1.6)
        turn(brass,(0,y,69),11.5,11,.8,axis='y')
        for radius, depth, offset, mat in [(9,2,25,gilt),(6,4,28,black),(4,2,31,gilt)]:
            turn(mat,(0,offset*side,69),radius,depth,.36,axis='y')
        block(black,(0,32.01*side,69),(5,.1,1),.04).rotation_euler.y = -.36
        screw(0,30*side,42.9)
    turn(black, (0,0,69), 7,28,.4,axis='y')
    # Split contacts. Pressing the lever drops the silver tip by 78*sin(3 degrees).
    for z,r,h,mat in [(39,14,3,brass),(43,10,5,black),(48,7.8,5,gilt),(52.2,4.2,3.4,silver)]:
        turn(mat,(-78,0,z),r,h,.35)
    # Two authorable sockets let the application read clearance after an edit.
    for name,parent,offset in [('Moving tip',lever,(-78,0,-11)),('Fixed tip',None,(-78,0,53.9))]:
        socket = bpy.data.objects.new(name, None)
        scene.collection.objects.link(socket)
        socket.parent = parent
        socket.empty_display_size = .002
        socket.location = metres(offset)
    block(brass,(-22,0,69),(169,17,12),1.3,True)
    block(gilt,(-20,-8.51,69),(158,.13,2),.05,True)
    turn(silver,(-78,0,61),4.3,6,.45,True)
    turn(black,(-100,0,78),9,7,.6,True)
    for z,r,h,mat,edge in [(83,23,4,gilt,1),(87,25,6,black,2),(92,21,6,ivory if spare else black,2.7),
                            (95,15,.5,brass,.2),(95.4,14,.5,ivory if spare else black,.2)]:
        turn(mat,(-100,0,z),r,h,edge,True)
    # Adjustable rear stop and terminal pair with insulating washers and knurled caps.
    for z,r,h,mat in [(40,12,5,brass),(50,6,17,black),(59,8,2,gilt),(61.5,5,3,silver)]:
        turn(mat,(50,0,z),r,h)
    turn(brass,(50,0,83),4,20,.42,True)
    turn(gilt,(50,0,92),10,5,.65,True)
    for i in range(32):
        a = i*pi/16
        turn(brass,(50+9.91*math.cos(a),9.91*math.sin(a),92),.48,4,.1,True)
    for side in (-1,1):
        mat = red if side == 1 else black
        x,y = 100,33*side
        for z,r,h,m in [(40,15,5,brass),(45,12,6,mat),(56,7,18,brass),(58,12,3,gilt),
                         (65,13,10,mat),(71,9,2,brass)]:
            turn(m,(x,y,z),r,h,.6)
        screw(x,y,72.1)
        typeface('+' if side == 1 else '-', (x-22,y,37.65), 7, ivory)
        lead([(x,y,54),(127,y,54),(146,y+3,44),(167,81*side,8),(202,145*side,3),
              (310,185*side,3),(495,105*side,3)], mat, 3.15)
    for side in (-1,1):
        block(gilt,(-55,52*side,37.6),(93,.75,.19),.08)
        for i in range(21):
            block(gilt,(-100+i*4.5,47*side,37.6),(.6,6 if i%5==0 else 3,.19),.06)
    typeface('L I N E   2' if spare else 'L I N E   1', (54,-47,37.63), 36, ivory)
    # Two distinct pulse groups with a held contact in the second clip.
    lever.rotation_mode = 'QUATERNION'
    data = lever.animation_data_create()
    for name,pulses in [('Call', [(8,19),(31,42),(54,65),(77,113)]),
                        ('Reply', [(10,50),(66,105),(121,150)])]:
        action = bpy.data.actions.new(name)
        data.action = action
        keys = [(0,0),(180,0)]
        for down,up in pulses:
            keys += [(down-4,0),(down,-3),(up,-3),(up+4,0)]
        for frame,angle in sorted(keys):
            a = math.radians(angle)/2
            lever.rotation_quaternion = (math.cos(a),0,math.sin(a),0)
            lever.keyframe_insert(data_path='rotation_quaternion', frame=frame)
        track = data.nla_tracks.new()
        track.name = name
        track.strips.new(name,0,action)
        data.action = None
        track.mute = name != 'Call'
    scene.frame_set(0)


def export(name):
    bpy.ops.wm.save_as_mainfile(filepath=str(dst/(name+'.blend')))
    # Keep the lever pivot independent. Merge fixed components only within a material.
    groups = {}
    for obj in list(scene.objects):
        if obj.type not in ('MESH','FONT','CURVE'):
            continue
        bpy.ops.object.select_all(action='DESELECT')
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        if obj.type != 'MESH':
            bpy.ops.object.convert(target='MESH')
            # Bake font scale before joining lettering with full-size pieces.
            bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
        tri = obj.modifiers.new('Fixed topology', 'TRIANGULATE')
        tri.keep_custom_normals = True
        bpy.ops.object.convert(target='MESH')
        groups.setdefault((obj.parent,obj.active_material), []).append(obj)
    for group in groups.values():
        if len(group) > 1:
            bpy.ops.object.select_all(action='DESELECT')
            for obj in group:
                obj.select_set(True)
            bpy.context.view_layer.objects.active = group[0]
            bpy.ops.object.join()
    bpy.ops.export_scene.gltf(filepath=str(dst/(name+'.glb')), export_format='GLB', export_apply=True,
        export_tangents=True, export_animations=True, export_animation_mode='NLA_TRACKS',
        export_force_sampling=True, export_frame_range=True, export_frame_step=1)


for name in ('relay', 'spare'):
    if any((dst/(name+suffix)).exists() for suffix in ('.glb','.blend','.rig')):
        raise RuntimeError('Choose a fresh output directory to protect your edits')
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.fps = 60
    scene.frame_start, scene.frame_end = 0, 180
    lever = bpy.data.objects.new('Armature bar',None)
    scene.collection.objects.link(lever)
    lever.location.z = .069
    wood = finish('Oiled walnut', (.185,.054,.021), .36, 0, 'timber')
    brass = finish('Brushed bronze', (.76,.39,.116), .32, .78, True)
    gilt = finish('Machined rim', (.91,.57,.21), .235, .82)
    silver = finish('Silver contacts', (.74,.76,.73), .22, .91)
    enamel = finish('Fired enamel', (.20,.026,.014) if name=='spare' else (.012,.091,.081), .27,.23)
    red = finish('Woven red lead', (.31,.017,.007), .54)
    black = finish('Bakelite', (.012,.011,.014), .255)
    ivory = finish('Bone', (.87,.76,.51), .39)
    slate = finish('Charcoal felt', (.037,.047,.056), .83, 0, True)
    model(name=='spare')
    export(name)
