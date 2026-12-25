// SPDX-License-Identifier: MIT
// The crash test dummy of the Physics Yard, made from numbers during the build: 15 bones, one rigid part for
// each and the clips that a game needs. Metres, looks along +z, its left is +x.
//   node dummy.mjs out/dummy.glb
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';

// ---- Turns ----
const rad = Math.PI / 180;
const mul = (a, b) => [
  a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]];
const back = (q) => [-q[0], -q[1], -q[2], q[3]];
const around = (axis, degrees) => { const s = Math.sin(degrees * rad / 2); return [axis[0] * s, axis[1] * s, axis[2] * s, Math.cos(degrees * rad / 2)]; };
const X = (d) => around([1, 0, 0], d), Y = (d) => around([0, 1, 0], d), Z = (d) => around([0, 0, 1], d);
const turned = (q, v) => mul(mul(q, [...v, 0]), back(q)).slice(0, 3);
const add = (a, b) => a.map((x, i) => x + b[i]), sub = (a, b) => a.map((x, i) => x - b[i]);
const long = (a) => Math.hypot(...a), unit = (a) => a.map((x) => x / long(a));
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const mix = (a, b, t) => a + (b - a) * t, smooth = (t) => t * t * (3 - 2 * t);
const shortest = (a, b) => { const c = cross(a, b), w = 1 + a[0] * b[0] + a[1] * b[1] + a[2] * b[2], l = Math.hypot(...c, w); return [...c.map((x) => x / l), w / l]; };

// ---- Bones ----
const thigh = .43, shin = .42, ankle = .075, hipX = .095, hipY = -.05, standing = thigh + shin + ankle - hipY;
const bones = [['Hips', null, [0, standing, 0]], ['Spine', 'Hips', [0, .13, 0]], ['Head', 'Spine', [0, .42, 0]]];
for (const [s, x] of [['.L', 1], ['.R', -1]])
  bones.push([`UpperArm${s}`, 'Spine', [x * .205, .335, 0]], [`Forearm${s}`, `UpperArm${s}`, [0, -.28, 0]], [`Hand${s}`, `Forearm${s}`, [0, -.26, 0]],
    [`Thigh${s}`, 'Hips', [x * hipX, hipY, 0]], [`Shin${s}`, `Thigh${s}`, [0, -thigh, 0]], [`Foot${s}`, `Shin${s}`, [0, -shin, 0]]);
const place = new Map();
for (const [name, parent, at] of bones) place.set(name, parent ? add(place.get(parent), at) : at);

// ---- Shapes ----
const doc = new Document(), buffer = doc.createBuffer(), scene = doc.createScene();
const finishes = {
  vinyl: [[.80, .42, .10], .42], rubber: [[.035, .035, .04], .7], shoe: [[.05, .05, .055], .55], black: [[.012, .012, .014], .5], yellow: [[.95, .72, .06], .45], white: [[.85, .85, .82], .5],
};
const surfaces = {};
for (const name of Object.keys(finishes)) surfaces[name] = { at: [], normal: [], uv: [], bone: [], index: [] };

