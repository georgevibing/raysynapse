// SPDX-License-Identifier: MIT
// The cameras that move in a glTF scene, as film shots for camera::Film. level.mjs keeps them in
// the optional SHOT chunk of a level file, and engine/stage/level.hpp reads them.
//
// A camera is a shot when it moves, when something that carries it moves or when its lens zooms. Custom
// properties on the camera add what glTF has no field for: "stop" (the f-number), "focus" (metres,
// or the name of an object that stays sharp), "handheld" and "seconds", which also makes a shot of a
// camera that stands still.
//
// SHOT, version 1, little-endian. Strings are a uint32 byte length and UTF-8 bytes.
//   uint32 shots { string name, uint32 node, float seconds, float handheld, float frame,
//                  uint32 keys { float at, float eye[3], float target[3], float roll, float focal, float stop } }
// The fields are those of camera::Shot and camera::Key. seconds 0 ends with the last key.
import { ImportError } from './model-report.mjs';

export const SHOT_TAG = 'SHOT';
export const SHOT_VERSION = 1;
export const SHOT_LIMITS = Object.freeze({ name: 256, shots: 4096, keys: 1 << 20 });
const STEP = 1 / 24; // No two keys lie further apart, so a turn between them follows the file.
const DEPTH = 10;    // Metres to what is sharp, when the file does not say.

