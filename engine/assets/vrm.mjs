// SPDX-License-Identifier: MIT
// Face and spring settings of a VRM avatar, in the terms of animation::FaceNotes and animation::SwingSetup. Joints are
// node indices of the glTF JSON. This file has no dependencies.
//   readVrm(json)   the notes of version 0 or 1, or null for any other file
const OLD_NAMES = {
  joy: 'happy', angry: 'angry', sorrow: 'sad', fun: 'relaxed', a: 'aa', i: 'ih', u: 'ou', e: 'ee', o: 'oh',
  blink: 'blink', blink_l: 'blinkLeft', blink_r: 'blinkRight', lookup: 'lookUp', lookdown: 'lookDown',
  lookleft: 'lookLeft', lookright: 'lookRight', neutral: 'neutral',
};
const LOOKS = ['lookUp', 'lookDown', 'lookLeft', 'lookRight'];
// Both versions simulate springs at 60 Hz and move the end of a joint by stiffness / 60 metres in each step, which is
// an acceleration of 60 * stiffness. animation::SwingJoint uses multiples of gravity.
const pull = (force) => (60 * force) / 9.81;
const number = (value, fallback) => (Number.isFinite(value) ? value : fallback);
const vector = (v, fallback = [0, 0, 0]) => {
  const list = Array.isArray(v) ? v : v ? [v.x, v.y, v.z] : fallback;
  return [0, 1, 2].map((i) => number(list[i], fallback[i]));
};
const list = (value) => (Array.isArray(value) ? value : []);

// Shape key names of a mesh. Unnamed ones get a generated name, because a rig finds them by name.
function shapeNames(json, index) {
  const mesh = json.meshes?.[index], count = mesh?.primitives?.[0]?.targets?.length ?? 0;
  if (!count) return [];
  const given = mesh.extras?.targetNames ?? mesh.primitives[0].extras?.targetNames ?? [];
  const names = Array.from({ length: count }, (_, i) => String(given[i] || `${mesh.name || `Mesh${index}`} ${i}`));
  mesh.extras = { ...mesh.extras, targetNames: names };
  return names;
}

const gaze = (map, bone, most, turn) => {
  const input = Math.max(number(map?.[most], 90), 0.01) * Math.PI / 180;
  return [input, bone ? Math.abs(number(map?.[turn], 10)) * Math.PI / 180 : input];
};

function current(json, vrm, springs) {
  const expressions = [];
  for (const [name, one] of [...Object.entries(vrm?.expressions?.preset ?? {}), ...Object.entries(vrm?.expressions?.custom ?? {})]) {
    const shapes = list(one?.morphTargetBinds).map(({ node, index, weight }) => [shapeNames(json, json.nodes?.[node]?.mesh)[index], number(weight, 1)]);
    const left = (rule) => (rule === 'block' || rule === 'blend' ? 0 : 1);
    expressions.push({ name, shapes: shapes.filter(([shape]) => shape), blink: left(one?.overrideBlink), gaze: left(one?.overrideLookAt), speech: left(one?.overrideMouth) });
  }
  const look = vrm?.lookAt, bone = look?.type !== 'expression';
  const range = (map) => gaze(map, bone, 'inputMaxValue', 'outputScale');
  const swing = { bodies: [], chains: [] }, places = new Map();
  list(springs?.colliders).forEach(({ node, shape } = {}, i) => {
    const round = shape?.capsule ?? shape?.sphere;
    if (!round || !Number.isInteger(node)) return;
    const a = vector(round.offset);
    places.set(i, swing.bodies.push({ node, a, b: shape.capsule ? vector(round.tail) : a, radius: Math.max(number(round.radius, 0), 0) }) - 1);
  });
  for (const spring of list(springs?.springs)) {
    const bodies = list(spring.colliderGroups).flatMap((group) => list(springs.colliderGroups?.[group]?.colliders));
    swing.chains.push({
      name: String(spring.name ?? ''),
      joints: list(spring.joints).map((joint) => ({
        node: joint.node, stiffness: pull(number(joint.stiffness, 1)), drag: number(joint.dragForce, 0.5), gravity: pull(number(joint.gravityPower, 0)),
        radius: number(joint.hitRadius, 0), down: vector(joint.gravityDir, [0, -1, 0]),
      })),
      bodies: bodies.map((id) => places.get(id)).filter((id) => id !== undefined),
      tip: [0, 0, 0],
      anchored: Number.isInteger(spring.center),
    });
  }
  return {
    expressions,
    joints: Object.entries(vrm?.humanoid?.humanBones ?? {}).map(([name, one]) => [name, one?.node]),
    bone,
    gaze: look ? [range(look.rangeMapHorizontalInner), range(look.rangeMapHorizontalOuter), range(look.rangeMapVerticalUp), range(look.rangeMapVerticalDown)] : null,
    swing,
  };
}