// Rings around the y axis of a bone: [height, half width, half depth, z of the middle]. `square` 2 is round.
function turnedPart(bone, finish, rings, { square = 2, sides = 28, tilt = [0, 0, 0, 1], move = [0, 0, 0] } = {}) {
  const out = surfaces[finish], first = out.at.length / 3, points = [];
  const outline = (r, a) => {
    const c = Math.cos(a), s = Math.sin(a), k = (Math.abs(c) ** square + Math.abs(s) ** square) ** (-1 / square);
    return [r[1] * c * k, r[0], (r[3] ?? 0) + r[2] * s * k];
  };
  for (const r of rings) points.push(Array.from({ length: sides + 1 }, (_, i) => outline(r, (i % sides) / sides * 2 * Math.PI)));
  const row = sides + 1;
  points.forEach((ring, j) => ring.forEach((p, i) => {
    const before = points[Math.max(j - 1, 0)][i], after = points[Math.min(j + 1, points.length - 1)][i];
    const left = ring[(i + sides - 1) % sides], right = ring[(i + 1) % sides];
    let n = cross(sub(after, before), sub(right, left));
    if (long(n) < 1e-12) n = [0, j ? 1 : -1, 0];
    out.at.push(...add(place.get(bone), add(turned(tilt, p), move)));
    out.normal.push(...turned(tilt, unit(n)));
    out.uv.push(i / sides, j / (points.length - 1));
    out.bone.push(bone);
  }));
  for (let j = 0; j + 1 < points.length; ++j)
    for (let i = 0; i < sides; ++i) {
      const a = first + j * row + i, b = a + row;
      out.index.push(a, b, a + 1, a + 1, b, b + 1);
    }
}
// A profile from few numbers: rounded at both ends, smooth in between.
function limb(bone, finish, keys, options = {}) {
  const rings = [], steps = 5, first = keys[0], last = keys.at(-1), cap = (k, way, list) => {
    const deep = (options.cap ?? .8) * Math.min(k[1], k[2]);
    for (const i of list) { const a = i / 4 * Math.PI / 2; rings.push([k[0] + way * deep * Math.sin(a), Math.max(k[1] * Math.cos(a), 1e-4), Math.max(k[2] * Math.cos(a), 1e-4), k[3] ?? 0]); }
  };
  cap(first, -1, [4, 3, 2, 1]);
  for (let k = 0; k + 1 < keys.length; ++k)
    for (let i = 0; i < steps; ++i) {
      const t = i / steps, p = [keys[Math.max(k - 1, 0)], keys[k], keys[k + 1], keys[Math.min(k + 2, keys.length - 1)]];
      rings.push([0, 1, 2, 3].map((c) => {
        const [a, b, d, e] = p.map((x) => x[c] ?? 0);
        return .5 * (2 * b + (d - a) * t + (2 * a - 5 * b + 4 * d - e) * t * t + (3 * b - a - 3 * d + e) * t ** 3);
      }));
    }
  rings.push([last[0], last[1], last[2], last[3] ?? 0]);
  cap(last, 1, [1, 2, 3, 4]);
  turnedPart(bone, finish, rings, options);
}
const ball = (bone, finish, r, at = [0, 0, 0], squash = [1, 1, 1]) =>
  turnedPart(bone, finish, Array.from({ length: 13 }, (_, i) => { const a = (i / 12 - .5) * Math.PI; return [r * squash[1] * Math.sin(a), Math.max(r * squash[0] * Math.cos(a), 1e-4), Math.max(r * squash[2] * Math.cos(a), 1e-4)]; }), { move: at });
// The round sign of a test dummy: four quarters, yellow and black, on a thin plate. `way` points off the body.
function sign(bone, r, at, way) {
  const q = shortest([0, 0, 1], unit(way));
  turnedPart(bone, 'white', [[0, r * 1.16, r * 1.16], [.004, r * 1.16, r * 1.16], [.005, 1e-4, 1e-4]], { tilt: mul(q, X(90)), move: at });
  for (let quarter = 0; quarter < 4; ++quarter) {
    const out = surfaces[quarter % 2 ? 'black' : 'yellow'], first = out.at.length / 3, n = turned(q, [0, 0, 1]);
    const put = (x, y) => { out.at.push(...add(place.get(bone), add(turned(q, [x, y, .007]), at))); out.normal.push(...n); out.uv.push(x / r / 2 + .5, y / r / 2 + .5); out.bone.push(bone); };
    put(0, 0);
    for (let i = 0; i <= 8; ++i) { const a = (quarter + i / 8) * Math.PI / 2; put(r * Math.cos(a), r * Math.sin(a)); }
    for (let i = 1; i <= 8; ++i) out.index.push(first, first + i, first + i + 1);
  }
}

