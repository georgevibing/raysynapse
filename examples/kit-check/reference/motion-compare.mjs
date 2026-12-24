// Judge the motion comparison by the rules of docs/engineering/character-shading.md.
//   node motion-compare.mjs <folder of motion-scene.mjs> [name ...]
// Every renderer has a folder with <move>-<frame>.png and the pose held still, <move>-<frame>-<0..3>.png.
// Without names it reads ours, unreal and unreal-cascades. Every name that starts with `ours` is judged against the
// smallest number of the others.
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { join, resolve } from 'node:path';
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';
import { PNG } from 'pngjs';

const FIRST = 20, FRAMES = 120, STILLS = 4, RIM = 8, MOVES = ['orbit', 'turn', 'sun', 'away'], COVER = { '0.7 m': 0, '2 m': 54, '4 m': 90, '7 m': 119 };
const number = (i) => String(i).padStart(3, '0');
const linear = Float64Array.from({ length: 256 }, (_, i) => { const y = i / 255, d = y <= 0.04045 ? y / 12.92 : ((y + 0.055) / 1.055) ** 2.4; return d / Math.max(1 - d, 1e-3); });

function read(path) {
  const { data, width, height } = PNG.sync.read(readFileSync(path));
  return { data, width, height };
}
// The pose held still, in codes, three to a pixel.
function still(folder, move, i) {
  const sum = [];
  let size;
  for (let k = 0; k < STILLS; ++k) {
    const { data, width, height } = read(join(folder, `${move}-${number(i)}-${k}.png`));
    size = { width, height };
    if (!k) sum.push(new Float32Array(width * height * 3));
    for (let p = 0, q = 0; p < data.length; p += 4, q += 3) for (let c = 0; c < 3; ++c) sum[0][q + c] += data[p + c] / STILLS;
  }
  return { ...size, rgb: sum[0] };
}
// The pixels of the subject and a rim round it, where a trail would lie.
function subject({ width, height, rgb }) {
  const across = new Uint8Array(width * height), mask = new Uint8Array(width * height);
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x) {
      const q = (y * width + x) * 3;
      if (rgb[q] + rgb[q + 1] + rgb[q + 2] > 3) for (let k = Math.max(0, x - RIM); k <= Math.min(width - 1, x + RIM); ++k) across[y * width + k] = 1;
    }
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x)
      if (across[y * width + x]) for (let k = Math.max(0, y - RIM); k <= Math.min(height - 1, y + RIM); ++k) mask[k * width + x] = 1;
  return mask;
}
const worst = (counts, total) => { // Mean of the largest hundredth, from a histogram with steps of 1/16.
  let left = Math.max(1, Math.round(total / 100)), sum = 0;
  const all = left;
  for (let b = counts.length - 1; b >= 0 && left; --b) { const n = Math.min(left, counts[b]); sum += n * b / 16; left -= n; }
  return sum / all;
};
// Trail and flicker of one move. A pixel's distance is the mean of its three channels.
function judge(folder, move) {
  const trail = { sum: 0, count: 0, bins: new Float64Array(4097) }, flicker = { sum: 0, count: 0, bins: new Float64Array(8193) };
  const add = (to, value) => { to.sum += value; ++to.count; ++to.bins[Math.min(to.bins.length - 1, Math.round(value * 16))]; };
  const rows = [];
  let before, was;
  for (let i = FIRST - 1; i < FRAMES; ++i) {
    const calm = still(folder, move, i), { data } = read(join(folder, `${move}-${number(i)}.png`)), mask = subject(calm), off = new Float32Array(calm.rgb.length);
    for (let p = 0, q = 0; q < off.length; p += 4, q += 3) for (let c = 0; c < 3; ++c) off[q + c] = data[p + c] - calm.rgb[q + c];
    if (i >= FIRST) {
      let sum = 0, count = 0, change = 0;
      for (let k = 0, q = 0; k < mask.length; ++k, q += 3) {
        if (!mask[k] && !was[k]) continue;
        const far = (Math.abs(off[q]) + Math.abs(off[q + 1]) + Math.abs(off[q + 2])) / 3;
        const moved = (Math.abs(off[q] - before[q]) + Math.abs(off[q + 1] - before[q + 1]) + Math.abs(off[q + 2] - before[q + 2])) / 3;
        add(trail, far); add(flicker, moved);
        sum += far; change += moved; ++count;
      }
      rows.push([sum / count, change / count]);
    }
    before = off; was = mask;
  }
  return { trail: trail.sum / trail.count, trailWorst: worst(trail.bins, trail.count), flicker: flicker.sum / flicker.count, flickerWorst: worst(flicker.bins, flicker.count), rows };
}
// Area of the white hair in the moving frame over its area in the still, in linear light.
function cover(folder) {
  return Object.fromEntries(Object.entries(COVER).map(([name, i]) => {
    const area = (values, step) => { let sum = 0; for (let p = 0; p < values.length; p += step) sum += linear[Math.round(values[p])]; return sum; };
    return [name, area(read(join(folder, `cover-${number(i)}.png`)).data, 4) / area(still(folder, 'cover', i).rgb, 3)];
  }));
}

