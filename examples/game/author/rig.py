# SPDX-License-Identifier: MIT
"""Build a playable Blender armature for the clerk that clerk.py models.
See the player guide for the offline generation and inspection commands.
Coordinates in all input and output files are metres, +Y up, +Z forward.
"""
import argparse
import json
import math
from pathlib import Path
import sys

import bpy
from mathutils import Matrix, Vector, Quaternion

v = Vector
tau = math.tau
up, forward, right = v((0, 1, 0)), v((0, 0, 1)), v((-1, 0, 0))
to_z = Matrix.Rotation(math.pi / 2, 4, 'X')
bones = {
    # Name, parent, pivot, tail.
    'Pelvis': (None, (0, .808, 0), (0, .843, 0)),
    'Chest': ('Pelvis', (0, .843, 0), (0, 1.32, 0)),
    'Head': ('Chest', (0, 1.32, 0), (0, 1.58, 0)),
}
for side, sign in [('L', 1), ('R', -1)]:
    x, hip = sign * .205, sign * .088
    bones.update({
        'Arm.' + side: ('Chest', (x, 1.18, 0), (x, .96, 0)),
        'Forearm.' + side: ('Arm.' + side, (x, .96, 0), (x, .8, 0)),
        'Glove.' + side: ('Forearm.' + side, (x, .8, 0), (x, .68, 0)),
        'Thigh.' + side: ('Pelvis', (hip, .808, 0), (hip, .472, 0)),
        'Shin.' + side: ('Thigh.' + side, (hip, .472, 0), (hip, .08, 0)),
        'Boot.' + side: ('Shin.' + side, (hip, .08, 0), (hip, .08, .125)),
    })


# clerk.py has more joints than the clips. The game derives those from the bones above.
between = {'Deltoid': ('Chest', 'Arm'), 'Shoulder': ('Arm',), 'Elbow': ('Arm', 'Forearm'), 'Knee': ('Thigh', 'Shin')}


def owners(joint):
    """The bones that move a joint of the model."""
    if joint in bones:
        return [joint]
    name, side = joint.split('.')
    return [bone if bone in bones else f'{bone}.{side}' for bone in between.get(name, ('Glove',))]


def bind(models):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.fps = 30
    data = bpy.data.armatures.new('Station master')
    rig = bpy.data.objects.new('Clerk', data)
    scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    for name, (parent, start, end) in bones.items():
        bone = data.edit_bones.new(name)
        bone.head, bone.tail = to_z @ v(start), to_z @ v(end)
        if parent:
            bone.parent = data.edit_bones[parent]
    bpy.ops.object.mode_set(mode='OBJECT')
    data.display_type = 'STICK'
    for source in ('clerk.glb', 'props.glb'):
        path = models / source
        if not path.exists():
            sys.exit(f'{path} is missing. Build it with node examples/game/author/build.mjs --out {models} --keep')
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=str(path.resolve()))
        for obj in set(bpy.data.objects) - before:
            joint = obj.name.split('.')[0].removeprefix('Clerk ')
            if obj.type != 'MESH' or source == 'props.glb' and not obj.name.startswith('Clerk '):
                continue
            mesh = obj.data
            weights = {}
            for point in mesh.vertices:
                named = [(obj.vertex_groups[g.group].name, g.weight) for g in point.groups]
                for name, weight in named or [('Chest' if joint in ('Chest', 'Winder') else 'Head', 1.)]:
                    shared = owners(name)
                    for bone in shared:
                        slot = weights.setdefault(bone, {})
                        slot[point.index] = slot.get(point.index, 0) + weight / len(shared)
            body = bpy.data.objects.new('Uniform' if source == 'clerk.glb' else 'Clerk ' + joint, mesh)
            mesh.transform(obj.matrix_world)
            scene.collection.objects.link(body)
            for bone, points in weights.items():
                group = body.vertex_groups.new(name=bone)
                for index, weight in points.items():
                    group.add([index], weight, 'REPLACE')
            body.modifiers.new(name='Clockwork joints', type='ARMATURE').object = rig
            body.parent = rig
            if mesh.shape_keys:
                body.shape_key_clear()
        for obj in set(bpy.data.objects) - before:
            if obj.parent is not rig:
                bpy.data.objects.remove(obj)
    return rig