limb('Hips', 'vinyl', [[-.075, .10, .085], [-.02, .148, .108], [.05, .138, .10]], { square: 2.5 });
limb('Hips', 'rubber', [[.05, .112, .086], [.13, .108, .083]], { square: 2.3 });
limb('Spine', 'vinyl', [[.055, .122, .092], [.15, .142, .108], [.27, .158, .115], [.345, .135, .095], [.375, .075, .066]], { square: 2.5 });
limb('Spine', 'rubber', [[.38, .046, .046], [.43, .045, .045]]);
limb('Head', 'vinyl', [[.045, .052, .062, .012], [.09, .068, .088, .012], [.15, .076, .097, .004], [.205, .068, .086, -.004]], { cap: .75, sides: 32 });
ball('Head', 'vinyl', .017, [0, .108, .104], [.9, 1.5, 1]);
for (const [s, x] of [['.L', 1], ['.R', -1]]) {
  ball(`UpperArm${s}`, 'rubber', .052);
  limb(`UpperArm${s}`, 'vinyl', [[-.235, .038, .038], [-.14, .045, .046], [-.05, .05, .052]]);
  ball(`Forearm${s}`, 'rubber', .037);
  limb(`Forearm${s}`, 'vinyl', [[-.225, .026, .028], [-.12, .036, .037], [-.05, .038, .039]]);
  limb(`Hand${s}`, 'rubber', [[-.15, .012, .03, .004], [-.09, .017, .04, .004], [-.02, .019, .028]]);
  limb(`Hand${s}`, 'rubber', [[-.05, .011, .012], [.015, .012, .013]], { tilt: X(-150), move: [0, -.035, .03] });
  ball(`Thigh${s}`, 'rubber', .074);
  limb(`Thigh${s}`, 'vinyl', [[-.365, .055, .058], [-.22, .068, .074], [-.07, .078, .084]]);
  ball(`Shin${s}`, 'rubber', .052);
  limb(`Shin${s}`, 'vinyl', [[-.355, .036, .038], [-.17, .05, .055, -.008], [-.065, .05, .052]]);
  ball(`Foot${s}`, 'rubber', .036);
  limb(`Foot${s}`, 'shoe', [[-.075, .036, .034], [.0, .043, .036], [.1, .047, .032], [.15, .04, .022]], { tilt: X(90), move: [0, -.041, 0], cap: .7, square: 2.6 });
  sign('Head', .034, [x * .0765, .14, .0], [x, 0, 0]);
  sign(`UpperArm${s}`, .03, [x * .0505, -.03, 0], [x, .06, 0]);
  sign(`Thigh${s}`, .036, [x * .077, -.06, 0], [x, 0, 0]);
  sign(`Shin${s}`, .03, [x * .0505, .0, 0], [x, 0, 0]);
}
sign('Spine', .05, [0, .24, .114], [0, .05, 1]);
sign('Spine', .05, [0, .24, -.114], [0, .05, -1]);

// ---- Skin ----
const nodes = new Map(), skin = doc.createSkin('Dummy');
const inverse = [];
for (const [name, parent, at] of bones) {
  const node = doc.createNode(name).setTranslation(at);
  nodes.set(name, node);
  parent ? nodes.get(parent).addChild(node) : scene.addChild(node);
  skin.addJoint(node);
  const p = place.get(name);
  inverse.push(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -p[0], -p[1], -p[2], 1);
}
const order = bones.map(([name]) => name);
const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
skin.setInverseBindMatrices(accessor('MAT4', new Float32Array(inverse))).setSkeleton(nodes.get('Hips'));
const mesh = doc.createMesh('Dummy');
for (const [name, s] of Object.entries(surfaces)) {
  const [colour, roughness] = finishes[name];
  mesh.addPrimitive(doc.createPrimitive().setIndices(accessor('SCALAR', new Uint32Array(s.index)))
    .setAttribute('POSITION', accessor('VEC3', new Float32Array(s.at))).setAttribute('NORMAL', accessor('VEC3', new Float32Array(s.normal)))
    .setAttribute('TEXCOORD_0', accessor('VEC2', new Float32Array(s.uv)))
    .setAttribute('JOINTS_0', accessor('VEC4', new Uint16Array(s.bone.flatMap((b) => [order.indexOf(b), 0, 0, 0]))))
    .setAttribute('WEIGHTS_0', accessor('VEC4', new Float32Array(s.bone.flatMap(() => [1, 0, 0, 0]))))
    .setMaterial(doc.createMaterial(name).setBaseColorFactor([...colour, 1]).setRoughnessFactor(roughness).setMetallicFactor(0)));
}
scene.addChild(doc.createNode('Body').setMesh(mesh).setSkin(skin));

// ---- Clips ----
// One moment: where the hips are, how the back and arms bend, and where the feet stand. The legs follow.
const rest = { hips: [0, standing - .012, 0], lean: 0, roll: 0, twist: 0, bend: 0, spineTwist: 0, nod: 0, look: 0,
  armL: [0, 7], armR: [0, 7], elbowL: 12, elbowR: 12, footL: [hipX, ankle, 0], footR: [-hipX, ankle, 0], tipL: 0, tipR: 0, free: null };