if (!isMainThread) {
  const { folder, move } = workerData;
  parentPort.postMessage(move === 'cover' ? cover(folder) : judge(folder, move));
} else {
  const scene = resolve(process.argv[2] ?? ''), names = process.argv.slice(3).length ? process.argv.slice(3) : ['ours', 'unreal', 'unreal-cascades'], found = {};
  if (!process.argv[2]) throw Error('Usage: node motion-compare.mjs <folder of motion-scene.mjs> [ours unreal ...]');
  const jobs = names.flatMap((name) => [...MOVES, 'cover'].map((move) => ({ name, move, folder: join(scene, name) }))).filter((j) => existsSync(join(j.folder, `${j.move}-119.png`)));
  const next = async () => {
    for (let job = jobs.shift(); job; job = jobs.shift())
      await new Promise((done, fail) => new Worker(new URL(import.meta.url), { workerData: job }).once('error', fail).once('message', (m) => { (found[job.name] ??= {})[job.move] = m; done(); }));
  };
  await Promise.all(Array.from({ length: Math.min(4, cpus().length) }, next));
  const show = (v) => v.toFixed(2).padStart(6);
  console.log('move    renderer       trail  worst 1%  flicker  worst 1%');
  for (const move of MOVES) for (const name of names) { const m = found[name]?.[move]; if (m) console.log(`${move.padEnd(7)} ${name.padEnd(12)} ${show(m.trail)}    ${show(m.trailWorst)}   ${show(m.flicker)}    ${show(m.flickerWorst)}`); }
  for (const name of names) if (found[name]?.cover) console.log(`hair kept  ${name.padEnd(12)} ${Object.entries(found[name].cover).map(([k, v]) => `${k} ${(100 * v).toFixed(1)}%`).join('  ')}`);
  writeFileSync(join(scene, 'motion.json'), JSON.stringify(found));
  const mine = names.filter((n) => n.startsWith('ours') && found[n]), theirs = names.filter((n) => !n.startsWith('ours') && found[n]);
  if (theirs.length) for (const name of mine) {
    const wrong = [], us = found[name];
    for (const move of MOVES) for (const key of ['trail', 'trailWorst', 'flicker', 'flickerWorst']) {
      if ([name, ...theirs].some((n) => !found[n][move])) { wrong.push(`${move} is missing`); break; }
      const limit = Math.min(...theirs.map((n) => found[n][move][key]));
      if (us[move][key] > limit) wrong.push(`${move}: ${key} ${us[move][key].toFixed(2)} is above ${limit.toFixed(2)}`);
    }
    for (const [at, share] of Object.entries(us.cover ?? {})) {
      const off = Math.abs(share - 1), limit = Math.min(...theirs.map((n) => Math.abs((found[n].cover?.[at] ?? 1) - 1)));
      if (off > .03 && off >= limit) wrong.push(`Hair at ${at} keeps ${(100 * share).toFixed(1)}% of its area`);
    }
    console.log(wrong.length ? `${name} is outside the limit:\n  ${wrong.join('\n  ')}` : `${name} is within the limit in every row.`);
    if (wrong.length) process.exitCode = 1;
  }
}
