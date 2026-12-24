// SPDX-License-Identifier: MIT
// Ambient occlusion drawn by kit-check --occlusion (occlusion.hpp), measured against the
// frozen criteria of docs/ambient-occlusion.md and the CPU reference of
// engine/device/ambient-occlusion.hpp over the same analytic depth.
// Run through check.mjs:
//   node check.mjs --occlusion <capture directory from kit-check --occlusion>
//   node check.mjs --occlusion --web <player folder> <new directory>
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

// Frozen before the first hardware run. Report a failure; never widen one after it.
const OPEN = 0.99; // Least visibility on an open plane, viewed from 90 down to 5 degrees.
const CREASE_MAE = 0.05; // Mean error against the CPU reference within the radius of a 90 degree crease.
const MONOTONIC = 0.01; // A band nearer the crease may be at most this much brighter than the next.
const HALO_CODES = 2; // Darkening of the far wall beside the thin post, in 8-bit codes.
const FLICKER_CODES = 1; // Standard deviation of a pixel over frames 30 to 119 of a still view.
const GHOST_CODES = 2; // Extra darkening while panning, beyond the settled view at that frame.
// How the measurements are taken, also fixed before the first run.
const FLICKER_FROM = 30;
// Pixels whose standard deviation without occlusion exceeds this in any channel are edges.
// Changed after the first run from the green channel alone: the green card matched the grey wall there.
const STILL_EDGE = 0.5;
const BAND = 0.05; // Metres of distance to the crease per monotonic band.
const POST_COLUMNS = [464, 497]; // The post's silhouette at 960 x 540, widened by 2 pixels each side.
const WALL_ROWS = 250; // Rows above this see only the far wall.
// The pan leaves out pixels whose colour without occlusion moved more than this against the
// settled view: they are edges that moved, not occlusion. Added after the first run, with the
// sideways move, as were side strips of 160 pixels (fix round 1: the horizon's reach, below).
const PAN_MOVED = 2;
const VARIANT_DARKER = 1000; // Pixels at least 3 codes darker with occlusion on, in each variant.
const WIDTH = 960, HEIGHT = 540;
// Checks that fail their frozen limit and are parked (docs/roadmap.md#parked-issues), with the
// figure recorded there for that card. Each is reported against its record and
// its limit. Report gains too, even when they still miss the limit. A -centre
// step shares the record of the step it repeats.
// One record per card, since the noise falls a little differently on each: pixels over the limit, then
// the worst. d3d12 and web come from an RTX 4090, apple from an M5 in the browser. Other cards use web.
// The pan, and the roll and roll-pan at light points, were raised once by the owner's decision, when outlines
// got smooth without temporal scaling (docs/progress.md, "Smooth the outlines at Low").
const FLICKER = `0 pixels over ${FLICKER_CODES} code`, GHOST = `0 pixels over ${GHOST_CODES} codes`;
const PAN = 'S2 · Ambient occlusion in a pan', TRAIL = 'S2 · Ambient occlusion trails a moving occluder';
const PARKED = {
  still: { entry: PAN, limit: FLICKER, d3d12: [1, 1.128], web: [1, 1.128], apple: [1, 1.043] },
  pan: { entry: PAN, limit: GHOST, d3d12: [561, 7], web: [562, 7], apple: [565, 7] },
  roll: { entry: TRAIL, limit: GHOST, d3d12: [12196, 26], web: [12196, 26], apple: [12167, 26] },
  'roll-pan': { entry: TRAIL, limit: GHOST, d3d12: [11895, 20], web: [11895, 20], apple: [11907, 14] },
};
// Light points keep no history, so they have records of their own.
const PARKED_POINTS = {
  still: { entry: PAN, limit: FLICKER, d3d12: [43, 2.974], web: [43, 2.974], apple: [46, 2.993] },
  pan: { entry: PAN, limit: GHOST, d3d12: [98, 8], web: [101, 8], apple: [102, 8] },
  roll: { entry: TRAIL, limit: GHOST, d3d12: [164, 7], web: [167, 7], apple: [154, 6] },
  'roll-pan': { entry: TRAIL, limit: GHOST, d3d12: [101, 4], web: [103, 4], apple: [91, 4] },
};