function solve(m) {
  const q = new Map(), hips = mul(Y(m.twist), mul(X(m.lean), Z(m.roll)));
  q.set('Hips', hips);
  q.set('Spine', mul(Y(m.spineTwist), X(m.bend)));
  q.set('Head', mul(Y(m.look), X(m.nod)));
  for (const [s, x, arm, elbow, foot, tip] of [['.L', 1, m.armL, m.elbowL, m.footL, m.tipL], ['.R', -1, m.armR, m.elbowR, m.footR, m.tipR]]) {
    q.set(`UpperArm${s}`, mul(X(-arm[0]), Z(x * arm[1]))); // Forwards, and away from the body.
    q.set(`Forearm${s}`, X(-elbow));
    q.set(`Hand${s}`, X(-elbow * .12));
    if (m.free) { // The legs hang from the hips: forwards, apart, knee and toes.
      const [front, apart, knee, toes] = s === '.L' ? m.free[0] : m.free[1];
      q.set(`Thigh${s}`, mul(X(-front), Z(x * apart))), q.set(`Shin${s}`, X(knee)), q.set(`Foot${s}`, X(toes));
      continue;
    }
    const joint = add(m.hips, turned(hips, [x * hipX, hipY, 0]));
    const way = turned(back(hips), sub(foot, joint)), far = Math.min(long(way), (thigh + shin) * .9985);
    const inner = Math.acos(Math.min(1, (thigh ** 2 + far ** 2 - shin ** 2) / (2 * thigh * far))) / rad;
    const knee = 180 - Math.acos(Math.max(-1, (thigh ** 2 + shin ** 2 - far ** 2) / (2 * thigh * shin))) / rad;
    const upper = mul(shortest([0, -1, 0], unit(way)), X(-inner));
    q.set(`Thigh${s}`, upper), q.set(`Shin${s}`, X(knee));
    q.set(`Foot${s}`, mul(back(mul(hips, mul(upper, X(knee)))), X(tip)));
  }
  return q;
}
function clip(name, seconds, at, frames = Math.max(12, Math.round(seconds * 30))) {
  const animation = doc.createAnimation(name), times = accessor('SCALAR', new Float32Array(Array.from({ length: frames + 1 }, (_, i) => i / frames * seconds)));
  const moments = Array.from({ length: frames + 1 }, (_, i) => at(i / frames)), turns = moments.map(solve);
  const track = (node, path, type, values) => {
    const sampler = doc.createAnimationSampler().setInput(times).setOutput(accessor(type, new Float32Array(values))).setInterpolation('LINEAR');
    animation.addSampler(sampler).addChannel(doc.createAnimationChannel().setTargetNode(nodes.get(node)).setTargetPath(path).setSampler(sampler));
  };
  track('Hips', 'translation', 'VEC3', moments.flatMap((m) => m.hips));
  for (const name of order) {
    let before = [0, 0, 0, 1];
    track(name, 'rotation', 'VEC4', turns.flatMap((t) => { let q = t.get(name); if (q.reduce((a, v, i) => a + v * before[i], 0) < 0) q = q.map((v) => -v); return before = q; }));
  }
}
const wave = (t, shift = 0) => Math.sin((t + shift) * 2 * Math.PI);

