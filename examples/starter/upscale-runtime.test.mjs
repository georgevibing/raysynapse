// SPDX-License-Identifier: MIT
// Invented bytes only. No vendor DLL, Windows trust service, server or download.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, realpathSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { foreign, packageWeb, packageWindows } from './package.mjs';
import { parse } from './run.mjs';
import { inspectWindowsSignature, isUpscaleRuntimePath, stageUpscaleRuntime } from './upscale-runtime.mjs';

const temporary = (t) => {
  const folder = realpathSync(mkdtempSync(join(tmpdir(), 'upscale-package-')));
  t.after(() => rmSync(folder, { recursive: true, force: true, maxRetries: 5 }));
  return folder;
};
const hash = (bytes) => createHash('sha256').update(bytes).digest('hex');
const inspect = (file) => JSON.parse(readFileSync(file, 'utf8'));
const save = (fixture) => writeFileSync(join(fixture.source, 'upscale-runtime.json'), JSON.stringify(fixture.manifest));

function fixture(t, providers = ['nvidia', 'amd']) {
  const project = temporary(t), source = join(project, 'owner-files');
  const manifest = { schema: 1 };
  const sets = {
    nvidia: ['sl.interposer.dll', 'sl.common.dll', 'sl.dlss.dll', 'nvngx_dlss.dll'],
    amd: ['amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll'],
  };
  for (const provider of providers) {
    const folder = join(source, provider);
    mkdirSync(folder, { recursive: true });
    manifest[provider] = { files: [], licences: [] };
    for (const name of sets[provider]) {
      const version = provider === 'nvidia' ? '1.2.3.4' : '5.6.7.8';
      const data = JSON.stringify({ trusted: true, signer: provider === 'nvidia' ? 'NVIDIA Corporation' : 'Advanced Micro Devices', version, invented: name });
      writeFileSync(join(folder, name), data);
      manifest[provider].files.push({ name, version, sha256: hash(data) });
    }
    for (const name of provider === 'nvidia' ? ['Streamline-LICENSE.txt', 'DLSS-LICENSE.txt'] : ['AMD-LICENSE.txt']) {
      const data = 'Invented test notice for ' + name;
      writeFileSync(join(folder, name), data);
      manifest[provider].licences.push({ name, sha256: hash(data) });
    }
    writeFileSync(join(folder, 'never-copy.dll'), 'unlisted invented file');
  }
  const made = { project, source, manifest };
  save(made);
  return made;
}

function player(project) {
  const folder = join(project, 'out/windows/player');
  mkdirSync(folder, { recursive: true });
  // A synthetic PE32+ header with no import table, not a runnable program.
  const exe = Buffer.alloc(512);
  exe.writeUInt16LE(0x5a4d, 0);
  exe.writeUInt32LE(0x80, 0x3c);
  exe.writeUInt32LE(0x4550, 0x80);
  exe.writeUInt16LE(0x20b, 0x98);
  writeFileSync(join(folder, 'playtest.exe'), exe);
  return folder;
}

test('only an explicit Windows package accepts the owner runtime folder', () => {
  assert.equal(parse(['package', '--windows', '--upscale-runtime', 'D:/owned files'], 'win32').upscaleRuntime, 'D:/owned files');
  assert.equal(parse(['package', '--upscale-runtime', 'D:/owned files'], 'win32').targets[0], 'windows');
  for (const args of [['build', '--upscale-runtime', 'files'], ['package', '--web', '--upscale-runtime', 'files']])
    assert.throws(() => parse(args, 'win32'), /only for a Windows game package/);
  assert.throws(() => parse(['package', '--upscale-runtime', 'files'], 'darwin'), /only for a Windows game package/);
  assert.throws(() => parse(['package', '--upscale-runtime'], 'win32'), /Missing folder/);
  assert.throws(() => parse(['package', '--upscale-runtime', '--json'], 'win32'), /Missing folder/);
});