const read = (dir, name) => {
  const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  assert.deepEqual([png.width, png.height], [WIDTH, HEIGHT], name);
  return png.data;
};
// Measurement::exposed keeps the upper three bytes of the float, most significant in red.
const exposed = (data) => {
  const out = new Float32Array(WIDTH * HEIGHT), word = new DataView(new ArrayBuffer(4));
  for (let i = 0; i < out.length; ++i) {
    word.setUint32(0, (data[4 * i] << 24 | data[4 * i + 1] << 16 | data[4 * i + 2] << 8) >>> 0);
    out[i] = word.getFloat32(0);
  }
  return out;
};
// Jimenez et al. 2016, equation 10, as ambient-occlusion.hpp multiBounce, and its inverse.
const bounce = (v, albedo) => {
  const a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
  return Math.min(1, Math.max(v, ((v * a + b) * v + c) * v));
};
const unbounce = (scale, albedo) => {
  let lo = 0, hi = 1;
  for (let i = 0; i < 40; ++i) {
    const mid = (lo + hi) / 2;
    if (bounce(mid, albedo) < scale) lo = mid; else hi = mid;
  }
  return (lo + hi) / 2;
};

// Grades one technique. technique: '' for every pixel with its history, 'points-' for light points.
// Both share the frames without occlusion.
function grade(dir, meta, technique) {
  const { albedo, radius } = meta;
  const points = technique === 'points-';
  const drawn = (name) => read(dir, technique + name);
  const recordFor = (name) => {
    const row = (points ? PARKED_POINTS : PARKED)[name.replace('-centre', '')];
    if (!row) return row;
    const [pixels, worst] = row[meta.backend !== 'webgpu' ? 'd3d12' : meta.vendor === 'apple' ? 'apple' : 'web'];
    return { ...row, pixels, worst };
  };
  const failures = [], parked = [], results = {};
  // A parked check passes its figure as well: the pixels over the limit and the worst.
  const fail = (text, check, pixels, worst) => {
    const record = check && recordFor(check);
    if (!record) return failures.push(text);
    parked.push({ check, pixels, worst, record, regressed: pixels > record.pixels || worst > record.worst + 0.001 });
  };
  // Visibility per pixel from the exposed ratio of a step with and without occlusion.
  const visibility = (name) => {
    const on = exposed(drawn(`${name}-on`)), off = exposed(read(dir, `${name}-off`));
    return Float32Array.from(on, (v, i) => (off[i] > 0 ? unbounce(Math.min(1, v / off[i]), albedo) : NaN));
  };

  // 1. An open plane, down to grazing.
  for (const angle of [90, 45, 15, 5]) {
    const v = visibility(`open-${angle}`);
    let least = 1, below = 0, counted = 0;
    for (const x of v) {
      if (Number.isNaN(x)) continue;
      ++counted;
      least = Math.min(least, x);
      if (x < OPEN) ++below;
    }
    results[`open-${angle}`] = { pixels: counted, least: +least.toFixed(4), below };
    if (counted < 1000 || below) fail(`open-${angle}: ${below} of ${counted} pixels below ${OPEN}, least ${least.toFixed(4)}`);
  }

  // 2. The crease against the CPU reference, perspective, orthographic and four samples.
  for (const [name, reference] of [['crease', meta.crease], ['ortho', meta.ortho], ['crease-4x', meta.crease]]) {
    const v = visibility(name);
    let error = 0, count = 0, worst = 0;
    const bands = [];
    for (const [x, y, expected, gap] of reference) {
      const got = v[y * WIDTH + x];
      if (Number.isNaN(got)) continue;
      const band = Math.floor(gap / BAND);
      (bands[band] ??= []).push(got);
      if (gap > radius) continue;
      error += Math.abs(got - expected);
      worst = Math.max(worst, Math.abs(got - expected));
      ++count;
    }
    const mae = error / count;
    const means = bands.map((b) => (b ? b.reduce((s, x) => s + x, 0) / b.length : NaN));
    let rise = 0;
    for (let i = 1; i < means.length; ++i)
      if (!Number.isNaN(means[i]) && !Number.isNaN(means[i - 1])) rise = Math.max(rise, means[i - 1] - means[i]);
    results[name] = { pixels: count, mae: +mae.toFixed(4), worst: +worst.toFixed(4), bands: means.map((m) => +m.toFixed(3)),
                      rise: +rise.toFixed(4) };
    if (!(count > 50) || !(mae <= CREASE_MAE)) fail(`${name}: mean error ${mae.toFixed(4)} over ${count} pixels`);
    if (rise > MONOTONIC) fail(`${name}: a band nearer the crease is ${rise.toFixed(4)} brighter`);
  }

  // 3. No dark halo on the far wall beside the thin post.
  {
    const on = drawn('post-on'), off = read(dir, 'post-off');
    let worst = 0, count = 0;
    for (let y = 0; y < WALL_ROWS; ++y)
      for (let x = 0; x < WIDTH; ++x) {
        if (x >= POST_COLUMNS[0] && x <= POST_COLUMNS[1]) continue;
        const i = 4 * (y * WIDTH + x);
        const darker = Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]);
        worst = Math.max(worst, darker);
        if (darker > HALO_CODES) ++count;
      }
    results.post = { worst, pixels: count };
    if (count) fail(`post: ${count} wall pixels more than ${HALO_CODES} codes darker, worst ${worst}`);
  }

  // 4. Direct light alone is untouched.
  {
    const on = drawn('direct-on'), off = read(dir, 'direct-off');
    let count = 0;
    for (let i = 0; i < on.length; ++i) if (on[i] !== off[i]) ++count;
    let lit = 0;
    for (let i = 0; i < on.length; i += 4) if (on[i + 1] > 10) ++lit;
    results.direct = { differing: count, lit };
    if (count || lit < 10000) fail(`direct: ${count} bytes differ with ${lit} lit pixels`);
  }

  // 5. A still view does not flicker, with a fixed effects.center and with one following the player.
  // The largest standard deviation of the three channels.
  const deviation = (name, frame = (f) => read(dir, `${name}-${f}`)) => {
    const sum = new Float64Array(3 * WIDTH * HEIGHT), squares = new Float64Array(3 * WIDTH * HEIGHT);
    const n = 120 - FLICKER_FROM;
    for (let f = FLICKER_FROM; f < 120; ++f) {
      const data = frame(f);
      for (let i = 0; i < sum.length; ++i) {
        const c = data[4 * Math.floor(i / 3) + (i % 3)];
        sum[i] += c;
        squares[i] += c * c;
      }
    }
    const out = new Float64Array(WIDTH * HEIGHT);
    for (let i = 0; i < sum.length; ++i)
      out[Math.floor(i / 3)] = Math.max(out[Math.floor(i / 3)], Math.sqrt(Math.max(0, squares[i] / n - (sum[i] / n) ** 2)));
    return out;
  };
  for (const run of points ? ['still'] : ['still', 'still-centre']) {
    const on = deviation(`${run}-on`, (f) => drawn(`${run}-on-${f}`)), off = deviation(`${run}-off`);
    let worst = 0, count = 0, measured = 0;
    for (let i = 0; i < on.length; ++i) {
      if (off[i] > STILL_EDGE) continue;
      ++measured;
      worst = Math.max(worst, on[i]);
      if (on[i] > FLICKER_CODES) ++count;
    }
    results[run] = { measured, worst: +worst.toFixed(3), above: count };
    if (count) fail(`${run}: ${count} of ${measured} pixels deviate more than ${FLICKER_CODES} code, worst ${worst.toFixed(3)}`,
                    run, count, worst);
  }

  // 6. No trailing dark ghost while panning or while the ball rolls, against the same frame held
  // until it settles. The verdict leaves out a strip as wide as the farthest horizon sample
  // (a quarter of the height) at each side: there the settled view has lost occluders off the
  // screen. Earlier forms of the measure are reported beside it.
  const REACH = Math.round(0.25 * HEIGHT);
  const ghost = (moving, settled, border, moved) => {
    const ghosts = {};
    let total = 0, worst = 0;
    for (const at of [20, 40, 60, 80, 100, 119]) {
      const panOn = drawn(`${moving}-on-${at}`), panOff = read(dir, `${moving}-off-${at}`);
      const restOn = drawn(`${settled}-${at}-on`), restOff = read(dir, `${settled}-${at}-off`);
      let count = 0;
      for (let i = 1; i < panOn.length; i += 4) {
        const x = ((i - 1) / 4) % WIDTH;
        if (x < border || x >= WIDTH - border) continue;
        if (moved && [-1, 0, 1].some((c) => Math.abs(panOff[i + c] - restOff[i + c]) > PAN_MOVED)) continue;
        const extra = (panOff[i] - panOn[i]) - (restOff[i] - restOn[i]);
        worst = Math.max(worst, extra);
        if (extra > GHOST_CODES) ++count;
      }
      ghosts[at] = count;
      total += count;
    }
    return { total, worst, ghosts };
  };
  // The change of occlusion's darkening at one pixel from frame to frame, in green codes: noise
  // and flicker in motion. Pixels whose colour without occlusion moved more than PAN_MOVED are left out.
  const flicker = (moving) => {
    const changes = [];
    for (let f = 31; f < 120; ++f) {
      const on0 = drawn(`${moving}-on-${f - 1}`), off0 = read(dir, `${moving}-off-${f - 1}`);
      const on1 = drawn(`${moving}-on-${f}`), off1 = read(dir, `${moving}-off-${f}`);
      for (let i = 1; i < on1.length; i += 4 * 7) {
        const x = ((i - 1) / 4) % WIDTH;
        if (x < REACH || x >= WIDTH - REACH || Math.abs(off1[i] - off0[i]) > PAN_MOVED) continue;
        changes.push(Math.abs((off1[i] - on1[i]) - (off0[i] - on0[i])));
      }
    }
    changes.sort((a, b) => a - b);
    const mean = changes.reduce((s, x) => s + x, 0) / changes.length;
    return { samples: changes.length, mean: +mean.toFixed(3), p99: changes[Math.floor(0.99 * changes.length)],
             worst: changes.at(-1) };
  };
  for (const [moving, settled] of [['pan', 'settled'], ['pan-centre', 'settled-centre'], ['roll', 'rolled'],
                                   ['roll-centre', 'rolled-centre'], ['roll-pan', 'rolled-pan']]) {
    if (points && moving.endsWith('-centre')) continue; // Without a history there is nothing to keep.
    const verdict = ghost(moving, settled, REACH, true);
    results[moving] = {
      ghosts: verdict.ghosts, total: verdict.total, worst: verdict.worst,
      strips: (() => { const all = ghost(moving, settled, 0, true); return { total: all.total - verdict.total }; })(),
      asFirstCommitted: (({ total, worst }) => ({ total, worst }))(ghost(moving, settled, 160, true)),
      withoutStrips: (({ total, worst }) => ({ total, worst }))(ghost(moving, settled, 0, true)),
      withoutMovedExclusion: (({ total, worst }) => ({ total, worst }))(ghost(moving, settled, REACH, false)),
      flicker: flicker(moving),
    };
    if (verdict.total) fail(`${moving}: ${verdict.total} pixels darker than settled by more than ${GHOST_CODES} codes, worst ${verdict.worst}`,
                            moving, verdict.total, verdict.worst);
  }
  // A centre that follows the player keeps history: the -centre steps measure as the others.
  for (const name of points ? [] : ['still', 'pan', 'roll']) {
    const [a, b] = [results[name], results[`${name}-centre`]];
    const same = name === 'still' ? a.above === b.above && a.worst === b.worst : a.total === b.total && a.worst === b.worst;
    if (!same) fail(`${name}-centre: ${JSON.stringify(b)} against ${JSON.stringify(a)} with a fixed centre`);
  }

  // 7. Every other supported path darkens the crease and never brightens.
  const darkening = (onName, offName) => {
    const on = drawn(onName), off = read(dir, offName);
    let darker = 0, brighter = 0;
    for (let i = 0; i < on.length; i += 4) {
      const d = Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]);
      const b = Math.max(on[i] - off[i], on[i + 1] - off[i + 1], on[i + 2] - off[i + 2]);
      if (d >= 3) ++darker;
      if (b > 1) ++brighter;
    }
    return { darker, brighter };
  };
  for (const name of ['variant-4x', 'variant-atmosphere', 'variant-cascades', 'variant-target', 'variant-shaders',
                      'variant-fog']) {
    const { darker, brighter } = (results[name] = darkening(`${name}-on`, `${name}-off`));
    if (darker < VARIANT_DARKER || brighter) fail(`${name}: ${darker} pixels darker, ${brighter} brighter`);
  }
  for (const name of ['tier-low', 'tier-high']) {
    const { darker, brighter } = (results[name] = darkening(`${name}-on`, 'variant-shaders-off'));
    if (darker < VARIANT_DARKER || brighter) fail(`${name}: ${darker} pixels darker, ${brighter} brighter`);
  }

  // 7b. Layered terrain is drawn without darkening: its pixels (the green layer, which nothing else
  // in the view is) are identical with occlusion on and off, while the wall and the ball beside it
  // are darkened as in the variants.
  {
    const on = drawn('layered-on'), off = read(dir, 'layered-off');
    let ground = 0, changed = 0, darker = 0, brighter = 0;
    for (let i = 0; i < on.length; i += 4) {
      const green = off[i + 1] > off[i] + 20 && off[i + 1] > off[i + 2] + 20;
      const differs = on[i] !== off[i] || on[i + 1] !== off[i + 1] || on[i + 2] !== off[i + 2];
      if (green) { ++ground; if (differs) ++changed; continue; }
      if (Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]) >= 3) ++darker;
      if (Math.max(on[i] - off[i], on[i + 1] - off[i + 1], on[i + 2] - off[i + 2]) > 1) ++brighter;
    }
    results.layered = { ground, changed, darker, brighter };
    if (ground < 10000 || changed || darker < VARIANT_DARKER || brighter)
      fail(`layered: ${changed} of ${ground} ground pixels changed, ${darker} other pixels darker, ${brighter} brighter`);
  }

  // 8. Refusals name both settings.
  if (!points) {
    const refusals = JSON.parse(readFileSync(join(dir, 'refused.json'), 'utf8'));
    const pair = (other) => ['Quality::ambientOcclusion', other];
    const wanted = {
      alternateRaster: pair('Quality::alternateRaster'), differentialMotion: pair('Quality::differentialMotion'),
      tracing: pair('Tracing::automatic'), jointFiltering: pair('Quality::jointFiltering'),
      materialMaps: pair('Quality::materialMaps'), sampleCutouts: pair('Quality::sampleCutouts'),
      separateCoverage: pair('Quality::separateCoverage'), directionalRefinement: pair('Quality::directionalRefinement'),
      pageFilter: pair('PageFilter::compact'), photometric: pair('Quality::photometric'),
      effects: ['Effects::ambientOcclusion', 'Quality::ambientOcclusion'],
    };
    // A build without material maps (the browser player) refuses them before occlusion is asked.
    const unbuilt = { materialMaps: 'Build with ENGINE_MATERIAL_MAPS' };
    for (const { case: name, message } of refusals)
      if (!wanted[name].every((word) => message.includes(word)) && !(unbuilt[name] && message.includes(unbuilt[name])))
        fail(`refused ${name}: "${message}"`);
    results.refused = refusals.length;
    if (refusals.length !== Object.keys(wanted).length) fail(`refused: ${refusals.length} cases`);
  }

  // 9. A real cut shows no occlusion on its own frame and occlusion again on the next. Light points
  // have no history to lose: the frame of the cut is the same as the one after it.
  {
    const differing = (a, b) => {
      let n = 0;
      for (let i = 0; i < a.length; ++i) if (a[i] !== b[i]) ++n;
      return n;
    };
    results.cuts = {};
    for (const cut of ['teleport', 'turn', 'flag', 'reset', 'resize', 'target']) {
      const reference = cut === 'target' ? 'variant-target-off' : 'cut-off';
      const atCut = differing(drawn(`cut-${cut}-3`), points ? drawn(`cut-${cut}-4`) : read(dir, reference));
      const after = darkening(`cut-${cut}-4`, reference);
      results.cuts[cut] = { atCut, after: after.darker };
      if (atCut || after.darker < VARIANT_DARKER || after.brighter)
        fail(`cut-${cut}: ${atCut} bytes differ from ${points ? 'the next frame' : 'no occlusion'} at the cut, ${after.darker} pixels darker after it`);
    }
  }

  // 10. Four samples: no light outline where the ball meets the floor. In the middle 60% of the
  // ball's columns, the pixels at its lower rim, where 4 x samples mix the ball and the floor,
  // are no lighter than both the ball 2 pixels up and the floor 2 pixels down. Without
  // occlusion a mixed pixel lies between the two.
  const OUTLINE_CODES = 2;
  for (const [name, bareName] of [['contact', 'bare-off'], ['contact-4x', 'bare-4x-off']]) {
    const on = drawn(`${name}-on`), off = read(dir, `${name}-off`), bare = read(dir, bareName);
    const ball = new Uint8Array(WIDTH * HEIGHT);
    for (let p = 0; p < ball.length; ++p)
      if ([0, 1, 2].some((c) => Math.abs(off[4 * p + c] - bare[4 * p + c]) > 2)) ball[p] = 1;
    let left = WIDTH, right = 0;
    for (let p = 0; p < ball.length; ++p)
      if (ball[p]) { left = Math.min(left, p % WIDTH); right = Math.max(right, p % WIDTH); }
    const margin = Math.round(0.2 * (right - left));
    const green = (image, x, y) => image[4 * (y * WIDTH + x) + 1];
    let outline = 0, worst = 0, measured = 0;
    for (let x = left + margin; x <= right - margin; ++x) {
      let rim = -1;
      for (let y = HEIGHT - 8; y > 0; --y)
        if (ball[y * WIDTH + x]) { rim = y; break; }
      if (rim < 4) continue;
      for (const y of [rim - 1, rim, rim + 1]) {
        ++measured;
        const lighter = green(on, x, y) - Math.max(green(on, x, y - 2), green(on, x, y + 2));
        worst = Math.max(worst, lighter);
        if (lighter > OUTLINE_CODES) ++outline;
      }
    }
    results[name] = { measured, outline, worst };
    if (!(measured > 50) || outline) fail(`${name}: ${outline} of ${measured} pixels at the ball's lower rim lighter than the ball and the floor beside them, worst ${worst}`);
  }

  // 11. Direct light stays the same at 4 x and with a local light.
  for (const name of ['direct-4x', 'direct-local']) {
    const on = drawn(`${name}-on`), off = read(dir, `${name}-off`);
    let count = 0, lit = 0;
    for (let i = 0; i < on.length; ++i) if (on[i] !== off[i]) ++count;
    for (let i = 0; i < on.length; i += 4) if (on[i + 1] > 10) ++lit;
    results[name] = { differing: count, lit };
    if (count || lit < 2000) fail(`${name}: ${count} bytes differ with ${lit} lit pixels`);
  }

  // 12. A surface moved by its vertex function, or bent by the pipeline, is occluded where it
  // is drawn: like the same shape placed there, and unlike the shape where it was.
  const SHAPE_PIXELS = 20; // Pixels more than 2 codes apart outside the moved shape.
  const apart = (a, b, aOff, bOff, of = drawn) => {
    const [x, y] = [a, b].map(of), [xo, yo] = [aOff, bOff].map((n) => read(dir, n));
    let n = 0;
    for (let i = 0; i < x.length; i += 4) {
      if ([0, 1, 2].some((c) => Math.abs(xo[i + c] - yo[i + c]) > 2)) continue; // The shape itself.
      if ([0, 1, 2].some((c) => Math.abs(x[i + c] - y[i + c]) > 2)) ++n;
    }
    return n;
  };
  for (const at of ['', '-4x']) {
    const same = apart(`displaced${at}-on`, `placed${at}-on`, `displaced${at}-off`, `placed${at}-off`);
    const contact = darkening(`placed${at}-on`, `placed${at}-off`).darker;
    results[`displaced${at}`] = { apart: same, contact };
    if (same > SHAPE_PIXELS || contact < 300) fail(`displaced${at}: ${same} pixels apart from the placed box, ${contact} darker`);
  }
  // The controls: the shape where it was before moving, and the stalk left straight, must differ.
  const CONTROL_PIXELS = 1000;
  results.raised = { apart: apart('displaced-on', 'raised-on', 'displaced-off', 'raised-off') };
  if (results.raised.apart < CONTROL_PIXELS) fail(`raised: only ${results.raised.apart} pixels apart from the displaced box`);
  {
    // Direct3D draws a bend at every pixel (see Check::canPoint), so its picture is that of the other
    // technique to the bit. Then the CPU bend and the straight stalk are taken from there as well.
    const atPixels = points && drawn('bend-on').equals(read(dir, 'bend-on'));
    const like = (name) => (atPixels ? read(dir, name) : drawn(name));
    const same = apart('bend-on', 'bend-cpu-on', 'bend-off', 'bend-cpu-off', like);
    const { darker, brighter } = darkening('bend-on', 'bend-off');
    results.bend = { apart: same, darker, brighter, atPixels, straight: apart('bend-on', 'straight-on', 'bend-off', 'straight-off', like) };
    if (same > SHAPE_PIXELS || darker < 300 || brighter || results.bend.straight < CONTROL_PIXELS)
      fail(`bend: ${same} pixels apart from the CPU bend, ${darker} darker, ${brighter} brighter, ${results.bend.straight} from the straight stalk`);
  }

  // Every parked check, failing or not, against its record and its frozen limit.
  const report = [];
  for (const check of ['still', 'still-centre', 'pan', 'pan-centre', 'roll', 'roll-centre', 'roll-pan']) {
    const record = recordFor(check);
    if (!record || (points && check.endsWith('-centre'))) continue;
    const found = parked.find((p) => p.check === check);
    const figure = found ? `${found.pixels} worst ${+found.worst.toFixed(3)}` : 'within the limit: unpark it';
    const status = !found ? 'passes' : found.regressed ? 'REGRESSED' :
      found.pixels < record.pixels || found.worst < record.worst - 0.001 ? 'improved, still parked' : 'at its record';
    report.push(`  ${check}: ${figure}; recorded ${record.pixels} worst ${record.worst}; frozen limit ${record.limit}; ${status} (${record.entry})`);
  }
  results.parked = report.map((line) => line.trim());
  return { results, report, parked, failures: failures.map((text) => technique + text) };
}