function old(json, vrm) {
  const expressions = list(vrm.blendShapeMaster?.blendShapeGroups).map((group) => ({
    name: OLD_NAMES[String(group.presetName ?? '').toLowerCase()] ?? String(group.name || 'expression'),
    shapes: list(group.binds).map(({ mesh, index, weight }) => [shapeNames(json, mesh)[index], number(weight, 100) / 100]).filter(([shape]) => shape),
    blink: 1, gaze: 1, speech: 1,
  }));
  const look = vrm.firstPerson, bone = look?.lookAtTypeName !== 'BlendShape';
  const range = (map) => gaze(map, bone, 'xRange', 'yRange');
  const swing = { bodies: [], chains: [] }, groups = [];
  for (const { node, colliders } of list(vrm.secondaryAnimation?.colliderGroups))
    groups.push(list(colliders).map(({ offset, radius }) => {
      const [x, y, z] = vector(offset), a = [x, y, -z]; // Written in the axes of the tool that made it.
      return swing.bodies.push({ node, a, b: a, radius: Math.max(number(radius, 0), 0) }) - 1;
    }));
  for (const group of list(vrm.secondaryAnimation?.boneGroups)) {
    const settings = {
      stiffness: pull(number(group.stiffiness, 1)), drag: number(group.dragForce, 0.4), gravity: pull(number(group.gravityPower, 0)),
      radius: number(group.hitRadius, 0.02), down: vector(group.gravityDir, [0, -1, 0]),
    };
    const bodies = list(group.colliderGroups).flatMap((id) => groups[id] ?? []);
    // From each root to the leaves. A chain continues with the first child joint, and the others start new ones.
    const waiting = [...list(group.bones)], seen = new Set();
    while (waiting.length) {
      const joints = [];
      let node = waiting.shift();
      const first = node;
      while (json.nodes?.[node] && !seen.has(node)) {
        seen.add(node);
        joints.push({ node, ...settings });
        const [next, ...others] = list(json.nodes[node].children);
        waiting.push(...others);
        node = next;
      }
      if (!joints.length) continue;
      const way = vector(json.nodes[joints.at(-1).node].translation), size = Math.hypot(...way);
      const tip = size > 0 ? way.map((x) => (x / size) * 0.07) : [0, 0.07, 0]; // 7 cm past the last joint.
      swing.chains.push({ name: String(group.comment || json.nodes[first].name || ''), joints, bodies, tip, anchored: Number.isInteger(group.center) && group.center >= 0 });
    }
  }
  return {
    expressions,
    joints: list(vrm.humanoid?.humanBones).map(({ bone: name, node }) => [name, node]),
    bone,
    gaze: look ? [range(look.lookAtHorizontalInner), range(look.lookAtHorizontalOuter), range(look.lookAtVerticalUp), range(look.lookAtVerticalDown)] : null,
    swing,
  };
}

export function readVrm(json) {
  const ext = json?.extensions ?? {};
  if (!ext.VRM && !ext.VRMC_vrm && !ext.VRMC_springBone) return null;
  const { expressions, joints, bone, gaze: ranges, swing } = ext.VRM ? old(json, ext.VRM) : current(json, ext.VRMC_vrm, ext.VRMC_springBone);
  const names = new Set();
  return {
    face: {
      // When joints turn the eyes, the four look expressions are redundant. An expression without effect is left out.
      expressions: expressions.filter(({ name, shapes }) => name && shapes.length && !(bone && LOOKS.includes(name)) && !names.has(name) && names.add(name)),
      joints: joints.filter(([name, node]) => name && Number.isInteger(node)),
      ...(ranges ? { gaze: ranges } : {}),
    },
    swing: { bodies: swing.bodies, chains: swing.chains.filter(({ joints: j }) => j.length) },
  };
}
