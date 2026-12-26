// SPDX-License-Identifier: MIT
// Draws nine pairs of kit-check --behind and --kept with Direct3D 12 on the processor (WARP), for a Windows computer
// without a graphics card, such as a CI machine. Once with the debug layer of Windows, which must have nothing to say,
// and once without. Each picture with lobes has a process and a time limit of its own, so one that stops hides no other.
// The pairs are compared by the rules of the whole check. Takes minutes.
//   node host-shaders.mjs <player.exe> <new folder>
import { spawn } from 'node:child_process';
import { copyFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { check } from './baked.mjs';

const SIZE = [640, 360], AT_ONCE = 3, LIMIT = 90; // As in host-shaders.cpp. Seconds for one process.
const pairs = {
  // How far it is, a bent way, a blur, and water that must vanish with four samples and reversed depth.
  behind: [['stock-metres', 'stock-metres-worked'], ['stock-bent', 'stock-bent-worked'], ['stock-soft', 'stock-soft-worked'], ['reversed-four-solid', 'reversed-four-open']],
  // Glass, cloth, coat and the rest in a row, also under a shader that looks behind itself. Glass that blends. Lobes
  // that arrive with Pipeline::edit. None of these has shadow pages: with them this WARP takes minutes for lobes and then
  // loses the device or draws them black or white (26 December 2026). A real card draws them right. So the pair with
  // shadow pages has its lobes off.
  kept: [['one-kept', 'one-stock'], ['one-behind', 'one-stock'], ['blended-kept', 'blended-stock'], ['arrived-target-kept', 'new-target-kept'], ['off-paged-kept', 'off-paged-stock']],
};
const pictures = (kind) => [...new Set(pairs[kind].flat())].map((name) => `${kind}:${name}`);

async function run(player, folder, options, names) {
  const parts = [], began = Date.now();
  const code = await new Promise((done, fail) => {
    const child = spawn(resolve(player), [folder, '--software', ...options, ...names], { windowsHide: true, timeout: LIMIT * 1000 });
    for (const stream of [child.stdout, child.stderr]) stream.on('data', (chunk) => parts.push(chunk));
    child.once('error', fail).once('close', (value, signal) => done(value ?? signal));
  });
  const output = Buffer.concat(parts).toString(), seconds = Math.round((Date.now() - began) / 1000), found = [];
  writeFileSync(`${folder}.log`, output);
  if (code !== 0) found.push(seconds >= LIMIT ? `it was stopped after ${seconds} s` : `it ended with ${code} after ${seconds} s`, ...output.trim().split('\n').slice(-4));
  for (const line of new Set(output.split('\n').filter((text) => /D3D12 \[\d+\]/.test(text)))) found.push(line.trim());
  console.log(`${found.length ? 'FAILED' : 'ok'}  ${names.length > 1 ? `${names[0].split(':')[0]}, ${names.length} pictures` : names[0]}${options.length ? ', checked' : ''}, ${seconds} s`);
  for (const line of found) console.log(`  ${line.slice(0, 1500)}`);
  return !found.length;
}

const [player, out, ...rest] = process.argv.slice(2);
if (!out || rest.length) throw Error('Usage: node host-shaders.mjs <player.exe> <new folder>');
let fine = true;
const jobs = [];
for (const [round, options] of [['checked', ['--debug']], ['plain', []]]) {
  mkdirSync(join(out, round), { recursive: true });
  for (const names of [pictures('behind'), ...pictures('kept').map((name) => [name])]) {
    const folder = join(out, round, names.length > 1 ? 'behind-all' : names[0].replace(':', '-'));
    jobs.push(async () => { fine = await run(player, folder, options, names) && fine; });
  }
}
await Promise.all(Array.from({ length: AT_ONCE }, async () => { while (jobs.length) await jobs.shift()(); }));
// Puts the pictures of a kind together, with the pairs as the player describes them.
for (const round of ['checked', 'plain'])
  for (const kind of Object.keys(pairs)) {
    const folder = join(out, round, kind), described = {};
    mkdirSync(folder, { recursive: true });
    for (const name of pictures(kind)) {
      const from = join(out, round, kind === 'behind' ? 'behind-all' : name.replace(':', '-'), kind), picture = `${name.split(':')[1]}.png`;
      if (existsSync(join(from, `${kind}.json`))) for (const pair of JSON.parse(readFileSync(join(from, `${kind}.json`), 'utf8')).equal) described[pair.slice(0, 2)] = pair;
      if (existsSync(join(from, picture))) copyFileSync(join(from, picture), join(folder, picture));
    }
    for (const pair of pairs[kind]) {
      const there = pair.every((name) => existsSync(join(folder, `${name}.png`))) && described[pair];
      let wrong = there ? '' : 'a picture is missing';
      if (there) {
        writeFileSync(join(folder, `${kind}.json`), JSON.stringify({ shots: pair, patches: [], reads: [], equal: [there], refusals: [] }));
        try { check(folder, kind, SIZE); } catch (error) { wrong = error.message.trim(); }
      }
      console.log(`${wrong ? 'FAILED' : 'ok'}  ${round}, ${pair.join(' and ')}${wrong ? `: ${wrong}` : ''}`);
      fine &&= !wrong;
    }
  }
process.exitCode = fine ? 0 : 1;