def clamp(a, lo, hi):
    return min(max(a, lo), hi)


def blend(a, b, t):
    x = clamp((t - a) / (b - a), 0, 1)
    return x * x * (3 - 2 * x)


def solve(a, b, target, pole):
    """Two rigid hinges. The pole chooses the elbow or knee plane."""
    length = clamp(target.length, abs(a-b)+1e-5, a+b-1e-5)
    d = target.normalized()
    half = (length**2 + a*a - b*b) / (2*length)
    bend = (pole - d * d.dot(pole)).normalized()
    middle = d * half + bend * math.sqrt(max(0, a*a - half*half))
    return middle, d * length - middle


def turn(axis, radians):
    return Quaternion(axis, radians)


def direction(delta):
    return (-up).rotation_difference(delta.normalized())


def angle(frame, bone):
    line = frame[bone+'.L'] - frame[bone+'.R']
    return -math.atan2(line.z, line.x)


def sample(rows, t):
    a = min(int(t), len(rows)-2)
    return {key: value.lerp(rows[a+1][key], t-a) for key, value in rows[a].items()}


def loop_sample(rows, t, span):
    # Crossfade the neighbouring gait, preserving phase through contact.
    f = sample(rows, t)
    if span and t >= span[1]-6:
        other = sample(rows, t - (span[1]-span[0]))
        offset = v((0, 0, rows[span[1]]['Hips'].z - rows[span[0]]['Hips'].z))
        w = blend(span[1]-6, span[1], t)
        f = {name: value.lerp(other[name]+offset, w) for name, value in f.items()}
    return f