test('complete owner-locked sets copy only exact files and notices into that game', (t) => {
  const f = fixture(t), out = join(f.project, 'staging');
  let reads = 0;
  stageUpscaleRuntime(f.source, out, { inspect: (file) => { ++reads; return inspect(file); } });
  assert.equal(reads, 12, 'all six files verified at source and again after copy');
  for (const provider of ['nvidia', 'amd']) {
    const copied = join(out, 'vendor', provider);
    assert.deepEqual(readdirSync(copied).sort(), [...f.manifest[provider].files, ...f.manifest[provider].licences].map((e) => e.name).concat('upscale-runtime.json').sort());
    const lock = JSON.parse(readFileSync(join(copied, 'upscale-runtime.json'), 'utf8'));
    assert.deepEqual(lock.files, f.manifest[provider].files);
    assert.equal(lock.provider, provider);
    assert(!JSON.stringify(lock).includes(f.project), 'no source-machine paths in the game lock');
  }
  assert.equal(JSON.parse(readFileSync(join(out, 'vendor/amd/upscale-runtime.json'), 'utf8')).signer, 'Advanced Micro Devices');
  const untouched = join(f.project, 'absent');
  stageUpscaleRuntime(undefined, untouched, { inspect: () => assert.fail('absent option did work') });
  assert(!existsSync(untouched));
});

test('one provider is sufficient, and exact names, pins and required notices are mandatory', (t) => {
  const f = fixture(t, ['amd']), out = join(f.project, 'staging');
  stageUpscaleRuntime(f.source, out, { inspect });
  assert(!existsSync(join(out, 'vendor/nvidia')));
  const original = JSON.stringify(f.manifest);
  for (const change of [
    (m) => { m.schema = 2; },
    (m) => { m.other = {}; },
    (m) => { m.amd.files.pop(); },
    (m) => { m.amd.files[0].name = '../amd_fidelityfx_loader_dx12.dll'; },
    (m) => { m.amd.files[0].name = 'AMD_fidelityfx_loader_dx12.dll'; },
    (m) => { m.amd.files[1].name = m.amd.files[0].name; },
    (m) => { m.amd.files[0].sha256 = 'a*'; },
    (m) => { m.amd.files[0].version = '5.6'; },
    (m) => { m.amd.files[0].version = '05.6.7.8'; },
    (m) => { m.amd.licences = []; },
  ]) {
    f.manifest = JSON.parse(original); change(f.manifest); save(f);
    assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect }), (e) => e.code === 'RS-PACKAGE-DLL' && /last package was kept/.test(e.message));
  }
  f.manifest = JSON.parse(original); save(f);
  rmSync(join(f.source, 'amd/AMD-LICENSE.txt'));
  assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect }), /AMD-LICENSE.txt/);
});

test('wrong bytes, version, signer, unsigned and unavailable trust fail closed', (t) => {
  const f = fixture(t, ['amd']), out = join(f.project, 'staging');
  const file = join(f.source, 'amd/amd_fidelityfx_loader_dx12.dll'), original = readFileSync(file);
  writeFileSync(file, 'wrong bytes');
  assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect }), /SHA-256 differs/);
  writeFileSync(file, original);
  for (const actual of [{ trusted: false }, { trusted: true, signer: 'Advanced Micro Devices, Inc.', version: '5.6.7.8' },
    { trusted: true, signer: 'Advanced Micro Devices', version: '5.6.7.9' }, undefined]) {
    assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect: () => actual }), /signature|version/);
  }
  assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect: () => { throw Error('certificate cache unavailable'); } }), /certificate cache unavailable/);
  if (process.platform !== 'win32') assert.throws(() => inspectWindowsSignature(file), /requires Windows/);
  assert.throws(() => stageUpscaleRuntime('//server/files', out, { inspect }), /local fixed drive/);
});

test('linked sources and changed-during-verification bytes cannot enter the package', (t) => {
  const f = fixture(t, ['nvidia']), out = join(f.project, 'staging');
  const file = join(f.source, 'nvidia/sl.interposer.dll'), original = readFileSync(file);
  assert.throws(() => stageUpscaleRuntime(f.source, out, { inspect: (path) => {
    const result = inspect(path); writeFileSync(path, 'changed'); return result;
  } }), /changed during signature verification/);
  writeFileSync(file, original);
  const linked = join(f.project, 'linked');
  try { symlinkSync(f.source, linked, process.platform === 'win32' ? 'junction' : 'dir'); }
  catch (error) { if (error.code === 'EPERM') return t.diagnostic('Creating links is not permitted here.'); throw error; }
  assert.throws(() => stageUpscaleRuntime(linked, out, { inspect }), /without links/);
});

test('Windows packaging excludes all incidental vendor folders and loose runtime DLLs', (t) => {
  const project = temporary(t), built = player(project);
  for (const file of ['vendor/nvidia/sl.interposer.dll', 'content/AMD/amd_fidelityfx_loader_dx12.dll', 'loose/sl.dlss.dll', 'nvngx_dlss.dll', 'upscale-runtime.json']) {
    mkdirSync(join(built, file, '..'), { recursive: true }); writeFileSync(join(built, file), 'invented');
    assert(isUpscaleRuntimePath(file));
  }
  writeFileSync(join(built, 'ordinary.txt'), 'game');
  const made = packageWindows(project, 'One Game');
  assert.equal(readFileSync(join(made.folder, 'ordinary.txt'), 'utf8'), 'game');
  assert(!readdirSync(made.folder, { recursive: true }).some((file) => /\.dll$|upscale-runtime/.test(file)));
});