const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const unit = (v) => v.map((x) => x / Math.hypot(...v));
const multiply = (a, b) => {
  const out = new Array(16).fill(0);
  for (let c = 0; c < 4; ++c) for (let r = 0; r < 4; ++r) for (let k = 0; k < 4; ++k) out[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
  return out;
};
const compose = ([x, y, z], [i, j, k, w], [a, b, c]) => [
  (1 - 2 * (j * j + k * k)) * a, 2 * (i * j + k * w) * a, 2 * (i * k - j * w) * a, 0,
  2 * (i * j - k * w) * b, (1 - 2 * (i * i + k * k)) * b, 2 * (j * k + i * w) * b, 0,
  2 * (i * k + j * w) * c, 2 * (j * k - i * w) * c, (1 - 2 * (i * i + j * j)) * c, 0, x, y, z, 1];

// One animated value of the file at a time, as glTF defines its three interpolations.
function value(track, time) {
  const { times, values, mode, turn } = track, last = times.length - 1, at = (k) => values[mode === 'CUBICSPLINE' ? k * 3 + 1 : k];
  if (time <= times[0]) return at(0);
  if (time >= times[last]) return at(last);
  let i = 0;
  for (let step = 1 << 20; step; step >>= 1) if (i + step < last && times[i + step] <= time) i += step;
  const span = times[i + 1] - times[i], u = (time - times[i]) / span, a = at(i), b = at(i + 1);
  if (mode === 'STEP') return a;
  if (mode === 'CUBICSPLINE') {
    const out = values[i * 3 + 2], into = values[i * 3 + 3], v = u * u, w = v * u;
    const p = a.map((x, k) => (2 * w - 3 * v + 1) * x + (w - 2 * v + u) * span * out[k] + (3 * v - 2 * w) * b[k] + (w - v) * span * into[k]);
    return turn ? unit(p) : p;
  }
  if (!turn) return a.map((x, k) => x + (b[k] - x) * u);
  const cosine = a.reduce((sum, x, k) => sum + x * b[k], 0), side = Math.sign(cosine) || 1, angle = Math.acos(Math.min(1, Math.abs(cosine)));
  const [p, q] = angle < 1e-4 ? [1 - u, u] : [Math.sin((1 - u) * angle) / Math.sin(angle), Math.sin(u * angle) / Math.sin(angle)];
  return unit(a.map((x, k) => x * p + b[k] * q * side));
}

// json is the glTF JSON and element(accessor, i) gives element i of an accessor as an array of numbers.
// Returns the shots, notes for the report, and the nodes that only serve a shot.
export function cameraShots(json, element) {
  const nodes = json.nodes ?? [], cameras = json.cameras ?? [], notes = [], serves = new Set();
  const parent = new Map();
  for (const [i, node] of nodes.entries()) for (const child of node.children ?? []) parent.set(child, i);
  const chain = (node) => {
    const out = [];
    for (let n = node; n !== undefined && !out.includes(n); n = parent.get(n)) out.push(n);
    return out;
  };
  const called = (i) => nodes[i].name || `Node${i}`;

  // Every animated value once. Blender writes an animation for each object, all on the time of the scene.
  const tracks = new Map(), twice = new Set();
  for (const animation of json.animations ?? [])
    for (const { sampler: index, target = {} } of animation.channels ?? []) {
      let key = `${target.node}/${target.path}`;
      const pointer = target.extensions?.KHR_animation_pointer?.pointer;
      if (pointer !== undefined) {
        const [, node, path] = /^\/nodes\/(\d+)\/(translation|rotation|scale)$/.exec(pointer) ?? [];
        const [, camera] = /^\/cameras\/(\d+)\/perspective\/yfov$/.exec(pointer) ?? [];
        key = node ? `${node}/${path}` : camera ? `lens${camera}` : '';
      }
      const sampler = animation.samplers?.[index], count = json.accessors?.[sampler?.input]?.count ?? 0;
      if (!/^(\d+\/(translation|rotation|scale)|lens\d+)$/.test(key) || !count) continue;
      if (tracks.has(key)) {
        twice.add(key);
        continue;
      }
      const mode = sampler.interpolation ?? 'LINEAR', each = mode === 'CUBICSPLINE' ? 3 : 1;
      const times = Array.from({ length: count }, (_, i) => element(sampler.input, i)[0]);
      const values = Array.from({ length: count * each }, (_, i) => element(sampler.output, i));
      const still = values.every((v, i) => (each === 3 && i % 3 !== 1) ? v.every((x) => Math.abs(x) < 1e-7) : v.every((x, k) => Math.abs(x - values[each === 3 ? 1 : 0][k]) < 1e-6));
      tracks.set(key, { times, values, mode, turn: key.endsWith('rotation'), still });
    }
  const parts = (list) => list.flatMap((n) => ['translation', 'rotation', 'scale'].map((path) => `${n}/${path}`)).filter((key) => tracks.has(key));
  const local = (n, time) => {
    const node = nodes[n], read = (path, rest) => (tracks.has(`${n}/${path}`) ? value(tracks.get(`${n}/${path}`), time) : node[path] ?? rest);
    return node.matrix ?? compose(read('translation', [0, 0, 0]), read('rotation', [0, 0, 0, 1]), read('scale', [1, 1, 1]));
  };
  const world = (list, time) => list.reduce((m, n) => (m ? multiply(local(n, time), m) : local(n, time)), null);

  const shots = [];
  for (const [index, node] of nodes.entries()) {
    const camera = cameras[node.camera];
    if (!camera) continue;
    const name = called(index), carried = chain(index), extras = { ...camera.extras, ...node.extras };
    const lens = `lens${node.camera}`, own = [...parts(carried), ...(tracks.has(lens) ? [lens] : [])], moving = own.filter((key) => !tracks.get(key).still);
    const number = (key, low, high, unitText) => {
      if (extras[key] === undefined) return 0;
      if (typeof extras[key] === 'number' && extras[key] >= low && extras[key] <= high) return extras[key];
      notes.push(`"${name}": "${key}" is ${JSON.stringify(extras[key])}. Set it to ${unitText}.`);
      return 0;
    };
    if (!moving.length && extras.seconds === undefined) continue;
    if (camera.type !== 'perspective') {
      notes.push(`"${name}" moves and is orthographic. A film shot needs a perspective camera, so it stands still.`);
      continue;
    }
    const seconds = number('seconds', 0.01, 86400, 'its length in seconds'), begins = number('start', 0, 86400, 'the second of the timeline where it begins'), handheld = number('handheld', 0, 10, 'a number from 0 to 10');
    const stop = number('stop', 0.1, 1000, 'an f-number such as 2.8');
    if (!moving.length && !seconds) continue;

    // What stays sharp: a distance, or an object by name. Blender writes a property that holds an object as { name }.
    let sharp = null, focusName = null;
    const wanted = extras.focus?.name ?? extras.focus;
    if (typeof wanted === 'string') {
      const found = nodes.findIndex((n) => n.name === wanted);
      if (found < 0) notes.push(`"${name}" focuses on "${wanted}", which the file does not have.`);
      else sharp = chain(found), focusName = wanted;
    } else if (wanted !== undefined && !(typeof wanted === 'number' && wanted > 0 && wanted < 1e6))
      notes.push(`"${name}": "focus" is ${JSON.stringify(wanted)}. Set it to a distance in metres or to the name of an object.`);
    if (stop && !sharp && typeof wanted !== 'number') notes.push(`"${name}" has a stop and no focus, so it is sharp at ${DEPTH} m. Add the custom property "focus".`);

    const clash = own.find((key) => twice.has(key));
    if (clash) notes.push(`"${name}" is moved by more than one animation. The first one plays.`);
    // From its first key to its last one, or the part of the timeline that start and seconds name.
    const placed = typeof extras.start === 'number' && begins === extras.start;
    const start = placed ? begins : moving.length ? Math.min(...moving.map((key) => tracks.get(key).times[0])) : 0;
    const last = moving.length ? Math.max(start, ...moving.map((key) => tracks.get(key).times.at(-1))) : start;
    const end = placed && seconds ? Math.min(last, start + seconds) : last;
    const jump = moving.find((key) => tracks.get(key).mode === 'STEP');
    if (jump) notes.push(`"${name}" jumps from key to key. Use one camera for each shot, and the film cuts between them.`);

    // The keys of everything that moves it, and moments between those that lie far apart.
    const marks = new Set([start, end]);
    for (const key of [...moving, ...(sharp ? parts(sharp) : [])]) for (const t of tracks.get(key).times) {
      if (t > start && t < end) marks.add(t);
      if (tracks.get(key).mode === 'STEP' && t - 1e-3 > start && t < end) marks.add(t - 1e-3);
    }
    const sorted = [...marks].sort((a, b) => a - b).filter((t, i, all) => !i || t === end || t - all[i - 1] > 5e-4), times = [];
    for (const [i, t] of sorted.entries()) {
      const from = sorted[i - 1], more = i && moving.length ? Math.ceil((t - from) / STEP - 1e-3) : 1;
      for (let k = 1; k < more; ++k) times.push(from + ((t - from) * k) / more);
      times.push(t);
    }
    let roll = 0, before = null, over = null, behind = false;
    const keys = times.map((time) => {
      const m = world(carried, time), eye = m.slice(12, 15), back = unit(m.slice(8, 11));
      let forward = back.map((x) => -x), up = m.slice(4, 7);
      up = unit(up.map((x, i) => x - dot(up, forward) * forward[i]));
      // Straight up or down has no heading. A thousandth to the top of the picture gives it one.
      if (Math.hypot(forward[0], forward[2]) < 1e-3) forward = unit(forward.map((x, i) => x - Math.sign(forward[1]) * 1e-3 * up[i]));
      const flat = Math.hypot(forward[0], forward[2]), side = [-forward[2] / flat, 0, forward[0] / flat];
      const top = [-forward[1] * side[2], flat, forward[1] * side[0]];
      const lean = Math.atan2(dot(up, side), dot(up, top));
      roll += Math.atan2(Math.sin(lean - roll), Math.cos(lean - roll));
      if (before && dot(side, before) < 0.5) over ??= time - start;
      before = side;
      let depth = typeof wanted === 'number' && wanted > 0 ? wanted : DEPTH;
      if (sharp) {
        const place = world(sharp, time).slice(12, 15);
        depth = dot(place.map((x, i) => x - eye[i]), forward);
        behind ||= depth < 0.05;
      }
      depth = Math.max(depth, 0.05);
      const yfov = tracks.has(lens) ? value(tracks.get(lens), time)[0] : camera.perspective.yfov;
      return { at: time - start, eye, target: eye.map((x, i) => x + forward[i] * depth), roll, focal: 12 / Math.tan(yfov / 2), stop };
    });
    if (over !== null) notes.push(`"${name}" turns past straight up or down at ${over.toFixed(1)} s, where the picture spins. Lean the camera a little.`);
    if (behind) notes.push(`"${name}" focuses on "${focusName}", which is behind it for a time.`);
    if (keys.some((key) => ![key.at, ...key.eye, ...key.target, key.roll, key.focal].every(Number.isFinite) || !(key.focal > 0)))
      throw new ImportError(`The camera "${name}" has keys that are not finite.`, 'In Blender check its keyframes and focal length, then export again.');
    for (const n of [...carried, ...(sharp ?? [])]) if (nodes[n].mesh === undefined) serves.add(n);
    shots.push({ name, node: index, start, end: placed ? NaN : end, seconds, handheld, frame: camera.perspective.aspectRatio ?? 0, keys, focus: focusName ?? (typeof wanted === 'number' ? wanted : null) });
  }
  // An exporter that bakes gives all cameras the whole timeline.
  const baked = shots.filter((shot) => shot.keys.length > 1 && shots.some((other) => other !== shot && other.start === shot.start && other.end === shot.end));
  if (baked.length) notes.push(`${baked.map((shot) => `"${shot.name}"`).join(', ')} have keys for the same ${(baked[0].end - baked[0].start).toFixed(1)} s, so each lasts as long. Add the custom properties "start" and "seconds" to cut them.`);
  // In the order they begin on the timeline, as an editor would lay them out.
  shots.sort((a, b) => a.start - b.start || a.name.localeCompare(b.name, 'en', { numeric: true }));
  const total = shots.reduce((sum, shot) => sum + shot.keys.length, 0);
  if (shots.length > SHOT_LIMITS.shots || total > SHOT_LIMITS.keys)
    throw new ImportError(`The moving cameras have ${total} keys in ${shots.length} shots. A level takes ${SHOT_LIMITS.keys} in ${SHOT_LIMITS.shots}.`, 'Shorten the cameras in Blender or export them as several levels.');
  // An object whose keys are all the same stands still.
  for (const i of nodes.keys()) if (parts([i]).length && parts([i]).every((key) => tracks.get(key).still)) serves.add(i);
  return { shots, notes, serves };
}

// The chunk for writeLevel, or nothing without a shot. node is a place in the level's own list.
export function shotSection(shots) {
  if (!shots.length) return [];
  const names = shots.map((shot) => Buffer.from(shot.name, 'utf8'));
  const payload = Buffer.alloc(4 + shots.reduce((sum, shot, i) => sum + 24 + names[i].length + shot.keys.length * 40, 0));
  let p = 0;
  const u32 = (v) => (p = payload.writeUInt32LE(v, p)), f32 = (v) => (p = payload.writeFloatLE(v, p));
  u32(shots.length);
  for (const [i, shot] of shots.entries()) {
    u32(names[i].length);
    p += names[i].copy(payload, p);
    u32(shot.node);
    for (const v of [shot.seconds, shot.handheld, shot.frame]) f32(v);
    u32(shot.keys.length);
    for (const key of shot.keys) for (const v of [key.at, ...key.eye, ...key.target, key.roll, key.focal, key.stop]) f32(v);
  }
  return [{ tag: SHOT_TAG, version: SHOT_VERSION, flags: 0, payload }];
}

// The other way. fail(what) throws for a damaged chunk. nodes are those of the level.
export function readShots(payload, nodes, cameras, fail) {
  let p = 0;
  const need = (n) => p + n <= payload.length || fail('its film shots are truncated');
  const u32 = () => (need(4), (p += 4), payload.readUInt32LE(p - 4)), f32 = () => (need(4), (p += 4), payload.readFloatLE(p - 4));
  const count = u32(), shots = [];
  if (count > SHOT_LIMITS.shots) fail(`film shot count ${count} is over ${SHOT_LIMITS.shots}`);
  for (let i = 0; i < count; ++i) {
    const length = u32();
    if (length > SHOT_LIMITS.name) fail('the name of a film shot is too long');
    need(length);
    const name = payload.toString('utf8', p, (p += length)), node = u32();
    const [seconds, handheld, frame] = [f32(), f32(), f32()], n = u32();
    need(n * 40);
    const keys = Array.from({ length: n }, () => ({ at: f32(), eye: [f32(), f32(), f32()], target: [f32(), f32(), f32()], roll: f32(), focal: f32(), stop: f32() }));
    const sound = keys.every((key, k) => [key.at, ...key.eye, ...key.target, key.roll, key.focal, key.stop].every((x) => Math.abs(x) <= 1e6) &&
      key.focal >= 0.0099 && key.stop >= 0 && Math.hypot(...key.eye.map((x, c) => x - key.target[c])) > 1e-6 && (k ? key.at > keys[k - 1].at : key.at === 0));
    if (!n || !sound || cameras[nodes[node]?.camera]?.type !== 'perspective' || ![seconds, handheld, frame].every((x) => x >= 0 && x <= 1e6) ||
      !(seconds > 0 || keys.at(-1).at > 0))
      fail(`the film shot ${name} has keys or a length a camera cannot follow`);
    shots.push({ name, node, seconds, handheld, frame, keys });
  }
  if (p !== payload.length) fail('its film shots have bytes after the last one');
  return shots;
}
