import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';

export const width = 1672, height = 941;
const identity = { studio: false, filmic: false, temperature: 0, contrast: 1, saturation: 1, bloom: 0, debug: 0 };
const grade = { filmic: true, temperature: 0.14, contrast: 1.08, saturation: 1.06 };
export const variants = {
  default: identity,
  studio: { ...identity, studio: true },
  viewer: { ...identity, studio: true, focal: 31.26, filmic: true, bloom: .12 },
  filmic: { ...identity, studio: true, ...grade },
  bloom: { ...identity, studio: true, bloom: 0.18 },
  cinema: { ...identity, studio: true, ...grade, bloom: 0.18 },
  ...Object.fromEntries([1, 2, 3, 4, 5, 6, 7].map(debug => ['debug' + debug, { ...identity, studio: true, debug }])),
};
export const expectsTemporal = look => look.studio && look.debug !== 6 && look.debug !== 7;
export const sha = data => createHash('sha256').update(data).digest('hex');
const close = (x, y) => Number.isFinite(x) && Math.abs(x - y) < 0.00004;
const isVec3 = v => Array.isArray(v) && v.length === 3 && v.every(Number.isFinite);
const rigContainmentKeys = [
  'rigClip', 'rigMinimum', 'rigMaximum', 'modelMinimum', 'modelMaximum', 'shadowCenter', 'shadowExtent',
];