test('a verification failure keeps the last Windows folder and archive, then a valid edit recovers', (t) => {
  const f = fixture(t); player(f.project);
  const first = packageWindows(f.project, 'One Game'), zip = readFileSync(first.archive), exe = readFileSync(first.program);
  const options = { upscaleRuntime: f.source, inspectRuntime: (file) => file.includes('.staging-') ? { trusted: false } : inspect(file) };
  assert.throws(() => packageWindows(f.project, 'One Game', options), /trusted signature/);
  assert.deepEqual(readFileSync(first.archive), zip);
  assert.deepEqual(readFileSync(first.program), exe);
  assert(!existsSync(join(first.folder, 'vendor')));
  assert.deepEqual(readdirSync(join(f.project, 'dist')).sort(), ['OneGame-windows.zip', 'windows']);
  packageWindows(f.project, 'One Game', { upscaleRuntime: f.source, inspectRuntime: inspect });
  assert(existsSync(join(first.folder, 'vendor/nvidia/sl.interposer.dll')));
  const secondZip = readFileSync(first.archive), locked = join(f.source, 'amd/amd_fidelityfx_upscaler_dx12.dll');
  rmSync(locked);
  assert.throws(() => packageWindows(f.project, 'One Game', { upscaleRuntime: f.source, inspectRuntime: inspect }), /amd_fidelityfx_upscaler_dx12.dll/);
  assert.deepEqual(readFileSync(first.archive), secondZip);
  assert(existsSync(join(first.folder, 'vendor/amd/amd_fidelityfx_upscaler_dx12.dll')));
});

test('browser packaging never copies Windows DLLs or vendor manifests', (t) => {
  const project = temporary(t), built = join(project, 'out/web/player');
  mkdirSync(join(built, 'vendor/nvidia'), { recursive: true });
  for (const name of ['index.html', 'game.js', 'game.wasm', 'sl.interposer.dll', 'unrelated.dll', 'upscale-runtime.json', 'vendor/nvidia/nvngx_dlss.dll'])
    writeFileSync(join(built, name), name === 'index.html' ? '<html></html>' : 'invented');
  const made = packageWeb(project, 'Browser Game');
  assert(!readdirSync(made.folder, { recursive: true }).some((file) => /\.dll$|vendor|upscale-runtime/.test(file)));
});

test('first use checks a complete set, creates one lock, reports it once and packages the game', (t) => {
  const f = fixture(t); player(f.project);
  const lock = join(f.source, 'upscale-runtime.json');
  rmSync(lock);
  const lines = [];
  const options = { upscaleRuntime: f.source, inspectRuntime: inspect, reportRuntime: (line) => lines.push(line) };
  const made = packageWindows(f.project, 'Locked Game', options);
  assert.deepEqual(JSON.parse(readFileSync(lock, 'utf8')), f.manifest, 'every version and hash came from the verified files');
  assert.deepEqual(lines, ['Created upscaling runtime lock: ' + lock]);
  assert(existsSync(join(made.folder, 'vendor/nvidia/nvngx_dlss.dll')));
  assert(existsSync(join(made.folder, 'vendor/amd/amd_fidelityfx_upscaler_dx12.dll')));
  assert(!existsSync(join(made.folder, 'vendor/amd/never-copy.dll')));
  assert(!readdirSync(f.source).some((name) => name.startsWith('.upscale-runtime-')));
  const firstLock = readFileSync(lock);
  packageWindows(f.project, 'Locked Game', options);
  assert.deepEqual(readFileSync(lock), firstLock, 'an existing lock is never rewritten');
  assert.equal(lines.length, 1);
});

