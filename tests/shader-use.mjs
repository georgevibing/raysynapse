// SPDX-License-Identifier: MIT
// Lists the staged shader programs that the native checks read. It uses the last access time of each file, which
// Windows updates on a read but not on an existence check. Needs exclusive use of the GPU.
import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {cpSync, existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, utimesSync, writeFileSync} from 'node:fs';
import {join, resolve} from 'node:path';
import {parseArgs} from 'node:util';

const usage = `node tests/shader-use.mjs <device-dir> <new-output-dir> [--only <profile,...>]
Supply a Windows build directory with raysynapse-vulkan-*.exe and shaders/, of Vulkan or Direct3D 12.
Writes programs.json: the hash of each staged program and the profiles that read it.`;
const old = new Date('2001-01-01T00:00:00Z');
const digest = file => createHash('sha256').update(readFileSync(file)).digest('hex');
const forget = file => utimesSync(file, old, statSync(file).mtime);
const wasRead = file => statSync(file).atimeMs !== old.getTime();

try {
  const {values, positionals} = parseArgs({allowPositionals: true, options: {only: {type: 'string'}}});
  if (process.platform !== 'win32' || positionals.length !== 2) throw new Error(usage);
  const [device, output] = positionals.map(path => resolve(path));
  if (existsSync(output)) throw new Error(`The output folder ${output} already exists. Choose a new one.`);
  // Leave out the checks that use no staged programs or need a window.
  const profiles = values.only?.split(',') ?? readdirSync(device).map(file => /^raysynapse-vulkan-(.+)\.exe$/.exec(file)?.[1])
    .filter(name => name && !/-tests$|^(window|fsr-formats)$/.test(name));
  const executable = name => join(device, `raysynapse-vulkan-${name}.exe`);
  for (const name of profiles)
    if (!existsSync(executable(name))) throw new Error(`Build the missing raysynapse-vulkan-${name} target in ${device}.`);
  const shaders = join(output, 'shaders'), captures = join(output, 'captures');
  cpSync(join(device, 'shaders'), shaders, {recursive: true}); // A private copy, so that no other process reads it.
  const files = readdirSync(shaders, {recursive: true}).filter(file => /\.(spv|dxil)$/.test(file));
  if (!files.length || !profiles.length) throw new Error(`No programs or no checks in ${device}.`);
  const programs = Object.fromEntries(files.map(file => [file, {sha256: digest(join(shaders, file)), profiles: []}]));

  // On a drive without access times, every program would appear unused.
  const probe = join(output, 'probe');
  writeFileSync(probe, 'read');
  forget(probe);
  if (!existsSync(probe) || wasRead(probe)) throw new Error(`The drive of ${output} changes the access time without a read. Use another drive.`);
  readFileSync(probe);
  if (!wasRead(probe)) throw new Error(`The drive of ${output} does not record access times. Check fsutil behavior query disablelastaccess.`);

  const checks = [];
  for (const name of profiles) {
    for (const file of files) forget(join(shaders, file));
    mkdirSync(captures, {recursive: true});
    const run = spawnSync(executable(name), name === 'particles' ? [shaders] : [shaders, join(captures, name)],
      {encoding: 'utf8', windowsHide: true, maxBuffer: 1 << 28});
    const read = files.filter(file => wasRead(join(shaders, file)));
    for (const file of read) programs[file].profiles.push(name);
    writeFileSync(join(output, name + '.log'), (run.stdout || '') + (run.stderr || '') + (run.error ? run.error.message : ''));
    rmSync(captures, {recursive: true, force: true});
    checks.push({name, status: run.status, read: read.length});
    console.log(`${name}: exit ${run.status}, ${read.length} programs`);
  }
  const unread = files.filter(file => !programs[file].profiles.length);
  writeFileSync(join(output, 'programs.json'), JSON.stringify({device, checks, programs, unread}, null, 1) + '\n');
  rmSync(shaders, {recursive: true, force: true});
  console.log(`${files.length - unread.length} of ${files.length} staged programs read. See ${join(output, 'programs.json')}`);
  if (checks.some(check => check.status !== 0)) process.exitCode = 1;
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