def pose(rows, action, frame, cycle):
    walking, greeting = action == 'walk', action == 'salute'
    f = loop_sample(rows, frame, cycle if walking else None)
    if not walking:
        # Match root samples and velocities at idle wrap. The salute is a one-shot.
        if not greeting and frame < 9:
            f = {k: rows[0][k].lerp(p, blend(0,9,frame)) for k,p in f.items()}
        if not greeting and frame > 105:
            f = {k: p.lerp(rows[0][k], blend(105,120,frame)) for k,p in f.items()}
    root = f['Hips']
    phase = (frame-cycle[0]) / (cycle[1]-cycle[0])
    shift = clamp(root.x, -.055, .055) * .63
    if walking:
        shift = .65 * shift + .014 * math.sin(tau*phase)
    height = .782 + clamp((root.y-1)*.52, -.012, .008)
    # Ease the pelvis down into double support before the reach limit
    # straightens either knee. This avoids two abrupt dips at heel strike.
    if walking:
        height = min(height, .731 + .054 * math.sin(tau*phase)**2)
    hip = v((shift, height, 0 if walking else clamp(root.z,-.022,.022)*.6))
    # Global orientations in the bind frame. A counter-rotation through the coat
    # keeps the head above the support foot during the stride.
    hip_turn = clamp(angle(f, 'Hip'), -.19, .19)
    trunk = f['Neck'] - root
    pitch = clamp(math.atan2(trunk.z,trunk.y), -.08, .15)
    roll = clamp(-math.atan2(trunk.x, trunk.y), -.12, .12)
    yaw = clamp(angle(f, 'Shoulder'), -.27, .27)
    rot = {'Pelvis': turn(up,hip_turn),
           'Chest': turn(up,yaw) @ turn(forward,roll*.8) @ turn(-right,pitch*.68),
           'Head': turn(up, yaw*.5) @ turn(-right, pitch*.3)}
    salute = blend(22,33,frame) * blend(68,55,frame) if greeting else 0
    rot['Head'] = turn(-right, .09*salute) @ rot['Head']
    chest = hip + rot['Pelvis'] @ v((0,.035,0))
    head = chest + rot['Chest'] @ v((0,.477,0))
    soles = []
    for side, sign in (('.L',1),('.R',-1)):
        shoulder = chest + rot['Chest'] @ v((sign*.205,.337,0))
        upper = f['Elbow'+side] - f['Shoulder'+side]
        lower = f['Wrist'+side] - f['Elbow'+side]
        to_hand = upper.normalized()*.22 + lower.normalized()*.16
        reach = sign == -1 and greeting
        notice = salute if reach else 0
        # The brass cuff must clear the flared tunic.
        to_hand.x = sign * clamp(sign * to_hand.x, .036, .21)
        if reach:
            desired = head + rot['Head'] @ v((-.181, .11, .129))
            to_hand = to_hand.lerp(desired - shoulder, notice)
        pole = v((sign*.61, -.2, -1)).lerp(upper.normalized(), .45)
        if reach:
            pole = pole.lerp(v((-1,-.38,.05)), blend(13,25,frame)*blend(79,62,frame))
        arm, fore = solve(.22,.16,to_hand,pole)
        rot['Arm'+side], rot['Forearm'+side] = direction(arm), direction(fore)
        rot['Glove'+side] = direction(fore.normalized().lerp(v((.62,.76,-.22)),notice))
        if walking:
            # One stride per cycle. The true take provides lift and toe angle.
            # Hold the stance foot at its world station until toe-off.
            p = (phase + (0 if sign > 0 else .5)) % 1
            arc = max(0, (p-.50)*2)
            step = 1.13 * (.25 - p + blend(0,1,arc))
            toe = f['Toe'+side] - f['Ankle'+side]
            swing = math.sin(math.pi*arc)**2
            lift = swing * clamp((f['Ankle'+side].y-.075)*.7+.033, .045, .12)
            tip = clamp(-math.atan2(toe.y,toe.z)-.4,-.23,.42)*swing
        else:
            step,lift,tip = sign*.024,0,0
        ankle = v((sign*.094,.08+lift,step))
        soles.append((side,sign,ankle,tip))
        h = rot['Pelvis'] @ v((sign*.088,0,0))
        dx = ankle - hip - h
        hip.y = min(hip.y, ankle.y - h.y + math.sqrt(.725**2 - dx.x**2 - dx.z**2))
    for side,sign,ankle,tip in soles:
        delta = ankle - hip - rot['Pelvis'] @ v((sign*.088,0,0))
        axis = f['Knee'+side] - f['Hip'+side]
        thigh,shin = solve(.336,.392,delta,v((clamp(axis.x*1.6,-.18,.18),0,1)))
        rot['Thigh'+side], rot['Shin'+side] = direction(thigh),direction(shin)
        rot['Boot'+side] = turn(-right, tip)
    return hip, {name: (rot[parent].inverted() @ rot[name] if parent else rot[name])
                 for name,(parent,_,_) in bones.items()}

def orient(name, q, reverse=False):
    # Local neutral coordinate frame of a bone in the Z-up Blender scene.
    base = bpy.data.armatures['Station master'].bones[name].matrix_local.to_quaternion()
    q0 = base.inverted() @ to_z.to_quaternion()
    if reverse:
        q0 = q0.inverted()
    return q0 @ q @ q0.inverted()


def animate(rig, label, keys, duration):
    rig.animation_data_create()
    action = bpy.data.actions.new(name=label.title())
    action.use_fake_user = True
    rig.animation_data.action = action
    prev = {}
    root = rig.pose.bones['Pelvis']
    origin = v(bones['Pelvis'][1])
    for step, (pos, angles) in enumerate(keys):
        frame = 1 + step*duration/(len(keys)-1)
        root.location = root.bone.matrix_local.to_quaternion().inverted() @ (to_z @ (pos-origin))
        root.keyframe_insert(data_path='location', frame=frame)
        for name, angle in angles.items():
            joint = rig.pose.bones[name]
            q = orient(name, angle)
            if name in prev and q.dot(prev[name]) < 0:
                q = -q
            joint.rotation_quaternion = prev[name] = q
            joint.keyframe_insert(data_path='rotation_quaternion', frame=frame)
    return action