export function parseStage(text) {
  const spec = { lights: 0, speed: null, key: [1, 1, 1] };
  for (const line of text.split(/\r?\n/)) {
    const [kind, ...fields] = line.trim().split(/\s+/);
    if (!kind || kind.startsWith('#')) continue;
    if (kind === 'view' && !spec.view && fields.length === 4) {
      const [yaw,pitch,zoom,light] = fields.map(Number);
      assert([yaw,pitch,zoom,light].every(Number.isFinite));
      spec.view = {yaw, pitch, zoom, light};
    } else if (kind === 'point' && fields.length === 8) spec.lights++;
    else if (kind === 'shadow' && fields.length === 8) {
      spec.shadow = (spec.shadow ?? 0)+1;
      spec.lights++;
    }
    else if (kind === 'rig-surface' && spec.surfaceDraw == null && fields.length === 1) {
      assert(/^\d+$/.test(fields[0]) && Number(fields[0]) <= 2147483647);
      spec.surfaceDraw = Number(fields[0]);
    }
    else if (kind === 'rig-stamp' && !spec.stamp && fields.length === 15) {
      spec.stamp = fields.map(Number);
      assert(spec.stamp.every(Number.isFinite), 'Invalid rig-stamp');
    }
    else if (kind === 'rig-origin' && !spec.rigOrigin && fields.length === 3) {
      spec.rigOrigin = fields.map(Number);
      assert(spec.rigOrigin.every(x => Number.isFinite(x) && Math.abs(x) <= 10000));
    }
    else if (kind === 'fx' && !spec.fx && fields.length === 6) {
      spec.fx = fields.map(Number);
      assert(spec.fx.every(Number.isFinite));
    }
    else if ((kind === 'move' || kind === 'cut') && fields.length === 7) {
      const keys = spec.shots ??= [];
      const frame = Number(fields[0]);
      const xyz = fields.slice(1).map(v => Math.fround(Number(v)));
      assert(keys.length < 256 && /^\d+$/.test(fields[0]) && frame <= 108000);
      assert(keys.length ? frame > keys.at(-1).frame : frame === 0 && kind === 'cut');
      assert(xyz.every(v => Number.isFinite(v) && Math.abs(v) <= 10000));
      keys.push({ frame, cut: kind === 'cut', xyz });
    }
    else if (kind === 'spin' && fields.length === 2) {
      spec.speed = +fields[1];
      assert(Number.isFinite(spec.speed));
    } else if (kind === 'key' && fields.length === 3) {
      spec.key = fields.map(Number);
      assert(spec.key.every(Number.isFinite));
    } else throw Error('Unsupported or repeated stage record ' + kind);
  }
  assert(!spec.stamp || spec.surfaceDraw != null, 'rig-stamp requires rig-surface');
  assert(spec.view, 'Stage requires a view');
  return spec;
}
export function path(count, route, custom, stage = null) {
  // 60 Hz. A fixed key allows history to accumulate while the camera turns.
  // A separate sweep first illuminates the right side, then reverses direction.
  if (route === 'take') {
    assert(!custom && stage?.shots && count <= 2 * stage.shots.at(-1).frame + 1,
      'Use an authored stage with enough camera frames, without --poses');
    return Array.from({ length: count }, (_, tick) => ({ tick, ...stage.view, take: true, cut: false }));
  }
  if (custom) assert(custom.length >= count, 'Custom schedule too short');
  return Array.from({ length: count }, (_, i) => {
    const a = i * Math.PI / 180;
    const base = stage?.view;
    const pose = custom?.[i] ?? (base ? {
      tick: i,
      yaw: base.yaw + .047 * Math.sin(a),
      pitch: base.pitch + .013 * Math.sin(2 * a),
      zoom: base.zoom * (1 + .017 * (1 - Math.cos(a))),
      light: base.light + (route === 'light' ? .35 * Math.sin(a) : 0),
    } : {
      tick: i, yaw: .3 + .66 * Math.sin(a), pitch: .17 + .13 * Math.sin(2 * a),
      zoom: 1.1 + .25 * (1 - Math.cos(a)), light: .68 + (route === 'light' ? 1.25 * Math.sin(a) : 0),
    });
    assert(Number.isInteger(pose.tick) && pose.tick >= 0 && pose.tick <= 24000);
    assert([pose.yaw, pose.pitch, pose.zoom, pose.light].every(Number.isFinite));
    assert(Math.abs(pose.pitch) <= 1.53 && pose.zoom >= .1 && pose.zoom <= 20);
    const { tick, yaw, pitch, zoom, light } = pose;
    return { tick, yaw, pitch, zoom, light, cut: Boolean(pose.cut) };
  });
}
export function checkFrame(row, request, look, samples, timing, stage = null) {
  const view = row.view;
  assert.equal(view.width, width);
  assert.equal(view.height, height);
  assert.equal(view.samples, samples);
  assert.equal(view.photometric, samples === 4);
  assert.equal(view.shadowResolution, 2048);
  assert(close(view.seconds, request.tick / 60), 'Wrong presentation time');
  const temporal = expectsTemporal(look);
  assert.equal(view.temporal, temporal);
  assert.equal(view.jitter, temporal);
  if (stage) assert.equal(view.recenter, temporal, 'Stage reconstruction mode did not follow Studio');
  assert(temporal ? view.feedback > 0 : view.feedback === 0, 'Wrong temporal feedback');
  assert.equal(view.filmic, look.filmic);
  assert.equal(view.debug, look.debug);
  for (const key of ['temperature', 'contrast', 'saturation', 'bloom'])
    assert(close(view[key], look[key]), 'Wrong submitted finish field ' + key);
  const x = request.yaw, y = request.pitch, a = request.light + .80;
  let forward = [-Math.sin(x) * Math.cos(y), -Math.sin(y), -Math.cos(x) * Math.cos(y)];
  assert.equal(view.take ?? false, Boolean(request.take), 'Wrong camera mode');
  if (request.take) {
    // Independent evaluation of the submitted pose. Never request a manual history reset here.
    const frame = request.tick * .5;
    const k = stage.shots.findLastIndex(key => key.frame <= frame);
    const start = stage.shots[k], end = stage.shots[k + 1];
    let pose = start.xyz;
    if (end && !end.cut) {
      const u = (frame - start.frame) / (end.frame - start.frame);
      const blend = 3 * u ** 2 - 2 * u ** 3;
      pose = pose.map((p, i) => p * (1 - blend) + end.xyz[i] * blend);
    }
    const eye = pose.slice(0, 3);
    const delta = pose.slice(3).map((v, i) => v - eye[i]);
    forward = delta.map(v => v / Math.hypot(...delta));
    assert(eye.every((v, i) => close(Math.fround(v), view.eye[i])), 'Wrong take eye');
    if (temporal && start.cut && start.frame === frame)
      assert(view.historyReset, 'Camera cut reused history');
  }
  const direction = [Math.sin(a) * Math.cos(.56), Math.sin(.56), Math.cos(a) * Math.cos(.56)];
  assert(forward.every((v, i) => close(v, view.forward[i])), 'Camera did not take requested route');
  assert(direction.every((v, i) => close(v, view.direction[i])), 'Light did not take requested route');
  const fov = look.studio && look.focal ?
    2 * Math.atan((look.sensor ?? 24) / (2 * look.focal)) : 42 * Math.PI / 180;
  assert(close(view.fovY, fov), 'Wrong focal length');
  assert(close(view.exposure, 2 ** (look.ev ?? 0)), 'Wrong exposure');
  assert(view.eye.length === 3 && view.eye.every(Number.isFinite) && view.fovY > 0 && view.exposure > 0);
  if (view.center && !request.take) {
    const dist = view.radius / Math.sin(fov * .5) * 1.22 / request.zoom;
    const eye = view.center.map((v, i) => v - forward[i] * dist);
    assert(eye.every((v, i) => Math.abs(v - view.eye[i]) < 0.00004 * Math.max(1, dist)), 'Wrong orbit position or zoom');
  }
  if ('stage' in view || stage) assert.equal(view.stage, Boolean(stage), 'Stage loading mismatch');
  if (stage) {
    assert.equal(view.lights, stage.lights, 'Pipeline light list ignored stage');
    assert(stage.key.every((v, i) => close(v, view.key[i])), 'Key did not match stage');
    if (stage.shadow) {
      assert.equal(view.shadowCount, stage.shadow, 'Missing shadow light assignment');
      assert(view.pages > 0 && view.fallbacks===0, 'Shadow coverage failed '+JSON.stringify(view));
    }
    if (stage.fx) {
      assert.equal(view.moteVertices,1024, 'Missing dynamic upload source');
      assert(stage.fx.every((v,i)=>close(v,view.fx?.[i])), 'Effects are not at requested positions');
    }
    if (stage.speed !== null) {
      const angle = stage.speed * request.tick / 60 * Math.PI / 180;
      assert([Math.cos(angle), Math.sin(angle), 0].every((v,i) =>
        Math.abs(v - view.rotorX?.[i]) < 0.00004 + Math.abs(angle) * 2e-7), 'Animated transform off schedule');
    }
  }
  // Validate per-frame rig containment metadata when present (P2.4).
  // Legacy saved rig reports without these fields remain readable, and legitimate
  // out-of-bounds controls are allowed at capture time (audited by rig-bounds.mjs).
  if ('rigVertices' in view)
    assert(Number.isSafeInteger(view.rigVertices) && view.rigVertices > 0, 'Invalid rigVertices');
  if ('rigTime' in view)
    assert(Number.isFinite(view.rigTime) && view.rigTime >= 0, 'Invalid rigTime');
  if (rigContainmentKeys.some(k => k in view)) {
    for (const k of rigContainmentKeys)
      assert(k in view, 'Incomplete rig containment metadata: missing ' + k);
    assert(Number.isInteger(view.rigClip) && view.rigClip >= -1, 'Invalid rigClip');
    assert(isVec3(view.rigMinimum) && isVec3(view.rigMaximum), 'Invalid rig bounds');
    assert(view.rigMinimum.every((v, i) => v <= view.rigMaximum[i]), 'Inverted rig bounds');
    assert(isVec3(view.modelMinimum) && isVec3(view.modelMaximum), 'Invalid model bounds');
    assert(view.modelMinimum.every((v, i) => v <= view.modelMaximum[i]), 'Inverted model bounds');
    assert(isVec3(view.shadowCenter), 'Invalid shadowCenter');
    assert(Number.isFinite(view.shadowExtent) && view.shadowExtent > 0, 'Invalid shadowExtent');
  }
  assert(Number.isFinite(row.cpuMs) && row.cpuMs >= 0 && row.wallMs >= row.cpuMs && Number.isFinite(row.wallMs));
  if (timing) {
    for (const k of ['lightMs', 'sceneMs', 'resolveMs', 'gpuMs']) assert(Number.isFinite(row[k]) && row[k] >= 0);
    assert(row.gpuMs > 0 && row.gpuMs + 1e-5 >= row.lightMs + row.sceneMs + row.resolveMs);
    assert(Number.isSafeInteger(row.videoBytes) && row.videoBytes > 0);
  } else assert(!('gpuMs' in row), 'Uninstrumented control unexpectedly supplied GPU times');
}
// A grey single-level texture, background or alpha edge cannot prove mip inspection.
export function checkMipPalette(rgba) {
  assert.equal(rgba.length, width * height * 4);
  let count = 0;
  for (let i = 0; i < rgba.length && count < 100; i += 4) {
    const r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
    if ((g === 255 && (r === 0 || b === 0)) || (r === 255 && (g === 0 || b === 0))) ++count;
  }
  assert.equal(count, 100, 'Choose a visible surface with an albedo mip chain');
}

