// SPDX-License-Identifier: MIT
// Draws eight pairs of kit-check --behind and --kept with Direct3D 12 on the processor (WARP), for a Windows computer
// without a graphics card, such as a CI machine. Once with the debug layer of Windows, which must have nothing to say,
// and once without. The pairs are compared by the rules of the whole check. Takes minutes.
//   node host-shaders.mjs <player.exe> <new folder>
import { spawn } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { check } from './baked.mjs';

const SIZE = [640, 360]; // As in host-shaders.cpp.
const pairs = {
  // How far it is, a bent way, a blur, and water that must vanish with four samples and reversed depth.
  behind: ['stock-metres', 'stock-bent', 'stock-soft', 'reversed-four-solid'],
  // Glass, cloth, coat and the rest in a row, also under a shader that looks behind itself. Glass that blends. Lobes
  // that arrive with Pipeline::edit.
  kept: ['one-kept', 'one-behind', 'blended-kept', 'arrived-kept'],
};

async function run(player, out, name, options) {
  const parts = [], found = [], began = Date.now();
  const names = Object.entries(pairs).flatMap(([kind, list]) => list.map((pair) => `${kind}:${pair}`));
  const code = await new Promise((done, fail) => {
    const child = spawn(resolve(player), [join(out, name), '--software', ...options, ...names], { windowsHide: true, timeout: 900000 });
    for (const stream of [child.stdout, child.stderr]) stream.on('data', (chunk) => parts.push(chunk));
    child.once('error', fail).once('close', (value, signal) => done(value ?? signal));
  });
  const output = Buffer.concat(parts).toString();
  writeFileSync(join(out, `${name}.log`), output);
  if (code !== 0) found.push(`it ended with ${code}`, ...output.trim().split('\n').slice(-12));
  for (const line of new Set(output.split('\n').filter((text) => /D3D12 \[\d+\]/.test(text)))) found.push(line.trim());
  for (const kind of Object.keys(pairs))
    try { check(join(out, name, kind), kind, SIZE); } catch (error) { found.push(`${kind}: ${error.message.trim()}`); }
  console.log(`${found.length ? 'FAILED' : 'ok'}  host shaders on Windows, ${name}, ${Math.round((Date.now() - began) / 1000)} s`);
  for (const line of found) console.log(`  ${line.slice(0, 1500)}`);
  return !found.length;
}

const [player, out, ...rest] = process.argv.slice(2);
if (!out || rest.length) throw Error('Usage: node host-shaders.mjs <player.exe> <new folder>');
mkdirSync(out, { recursive: true });
const fine = await Promise.all([run(player, out, 'checked', ['--debug']), run(player, out, 'plain', [])]);
process.exitCode = fine.every(Boolean) ? 0 : 1;