def export(rig, duration, count):
    # Re-read evaluated transforms so edits to the Blender actions can be baked again.
    scene = bpy.context.scene
    result = []
    for i in range(count):
        frame = 1 + duration*i/(count-1)
        scene.frame_set(int(frame), subframe=frame-int(frame))
        posed = rig.evaluated_get(bpy.context.evaluated_depsgraph_get()).pose.bones
        pos = to_z.inverted() @ posed['Pelvis'].head
        key = [round(a*10000) for a in pos]
        for name in bones:
            q = orient(name, posed[name].rotation_quaternion.normalized(), True)
            key.extend(round(a*32767) for a in q)
        assert len(key) == 63 and all(-32767 <= a <= 32767 for a in key)
        result.append(key)
    return result


def write_header(path, clips):
    lines = [
        '// SPDX-License-Identifier: MIT',
        '// Blender bake from author/rig.py. See README for inputs, units and editing.',
        '#pragma once', '#include "props.hpp"', '#include <array>', '#include <cstdint>',
        'namespace shift::props::clerk {',
        'using Key = std::array<std::int16_t, 3 + 4 * count>;',
        'inline constexpr std::array<int, count> parents{' +
        ', '.join(str(list(bones).index(p)) if p else '-1' for p, _, _ in bones.values()) + '};',
        'inline constexpr std::array<glm::vec3, count> pivots{{']
    for name, (_, pivot, _) in bones.items():
        lines.append('    {' + ', '.join(f'{a:.3f}f' for a in pivot) + '}, // ' + name)
    lines += ['}};', '// clang-format off']
    for name, rows in clips.items():
        lines.append('inline constexpr std::array<Key, %d> %s{{' % (len(rows), name))
        lines.extend('    {' + ','.join(map(str,row)) + '},' for row in rows)
        lines.append('}};')
    lines += ['// clang-format on','} // namespace shift::props::clerk','']
    path.write_bytes('\n'.join(lines).encode())


def read_keys(header, name):
    lines = header.read_text().split('> '+name+'{{\n')[1].split('}};')[0].splitlines()
    for line in lines:
        values = list(map(int,line.strip(' {},').split(',')))
        yield (v(values[:3]) * .0001,
               {bone: Quaternion(values[i:i+4]).normalized()
                for bone,i in zip(bones,range(3,len(values),4))})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('models',type=Path)
    parser.add_argument('header',type=Path)
    parser.add_argument('blend',type=Path)
    parser.add_argument('--takes',type=Path)
    parser.add_argument('--contact',type=int,default=88)
    parser.add_argument('--rebake',action='store_true')
    args = parser.parse_args(sys.argv[sys.argv.index('--')+1:])
    if args.rebake and args.takes:
        parser.error('Choose an edited rig or new takes.')
    if args.rebake:
        bpy.ops.wm.open_mainfile(filepath=str(args.blend.resolve()))
        rig = bpy.data.objects['Clerk']
    else:
        rig = bind(args.models)
    clips = {}
    cycle = (args.contact,args.contact+32)
    for name,duration,step in [('idle',120,4),('walk',32,1),('salute',87,2)]:
        if args.rebake:
            rig.animation_data.action = bpy.data.actions[name.title()]
            rig.animation_data.action_slot = rig.animation_data.action.slots[0]
            count = math.ceil(duration/step)+1
        else:
            if args.takes:
                rows = json.loads((args.takes/(name+'.json')).read_text())
                rows = [{k:v(val) for k,val in row.items()} for row in rows]
                count = math.ceil(duration/step)+1
                keys = [pose(rows, name, (cycle[0] if name=='walk' else 0)+i*duration/(count-1),cycle)
                        for i in range(count)]
            else:
                keys = list(read_keys(args.header,name))
            animate(rig, name, keys, duration)
            count = len(keys)
        clips[name] = export(rig, duration, count)
        print(name, count, 'samples, hip range', min(k[1] for k in clips[name]), max(k[1] for k in clips[name]))
    if args.takes or args.rebake:
        write_header(args.header, clips)
    if not args.rebake:
        scene = bpy.context.scene
        scene.frame_end = 88
        scene.frame_set(41)
        bpy.ops.wm.save_as_mainfile(filepath=str(args.blend.resolve()))


if __name__ == '__main__':
    main()