export function checkNormals(rgba, center) {
  assert.equal(rgba.length, width * height * 4);
  // A transparent blend or an MSAA edge may have a shorter vector. Require
  // a patch of opaque surfaces and refuse an all-black or neutral output.
  let unit = 0;
  for (let i = 0; i < rgba.length && unit < 100; i += 4) {
    const x = rgba[i] / 127.5 - 1, y = rgba[i + 1] / 127.5 - 1, z = rgba[i + 2] / 127.5 - 1;
    if (Math.abs(x * x + y * y + z * z - 1) <= 0.016) ++unit;
  }
  assert.equal(unit, 100, 'Expected 100 opaque unit normals in the proof frame');
  if (!center) return;
  for (let y = -1; y <= 1; ++y) {
    for (let x = -1; x <= 1; ++x) {
      const i = ((Math.floor(height / 2) + y) * width + Math.floor(width / 2) + x) * 4;
      for (let k = 0; k < 3; ++k)
        assert(Math.abs(rgba[i + k] - (center[k] + 1) * 127.5) <= 1,
          'Incorrect world normal at the centre of the proof frame');
    }
  }
}

export function pixels(a, b) {
  assert.equal(a.length, b.length);
  assert.equal(a.length, width * height * 4);
  let changed = 0, max = 0, alpha = 0, total = 0;
  for (let i = 0; i < a.length; i += 4) {
    let peak = 0;
    for (let j = i; j < i + 3; j++) {
      const diff = Math.abs(a[j] - b[j]);
      total += diff;
      peak = Math.max(peak, diff);
    }
    max = Math.max(max, peak);
    if (peak) changed++;
    if (a[i + 3] !== b[i + 3]) alpha++;
  }
  return { changed, max, alpha, mean: total / (width * height * 3) };
}
export function summary(rows) {
  assert(rows.length > 0);
  const report = {};
  for (const k of ['gpuMs', 'cpuMs', 'wallMs', 'lightMs', 'sceneMs', 'resolveMs', 'videoBytes']) {
    if (!(k in rows[0])) continue;
    const numbers = rows.map(r => r[k]).sort((a, b) => a - b);
    assert(numbers.every(n => Number.isFinite(n) && n >= 0));
    const at = p => numbers[Math.ceil(p * numbers.length) - 1];
    report[k] = { p50: at(.5), p95: at(.95), p99: at(.99), max: at(1) };
  }
  return report;
}
export function budgets(stats) {
  if (!stats.gpuMs) return null;
  const failures = [];
  if (stats.gpuMs.p95 > 16.67) failures.push('gpu p95');
  if (stats.gpuMs.p99 >= 20) failures.push('gpu p99');
  if (stats.cpuMs.p95 > 4) failures.push('CPU p95');
  if (stats.cpuMs.p99 > 8) failures.push('CPU p99');
  if (stats.videoBytes.max >= 1024 ** 3) failures.push('payload');
  return failures;
}
