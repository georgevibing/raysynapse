// SPDX-License-Identifier: MIT
// Runs one image profile or all of them and compares the captures of the backends. The executables have to be built
// first, and the GPU must be free of other work.
import {spawnSync} from 'node:child_process';
import {existsSync, mkdirSync, realpathSync, writeFileSync} from 'node:fs';
import {dirname, join, resolve} from 'node:path';
import {parseArgs} from 'node:util';
import {FailedCheck, runChecks} from './vulkan-checks.mjs';

const profiles = ['compare', 'pipeline', 'state', 'pages', 'sky', 'open-sky', 'output', 'deformation', 'occlusion',
  'streaming', 'temporal', 'upscaling', 'upscale-samples', 'upscale-effects', 'debug', 'outline', 'baked', 'diffuse', 'reflections', 'hidden', 'planar', 'upscale-planar',
  'light-points', 'fog', 'volumes', 'upscale-volumes', 'thin', 'material', 'terrain', 'upscale-materials', 'lobes', 'scatter', 'behind',
  'field', 'graph', 'weather', 'sprites', 'order', 'indirect', 'clusters', 'upscale-clusters', 'upscale-lighting', 'upscale-display', 'upscale-air'];
// Hardware checks are explicit. With --software they require the unsupported fallback.
const rayProfiles = ['ray-shadows', 'ray-transport', 'upscale-rays'];
const selectable = [...profiles, ...rayProfiles];
// Programs that draw with a native batch and no Pipeline. The browser page has no profile for them.
const nativeOnly = ['sprites'];
// Without the Vulkan feature independentBlend, the profiles in `alike` draw the same images in more passes, and those
// in `refusedAlike` refuse with the name of the feature. Lobes and an open sky need it, so clusters and weather draw
// only a part of their images.
const alike = ['pipeline', 'temporal', 'fog', 'material', 'terrain', 'clusters'], refusedAlike = ['lobes', 'volumes', 'weather'];
const partAlike = ['clusters', 'weather'];
// Fault injection programs. They have no images to compare. The same sources build for Direct3D 12.
const faults = {workers: 'raysynapse-vulkan-workers', memory: 'raysynapse-vulkan-memory', calls: 'raysynapse-fault-tests'};
const usage = `node tests/vulkan-run.mjs <vulkan-device-dir> <new-output-dir> [--d3d12 <device-dir>]
  [--webgpu <profiles-dir>] [--only <profile>] [--window] [--timing] [--software] [--alike] [--faults] [--keep-going] [--json]
Use --keep-going to finish independent checks after a failed profile.
Setup errors stop immediately. Any failure exits nonzero. See results.json and the named logs.
Profiles include ${profiles.join(', ')}.
Use --only for the separate ray profiles ${rayProfiles.join(', ')}.
Supply directories containing raysynapse-vulkan-* and shaders/. Build the selected targets first.
The window check needs Windows. The D3D12 reference is optional. No builds or downloads.
Use --webgpu with the folder of the raysynapse-web-profiles target to draw the same profiles in a browser
and compare them with Vulkan. It needs Playwright, see PLAYWRIGHT_PATH. Native only are ${nativeOnly.join(', ')}.
Use --alike to draw ${alike.join(', ')} again on Vulkan without the feature independentBlend and compare the
images. ${refusedAlike.join(', ')} must refuse there and name the feature. ${partAlike.join(' and ')} draw the images that do not need it.
Use --faults alone or with --d3d12 to run ${Object.values(faults).join(', ')} and no profile.
They close a device during use, exhaust its memory and let its calls fail. They need Windows and a GPU.
Use --software for an offscreen Vulkan CPU diagnostic. Use --timing to check Vulkan profiler counters.`;
const tool = file => join(import.meta.dirname, file);
const target = name => faults[name] ?? 'raysynapse-vulkan-' + name;
const exe = (dir, name) => join(dir, target(name) + (process.platform === 'win32' ? '.exe' : ''));

function run(output, id, command, args) {
  const result = spawnSync(command, args, {encoding: 'utf8', windowsHide: true});
  const log = join(output, id + '.log');
  writeFileSync(log, (result.stdout || '') + (result.stderr || ''));
  if (result.error) throw new Error(`${id} could not run. ${result.error.message}. See ${log}`);
  if (result.status !== 0) throw new FailedCheck(id, log, result);
  return result.stdout.trim();
}