// A foot on the ground goes back as fast as the body goes forwards, then swings to the front. `ball` is how far the
// toes are before the ankle: the heel rises around them.
function step(t, { speed, seconds, stance, lift, heel, strike }) {
  const reach = speed * seconds * stance / 2, ball = .115;
  t = ((t % 1) + 1) % 1;
  if (t < stance) {
    const part = t / stance, z = reach - 2 * reach * part;
    const tip = part < .18 ? -strike * (1 - part / .18) : part > .55 ? heel * smooth((part - .55) / .45) ** 1.3 : 0;
    if (tip >= 0) // Around the toes.
      return { z: z + ball - ball * Math.cos(tip * rad) - ankle * Math.sin(-tip * rad), y: ankle * Math.cos(tip * rad) + ball * Math.sin(tip * rad), tip };
    return { z, y: ankle + .05 * Math.sin(-tip * rad), tip }; // On the heel.
  }
  const part = (t - stance) / (1 - stance), from = step(stance - 1e-6, { speed, seconds, stance, lift, heel, strike }), to = { z: reach, y: ankle + .05 * Math.sin(strike * rad), tip: -strike };
  const s = smooth(part);
  return { z: mix(from.z, to.z, mix(part, s, .6)), y: mix(from.y, to.y, s) + lift * Math.sin(Math.PI * part) ** 1.2, tip: mix(from.tip * (1 + .3 * Math.sin(Math.PI * Math.min(1, part * 2))), to.tip, smooth(Math.min(1, part * 1.15))) };
}
function gait(how) {
  return (t) => {
    const l = step(t, how), r = step(t + .5, how), narrow = how.narrow ?? .75, swing = how.arms;
    return { ...rest,
      hips: [how.sway * wave(t, -.02), standing - how.low + how.bounce * Math.cos((t * 2 + how.beat) * 2 * Math.PI), .01],
      lean: how.lean, roll: how.roll * wave(t, .02), twist: -how.turn * Math.cos((t - .02) * 2 * Math.PI), spineTwist: how.turn * 1.9 * Math.cos((t - .04) * 2 * Math.PI), bend: how.bend, nod: -how.lean - how.bend + 2,
      footL: [hipX * narrow, l.y, l.z], footR: [-hipX * narrow, r.y, r.z], tipL: l.tip, tipR: r.tip,
      armL: [how.armAt - swing * Math.cos((t - .03) * 2 * Math.PI), how.out], armR: [how.armAt + swing * Math.cos((t - .03) * 2 * Math.PI), how.out],
      elbowL: how.elbow - how.pump * Math.cos((t - .08) * 2 * Math.PI), elbowR: how.elbow + how.pump * Math.cos((t - .08) * 2 * Math.PI) };
  };
}
clip('Idle', 3, (t) => ({ ...rest, hips: [.006 * wave(t), standing - .014 - .003 * wave(t * 2), 0], bend: 1.2 * wave(t, .1), nod: -1 * wave(t, .15), look: 4 * wave(t, .3), roll: .5 * wave(t),
  armL: [2 + wave(t, .1), 8 + .8 * wave(t)], armR: [2 + wave(t, .15), 8 + .8 * wave(t)], elbowL: 14, elbowR: 14, footL: [hipX * 1.15, ankle, .02], footR: [-hipX * 1.15, ankle, -.02] }));
clip('Walk', 1, gait({ speed: 1.5, seconds: 1, stance: .6, lift: .05, heel: 48, strike: 20, low: .048, bounce: .014, beat: .32, sway: .018, lean: 2, roll: 2.5, turn: 5, bend: 1, armAt: 2, arms: 24, elbow: 20, pump: 9, out: 7 }));
clip('Run', .64, gait({ speed: 4.4, seconds: .64, stance: .31, lift: .24, heel: 52, strike: 4, low: .085, bounce: .035, beat: .1, sway: .008, lean: 9, roll: 3, turn: 8, bend: 5, armAt: -4, arms: 42, elbow: 88, pump: 14, out: 9, narrow: .45 }));
clip('Air', 1.2, (t) => ({ ...rest, lean: 6, bend: 6, nod: -6, armL: [28 + 14 * wave(t), 52 + 8 * wave(t, .2)], armR: [28 - 14 * wave(t), 52 + 8 * wave(t, .4)], elbowL: 38, elbowR: 38,
  free: [[38 + 6 * wave(t), 4, 52 + 5 * wave(t), 18], [14 - 6 * wave(t), 4, 44 - 5 * wave(t), 26]] }));
clip('Swim', 1.5, (t) => ({ ...rest, hips: [0, 1.2, -.1], lean: 74, bend: -10 + 2 * wave(t * 2), roll: 5 * wave(t), nod: -48,
  armL: [95 + 75 * wave(t), 20 + 14 * wave(t, .25)], armR: [95 - 75 * wave(t), 20 - 14 * wave(t, .25)], elbowL: 32 + 26 * wave(t, .3), elbowR: 32 - 26 * wave(t, .3),
  free: [[4 + 17 * wave(t * 3), 3, 14 - 11 * wave(t * 3, .12), 48], [4 - 17 * wave(t * 3), 3, 14 + 11 * wave(t * 3, .12), 48]] }));
clip('Float', 2, (t) => ({ ...rest, hips: [0, .93 + .015 * wave(t), 0], lean: 10, bend: 4, nod: -10, armL: [42 + 10 * wave(t), 46 + 16 * wave(t, .25)], armR: [42 - 10 * wave(t), 46 + 16 * wave(t, .25)], elbowL: 48, elbowR: 48,
  free: [[30 + 20 * wave(t), 10, 52 - 24 * wave(t, .1), 30], [30 - 20 * wave(t), 10, 52 + 24 * wave(t, .1), 30]] }));