test('first use refuses missing, misnamed, unsigned, changed and incomplete sets without writing a lock', (t) => {
  for (const kind of ['missing', 'misnamed', 'wrong-case', 'unsigned', 'wrong-signer', 'no-version', 'changed', 'missing-notice', 'empty-notice']) {
    const f = fixture(t); player(f.project);
    const first = packageWindows(f.project, 'Last Game'), archive = readFileSync(first.archive);
    const lock = join(f.source, 'upscale-runtime.json');
    rmSync(lock);
    const file = join(f.source, 'amd/amd_fidelityfx_upscaler_dx12.dll');
    if (kind === 'missing' || kind === 'misnamed' || kind === 'wrong-case') {
      const old = readFileSync(file); rmSync(file);
      if (kind === 'misnamed') writeFileSync(join(f.source, 'amd/other.dll'), old);
      if (kind === 'wrong-case') writeFileSync(join(f.source, 'amd/AMD_fidelityfx_upscaler_dx12.dll'), old);
    }
    if (kind === 'missing-notice') rmSync(join(f.source, 'amd/AMD-LICENSE.txt'));
    if (kind === 'empty-notice') writeFileSync(join(f.source, 'amd/AMD-LICENSE.txt'), '');
    const inspectBad = (path) => {
      const actual = inspect(path);
      if (path === file) {
        if (kind === 'unsigned') actual.trusted = false;
        if (kind === 'wrong-signer') actual.signer = 'Advanced Micro Devices, Inc.';
        if (kind === 'no-version') delete actual.version;
        if (kind === 'changed') writeFileSync(path, 'changed during verification');
      }
      return actual;
    };
    assert.throws(() => packageWindows(f.project, 'Last Game', { upscaleRuntime: f.source, inspectRuntime: inspectBad,
      reportRuntime: () => assert.fail('an invalid set cannot be reported as locked') }), (error) =>
      error.code === 'RS-PACKAGE-DLL' && /amd_fidelityfx_upscaler_dx12.dll|AMD-LICENSE.txt/.test(error.message) && /rerun/.test(error.message), kind);
    assert(!existsSync(lock), kind + ': no partial lock');
    assert.deepEqual(readFileSync(first.archive), archive, kind + ': old archive kept');
    assert(!existsSync(join(first.folder, 'vendor')), kind + ': old folder kept');
    assert(!readdirSync(f.source).some((name) => name.startsWith('.upscale-runtime-')), kind + ': no lock work directory left');
  }
});

test('a later signed update is rejected by name until the owner deliberately replaces the lock', (t) => {
  const f = fixture(t, ['amd']); player(f.project);
  const lock = join(f.source, 'upscale-runtime.json'); rmSync(lock);
  const lines = [], options = { upscaleRuntime: f.source, inspectRuntime: inspect, reportRuntime: (line) => lines.push(line) };
  const made = packageWindows(f.project, 'Update Game', options), archive = readFileSync(made.archive), locked = readFileSync(lock);
  const file = join(f.source, 'amd/amd_fidelityfx_upscaler_dx12.dll');
  const changed = { ...inspect(file), version: '5.6.7.9' };
  writeFileSync(file, JSON.stringify(changed));
  assert.throws(() => packageWindows(f.project, 'Update Game', options), (error) =>
    error.message.includes(file) && error.message.includes('Restore the locked file') && error.message.includes('remove ' + lock) && error.message.includes('rerun ./dev package'));
  assert.deepEqual(readFileSync(lock), locked);
  assert.deepEqual(readFileSync(made.archive), archive);
  assert.equal(lines.length, 1);
  rmSync(lock); // The documented recovery after checking the trusted new set.
  packageWindows(f.project, 'Update Game', options);
  const updated = JSON.parse(readFileSync(lock, 'utf8')).amd.files.find((entry) => entry.name === 'amd_fidelityfx_upscaler_dx12.dll');
  assert.equal(updated.version, '5.6.7.9');
  assert.equal(updated.sha256, hash(readFileSync(file)));
  assert.equal(lines.length, 2);
});

test('initial lock publication never overwrites a lock created by another invocation', (t) => {
  const f = fixture(t, ['amd']), lock = join(f.source, 'upscale-runtime.json');
  rmSync(lock);
  const concurrent = structuredClone(f.manifest);
  concurrent.amd.files[0].version = '9.9.9.9';
  let inserted = false;
  assert.throws(() => stageUpscaleRuntime(f.source, join(f.project, 'staging'), { inspect: (path) => {
    if (!inserted) { inserted = true; writeFileSync(lock, JSON.stringify(concurrent)); }
    return inspect(path);
  }, report: () => assert.fail('another invocation created the lock') }), /differs from the locked 9.9.9.9/);
  assert.deepEqual(JSON.parse(readFileSync(lock, 'utf8')), concurrent);
  assert(!readdirSync(f.source).some((name) => name.startsWith('.upscale-runtime-')));
});