export function occlusion(dir) {
  const meta = JSON.parse(readFileSync(join(dir, 'occlusion.json'), 'utf8'));
  const pixels = grade(dir, meta, ''), points = grade(dir, meta, 'points-');
  const results = { ...pixels.results, points: points.results };
  writeFileSync(join(dir, 'occlusion-results.json'), JSON.stringify(results, null, 1));
  console.log(JSON.stringify(results));
  console.log(`occlusion: parked checks at every pixel\n${pixels.report.join('\n')}`);
  console.log(`occlusion: parked checks at light points\n${points.report.join('\n')}`);
  const failures = [...pixels.failures, ...points.failures], parked = [...pixels.parked, ...points.parked];
  const regressed = parked.filter((p) => p.regressed);
  if (failures.length || regressed.length)
    throw Error(`occlusion: ${failures.length} new failures, ${regressed.length} parked checks above their record\n` +
                failures.join('\n'));
  // A parked failure still blocks the claim it contradicts: the moving-object limits.
  if (parked.length)
    throw Error(`occlusion: no new failures; ${parked.length} parked checks fail their frozen limits at or below their records`);
  console.log('occlusion: every check passed, including the parked ones');
}

// The same steps in Chromium WebGPU, captured from the canvas.
export async function captureOcclusion(player, out, serve) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: WIDTH, height: HEIGHT }, deviceScaleFactor: 1 });
    await open(page, '?occlusion');
    const card = await page.evaluate(() => window.ready);
    console.log('occlusion', JSON.stringify(card));
    const meta = await page.evaluate(() => window.occlusionDescribe());
    writeFileSync(join(out, 'occlusion.json'), JSON.stringify({ ...meta, backend: 'webgpu', vendor: card.vendor }));
    const shot = async (name) => writeFileSync(join(out, `${name}.png`), await page.locator('#view').screenshot());
    for (const [index, step] of meta.steps.entries()) {
      if (step.kind === 5) { // refused
        await page.evaluate((s) => window.occlusionDraw(s, 0), index);
        writeFileSync(join(out, 'refused.json'), JSON.stringify(await page.evaluate(() => window.occlusionRefusals())));
        continue;
      }
      for (let frame = 0; frame < step.frames; ++frame) {
        await page.evaluate(([s, f]) => window.occlusionDraw(s, f), [index, frame]);
        if (step.kind === 3 || step.kind === 6) await shot(`${step.name}-${frame}`); // moving, cutting
      }
      if (step.kind !== 3 && step.kind !== 6) await shot(step.name);
    }
  } finally {
    await close();
  }
}
