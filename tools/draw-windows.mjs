// Draws built Windows players with Direct3D 12 on the processor (WARP) and checks what comes out. This runs on a
// computer without a graphics card, such as a CI machine. It takes a minute or two for each player, because
// Windows compiles every shader for the processor first.
//   node tools/draw-windows.mjs OUT_FOLDER physics-yard.exe[:quality[:debug[:lines for its console]]] ...
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { decodePng } from '../examples/starter/compare.mjs';

const FRAMES = 12, WARM = 4, SIZE = [640, 360];

/** A picture of a game has many colours and is neither black nor white. */
export function lookAt({ width, height, data }) {
  const colours = new Set();
  let sum = 0;
  for (let at = 0; at < data.length; at += 4) {
    colours.add(data[at] << 16 | data[at + 1] << 8 | data[at + 2]);
    sum += data[at] + data[at + 1] + data[at + 2];
  }
  return { width, height, colours: colours.size, brightness: Math.round(sum / (width * height * 7.65)) };
}
/** What is wrong with a run, in words. Nothing when it is right. */
export function problemsOf({ code, output, picture, state, profile, lines = '' }) {
  const found = [];
  if (code !== 0) found.push(`it ended with ${code}: ${output.trim().split('\n').at(-1)}`);
  for (const line of new Set(output.split('\n').filter((text) => /D3D12 \[\d+\]/.test(text)))) found.push(line.trim());
  if (code !== 0) return found;
  if (picture.width !== SIZE[0] || picture.height !== SIZE[1]) found.push(`the picture has ${picture.width}x${picture.height} pixels`);
  if (picture.colours < 1000) found.push(`the picture has only ${picture.colours} colours`);
  if (picture.brightness < 10 || picture.brightness > 90) found.push(`the picture has a brightness of ${picture.brightness}%`);
  if (!(state.stats?.triangles > 0)) found.push('nothing was drawn');
  if (!profile.graphics?.some(({ ms }) => ms > 0)) found.push('no pass was timed');
  if (lines.includes('shapes on') && !profile.graphics?.some(({ name }) => name === 'Debug shapes')) found.push('the debug shapes are missing');
  return found;
}

async function draw(folder, spec) {
  // A drive letter has a colon too.
  const [, exe, quality = 'high', debug, lines] = /^(.*?\.exe)(?::(\w+))?(?::(debug))?(?::([^:]+))?$/i.exec(spec) ?? [];
  if (!exe) throw Error(`Name a player such as out/game/player/game.exe:high, not ${spec}`);
  const name = [basename(exe, '.exe'), quality, debug, lines?.replace(/\W+/g, '-')].filter(Boolean).join('-'), file = (end) => join(folder, name + end);
  const began = Date.now(), parts = [];
  const code = await new Promise((done, fail) => {
    const child = spawn(resolve(exe), ['--software', '--quality', quality, '--size', SIZE.join('x'), '--smoke', String(FRAMES), '--capture', file('.png'),
      '--state', file('.json'), '--record', file('-times'), '--warm', String(WARM), ...(debug ? ['--debug'] : []), ...(lines ? ['--console', lines] : [])], { windowsHide: true, timeout: 600000 });
    for (const stream of [child.stdout, child.stderr]) stream.on('data', (chunk) => parts.push(chunk));
    child.once('error', fail).once('exit', (value, signal) => done(value ?? signal));
  });
  const output = Buffer.concat(parts).toString();
  writeFileSync(file('.log'), output);
  const read = (path) => JSON.parse(readFileSync(path, 'utf8'));
  const run = { code, output, lines, ...(code === 0 ? { picture: lookAt(decodePng(readFileSync(file('.png')))), state: read(file('.json')), profile: read(join(file('-times'), 'profile.json')) } : {}) };
  const problems = problemsOf(run);
  console.log(`${problems.length ? 'FAILED' : 'ok'}  ${name}, ${Math.round((Date.now() - began) / 1000)} s${run.picture ? `, ${run.picture.colours} colours, brightness ${run.picture.brightness}%, ${run.profile.graphics.length} passes timed` : ''}`);
  for (const problem of problems) console.log(`  ${problem}`);
  return !problems.length;
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) {
  const [out, ...specs] = process.argv.slice(2);
  if (!out || !specs.length) throw Error('Usage: node tools/draw-windows.mjs OUT_FOLDER PLAYER.exe[:quality[:debug[:lines for its console]]] ...');
  mkdirSync(resolve(out), { recursive: true });
  const fine = await Promise.all(specs.map((spec) => draw(resolve(out), spec)));
  process.exitCode = fine.every(Boolean) ? 0 : 1;
}