clip('Sit', 2, (t) => ({ ...rest, hips: [0, 0, 0], lean: -14, bend: 6 + .4 * wave(t), nod: 8, look: 1.5 * wave(t), armL: [62, 4], armR: [62, 4], elbowL: 32, elbowR: 32, free: [[92, 5, 48, 12], [92, 5, 48, 12]] }));

// Poses in a row, with the legs solved in between.
function through(keys) {
  const blend = (a, b, t) => Array.isArray(a) ? a.map((v, i) => blend(v, b[i], t)) : a === null ? null : mix(a, b, t);
  const end = keys.at(-1)[0];
  return (t) => {
    const now = t * end, i = Math.max(0, Math.min(keys.length - 2, keys.findIndex(([at]) => at > now) - 1 < 0 ? keys.length - 2 : keys.findIndex(([at]) => at > now) - 1));
    const [from, a] = keys[i], [to, b] = keys[i + 1], part = smooth(Math.min(1, (now - from) / (to - from))), A = { ...rest, ...a }, B = { ...rest, ...b };
    return Object.fromEntries(Object.keys(rest).map((k) => [k, blend(A[k], B[k], part)]));
  };
}
const stand = { footL: [hipX * 1.15, ankle, .02], footR: [-hipX * 1.15, ankle, -.02], armL: [2, 8], armR: [2, 8], elbowL: 14, elbowR: 14 };
const fromBack = [
  [0, { hips: [0, .115, -.42], lean: -88, bend: 0, nod: 4, armL: [-4, 24], armR: [-4, 24], elbowL: 14, elbowR: 14, footL: [.14, .07, .46], footR: [-.14, .07, .46], tipL: -62, tipR: -62 }],
  [.5, { hips: [0, .125, -.42], lean: -50, bend: 34, nod: 24, armL: [-34, 22], armR: [-34, 22], elbowL: 10, elbowR: 10, footL: [.14, .08, .2], footR: [-.14, .075, .32], tipL: -12, tipR: -30 }],
  [.95, { hips: [0, .2, -.36], lean: -6, bend: 40, nod: -6, armL: [-26, 26], armR: [48, 14], elbowL: 12, elbowR: 30, footL: [.15, ankle, .02], footR: [-.15, ankle, .02], tipL: 0, tipR: 0 }],
  [1.35, { hips: [0, .43, -.15], lean: 38, bend: 30, nod: -34, armL: [46, 14], armR: [52, 14], elbowL: 26, elbowR: 26, footL: [.13, ankle, .02], footR: [-.13, ankle, -.02] }],
  [1.8, { hips: [0, .76, -.05], lean: 26, bend: 14, nod: -18, armL: [22, 10], armR: [22, 10], elbowL: 24, elbowR: 24, footL: [.115, ankle, .02], footR: [-.115, ankle, -.02] }],
  [2.25, { hips: [0, standing - .014, 0], ...stand }]];
const fromFront = [
  [0, { hips: [0, .12, .2], lean: 88, bend: -2, nod: -10, armL: [158, 24], armR: [158, 24], elbowL: 40, elbowR: 40, footL: [.12, .13, -.68], footR: [-.12, .13, -.68], tipL: 82, tipR: 82 }],
  [.5, { hips: [0, .3, .06], lean: 68, bend: -14, nod: -22, armL: [84, 14], armR: [84, 14], elbowL: 26, elbowR: 26, footL: [.12, .15, -.6], footR: [-.12, .15, -.6], tipL: 72, tipR: 72 }],
  [.95, { hips: [0, .47, -.1], lean: 72, bend: 8, nod: -34, armL: [80, 10], armR: [80, 10], elbowL: 14, elbowR: 14, footL: [.12, ankle + .02, .05], footR: [-.12, .14, -.44], tipL: 6, tipR: 58 }],
  [1.4, { hips: [0, .6, -.05], lean: 46, bend: 18, nod: -34, armL: [44, 12], armR: [44, 12], elbowL: 34, elbowR: 30, footL: [.12, ankle, .04], footR: [-.12, .12, -.2], tipL: 0, tipR: 40 }],
  [1.95, { hips: [0, standing - .014, 0], ...stand }]];
clip('GetUpBack', 2.25, through(fromBack));
clip('GetUpFront', 1.95, through(fromFront));

const out = process.argv[2];
if (!out) throw new Error('Usage: node dummy.mjs out/dummy.glb');
mkdirSync(dirname(out), { recursive: true });
writeFileSync(out, await new NodeIO().writeBinary(doc));