function main() {
  const {values, positionals} = parseArgs({allowPositionals: true, options: {
    d3d12: {type: 'string'}, webgpu: {type: 'string'}, only: {type: 'string'}, window: {type: 'boolean'},
    software: {type: 'boolean'}, alike: {type: 'boolean'}, timing: {type: 'boolean'}, 'keep-going': {type: 'boolean'},
    faults: {type: 'boolean'}, json: {type: 'boolean'}, help: {type: 'boolean', short: 'h'},
  }});
  if (values.help) return console.log(usage);
  if (positionals.length !== 2 || (values.only !== undefined && !selectable.includes(values.only)))
    throw new Error(usage);
  if (values.alike && values.software) throw new Error('Use --alike or --software, not both.');
  if (values.alike && values.only && ![...alike, ...refusedAlike].includes(values.only))
    throw new Error(`Use --alike with ${[...alike, ...refusedAlike].join(', ')}.`);
  if (values.faults && ['only', 'webgpu', 'window', 'software', 'alike', 'timing'].some(name => values[name] !== undefined))
    throw new Error('Use --faults alone, or with --d3d12, --keep-going and --json.');
  if (values.faults && process.platform !== 'win32') throw new Error('The programs of --faults require Windows.');
  const [device, output] = positionals.map(p => resolve(p));
  const names = values.faults ? Object.keys(faults) : values.only ? [values.only] : profiles;
  if (values.software && values.d3d12 !== undefined && rayProfiles.includes(values.only))
    throw new Error('Run ray fallback checks with --software alone. Hardware captures require different controls.');
  const builds = [['vulkan', device]];
  if (values.d3d12 !== undefined) {
    if (process.platform !== 'win32' || !values.d3d12)
      throw new Error('D3D12 requires a Windows build directory.');
    builds.push(['d3d12', resolve(values.d3d12)]);
  }
  const canonical = path => realpathSync.native(path).toLowerCase();
  if (builds.length === 2 && canonical(device) === canonical(builds[1][1]))
    throw new Error('Use separate build trees for the Vulkan and D3D12 executables.');
  if (values.webgpu !== undefined && (!values.webgpu || values.software))
    throw new Error('Use --webgpu with the folder of the browser page and without --software. The browser check needs a GPU.');
  if (values.software && values.window)
    throw new Error('Use --software for offscreen Vulkan checks without --window.');
  const adapter = values.software ? ['--software'] : [];
  if (values.timing && !existsSync(exe(device, 'timing')))
    throw new Error('Build the missing raysynapse-vulkan-timing target for Vulkan.');
  if (values.window && process.platform !== 'win32')
    throw new Error('The HWND and host callback check requires Windows.');
  for (const [api, dir] of builds) {
    // All tests use the stock vertex modules. Reject a stale mixed shader
    // folder so a second Vulkan executable cannot masquerade as D3D12.
    const expected = api === 'vulkan' ? 'spv' : 'dxil';
    const other = api === 'vulkan' ? 'dxil' : 'spv';
    for (const profile of new Set(names.map(n => n === 'compare' ? 'forward' : 'scene'))) {
      const stem = join(dir, 'shaders', profile + '-vs.');
      if (!existsSync(stem + expected) || existsSync(stem + other))
        throw new Error(`Use a clean ${api} build with ${stem + expected} and no ${stem + other}.`);
    }
    for (const name of api === 'vulkan' && values.window ? [...names, 'window'] : names) {
      if (!existsSync(exe(dir, name)))
        throw new Error(`Build the missing ${target(name)} target for ${api} in ${dir}.`);
    }
  }
  const page = values.webgpu && resolve(values.webgpu);
  for (const file of page ? ['profiles.wasm', ...names.filter(name => !nativeOnly.includes(name)).map(name => join(name, 'shaders.json'))] : [])
    if (!existsSync(join(page, file))) throw new Error(`Build the missing raysynapse-web-profiles target. No ${join(page, file)}.`);
  if (existsSync(output)) throw new Error(`The capture folder ${output} already exists. Choose a new one.`);
  mkdirSync(dirname(output), {recursive: true});
  mkdirSync(output);
  const jobs = [{name: 'shaders', setup: true, check: () => run(output, 'shaders', process.execPath,
    [tool('vulkan-shaders.mjs'), join(device, 'shaders')])}];
  if (values.faults) for (const [api, dir] of builds) for (const name of names) {
    const id = api + '-' + name;
    jobs.push({name: id, check() {
      const lines = run(output, id, exe(dir, name), [join(dir, 'shaders'), join(output, api, name)]).split(/\r?\n/);
      return lines.find(line => line.includes('cases passed')) ?? lines.at(-1); // The summary of the program.
    }});
  }
  for (const name of values.faults ? [] : names) {
    jobs.push({name, check() {
      const captures = [];
      for (const [api, dir] of builds) {
        const folder = join(output, api, name);
        run(output, api + '-' + name, exe(dir, name),
          [join(dir, 'shaders'), folder, ...(api === 'vulkan' ? adapter : [])]);
        captures.push(folder);
      }
      const result = run(output, 'check-' + name, process.execPath, [tool('vulkan-images.mjs'), ...captures]);
      const lines = [result.split('\n').at(-1)];
      if (page && nativeOnly.includes(name)) lines.push('The browser page has no such profile.');
      else if (page) {
        const folder = join(output, 'webgpu', name);
        run(output, 'webgpu-' + name, process.execPath, [tool('webgpu-profile.mjs'), page, name, folder]);
        // captures[0] holds the Vulkan images, which were compared with Direct3D 12 above.
        lines.push('WebGPU and Vulkan. ' + run(output, 'check-webgpu-' + name, process.execPath,
          [tool('vulkan-images.mjs'), folder, captures[0], '--browser']).split('\n').at(-1));
      }
      if (values.alike && alike.includes(name)) {
        const folder = join(output, 'alike', name);
        const log = run(output, 'alike-' + name, exe(device, name), [join(device, 'shaders'), folder, '--alike']);
        const passes = Number(/^Blends alike: (\d+) passes over one target$/m.exec(log)?.[1] ?? NaN);
        if (!(passes >= 0) || (!passes && !['terrain', 'clusters'].includes(name)))
          throw new Error(`${name} did not use the path for devices without independentBlend. See ${join(output, `alike-${name}.log`)}`);
        lines.push(`Without independentBlend, ${passes} more passes. ` + run(output, 'check-alike-' + name, process.execPath,
          [tool('vulkan-images.mjs'), folder, captures[0], ...(partAlike.includes(name) ? ['--part'] : [])]).split('\n').at(-1));
      } else if (values.alike && refusedAlike.includes(name)) {
        const {status, stderr} = spawnSync(exe(device, name), [join(device, 'shaders'), join(output, 'alike', name), '--alike'],
          {encoding: 'utf8', windowsHide: true});
        if (status !== 1 || !/requires? (.*, )?independentBlend/.test(stderr)) throw new Error(`${name} did not name independentBlend: ${stderr.trim()}`);
        lines.push('Without independentBlend: ' + stderr.trim().split('\n').at(-1));
        if (partAlike.includes(name)) lines.push(run(output, 'check-alike-' + name, process.execPath,
          [tool('vulkan-images.mjs'), join(output, 'alike', name), captures[0], '--part']).split('\n').at(-1));
      }
      return lines.join('\n');
    }});
  }
  if (values.timing) jobs.push({name: 'timing', check: () => run(output, 'vulkan-timing', exe(device, 'timing'),
    [join(device, 'shaders'), join(output, 'vulkan', 'timing'), ...adapter])});
  if (values.window) jobs.push({name: 'window', check: () => run(output, 'vulkan-window', exe(device, 'window'),
    [join(device, 'shaders'), join(output, 'vulkan', 'window')])});
  const keepGoing = Boolean(values['keep-going']);
  const results = runChecks(jobs, keepGoing, entry => {
    if (entry.failure) console.error(entry.result);
    else if (!values.json) console.log(entry.name, entry.result);
  });
  const summary = JSON.stringify({output, software: Boolean(values.software), builds: Object.fromEntries([...builds, ...page ? [['webgpu', page]] : []]),
    keepGoing, ...results}, null, 2);
  writeFileSync(join(output, 'results.json'), summary + '\n');
  if (values.json) console.log(summary);
  if (results.failed) {
    console.error(`${results.failed} failed, ${results.checks.length}/${results.total} checks run. See ${join(output, 'results.json')}`);
    process.exitCode = 1;
  }
}
try {
  main();
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