test('Windows system DLL allowlist accepts WINTRUST, CRYPT32 and VERSION while flagging vendor DLLs', () => {
  assert.deepEqual(foreign(['WINTRUST.dll', 'CRYPT32.dll', 'VERSION.dll', 'bcrypt.dll', 'D3D12.dll']), []);
  assert.deepEqual(foreign(['WINTRUST.dll', 'sl.interposer.dll', 'nvngx_dlss.dll']), ['sl.interposer.dll', 'nvngx_dlss.dll']);
});

test('Windows starter packages include Streamline and AMD MIT interface notices whenever enabled', (t) => {
  const project = temporary(t), built = player(project);
  const buildDir = join(project, 'out/windows');
  // Case 1: switches OFF/absent -> neither interface notice is added or reported missing.
  writeFileSync(join(buildDir, 'CMakeCache.txt'), 'RAYSYNAPSE_ENABLE_STREAMLINE:BOOL=OFF\nRAYSYNAPSE_ENABLE_FSR_SIGNED:BOOL=OFF\n');
  let made = packageWindows(project, 'Plain Game');
  assert(!existsSync(join(made.folder, 'licenses/streamline.txt')));
  assert(!existsSync(join(made.folder, 'licenses/amd-fidelityfx-interface.txt')));
  assert(!readFileSync(join(made.folder, 'licenses/NOTICES.txt'), 'utf8').includes('Streamline interface headers'));

  // Case 2: switches ON with GAME_UPSCALING=OFF (notices in build/licenses/, no --upscale-runtime).
  mkdirSync(join(buildDir, 'licenses'), { recursive: true });
  writeFileSync(join(buildDir, 'CMakeCache.txt'), 'RAYSYNAPSE_ENABLE_STREAMLINE:BOOL=ON\nRAYSYNAPSE_ENABLE_FSR_SIGNED:BOOL=ON\nGAME_UPSCALING:BOOL=OFF\n');
  writeFileSync(join(buildDir, 'licenses/streamline.txt'), 'Streamline MIT license text\n');
  writeFileSync(join(buildDir, 'licenses/amd-fidelityfx-interface.txt'), 'AMD FidelityFX MIT license text\n');
  made = packageWindows(project, 'Vendor Interface Game');
  assert.equal(readFileSync(join(made.folder, 'licenses/streamline.txt'), 'utf8'), 'Streamline MIT license text\n');
  assert.equal(readFileSync(join(made.folder, 'licenses/amd-fidelityfx-interface.txt'), 'utf8'), 'AMD FidelityFX MIT license text\n');
  const notices = readFileSync(join(made.folder, 'licenses/NOTICES.txt'), 'utf8');
  assert.match(notices, /NVIDIA Streamline interface headers\. MIT\. streamline\.txt/);
  assert.match(notices, /AMD FidelityFX interface headers\. MIT\. amd-fidelityfx-interface\.txt/);
  assert(!made.unlisted.includes('NVIDIA Streamline interface headers'));
  assert(!made.unlisted.includes('AMD FidelityFX interface headers'));

  // Case 3: player/licenses/ also works when staged directly next to playtest.exe.
  rmSync(join(buildDir, 'licenses'), { recursive: true, force: true });
  mkdirSync(join(built, 'licenses'), { recursive: true });
  writeFileSync(join(built, 'licenses/streamline.txt'), 'Staged Streamline MIT\n');
  writeFileSync(join(built, 'licenses/amd-fidelityfx-interface.txt'), 'Staged AMD MIT\n');
  made = packageWindows(project, 'Vendor Interface Game');
  assert.equal(readFileSync(join(made.folder, 'licenses/streamline.txt'), 'utf8'), 'Staged Streamline MIT\n');
  assert.equal(readFileSync(join(made.folder, 'licenses/amd-fidelityfx-interface.txt'), 'utf8'), 'Staged AMD MIT\n');

  // Case 4: browser package never adds Windows vendor interface notices.
  const webBuilt = join(project, 'out/web/player');
  mkdirSync(webBuilt, { recursive: true });
  writeFileSync(join(project, 'out/web/CMakeCache.txt'), 'RAYSYNAPSE_ENABLE_STREAMLINE:BOOL=ON\nRAYSYNAPSE_ENABLE_FSR_SIGNED:BOOL=ON\n');
  for (const name of ['index.html', 'game.js', 'game.wasm'])
    writeFileSync(join(webBuilt, name), name === 'index.html' ? '<html></html>' : 'invented');
  const webMade = packageWeb(project, 'Web Game');
  assert(!existsSync(join(webMade.folder, 'licenses/streamline.txt')));
  assert(!existsSync(join(webMade.folder, 'licenses/amd-fidelityfx-interface.txt')));
});
