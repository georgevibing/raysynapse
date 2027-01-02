#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// One-command Windows RTX PC proof for NVIDIA DLSS Super Resolution.
// Runs from a fresh checkout with zero npm top-level imports, performs upfront
// preflight checks, builds with RAYSYNAPSE_ENABLE_STREAMLINE=ON, proves all modes,
// still/moving, cut, resize, Off-and-back, reversedDepth, render target, HDR off,
// transparency/particles, missing/wrong file fallbacks, 3 negative controls,
// 500-frame memory non-growth, and 1440p + 4K GPU timings under the D3D12 debug
// layer, writes report.txt (<=60 lines) and comparison-sheet.png (with 4x crop),
// prints one PASS/FAIL line, and stops within 15 minutes after the build.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { activate, bundledTools, fetchSlang, findSlang, findVisualStudio, which } from '../../../tools/toolchain.mjs';
import { inspectWindowsSignature } from '../../starter/upscale-runtime.mjs';
import {
  ALL_MODES,
  PROOF_SCENES,
  REQUIRED_CONTROLS,
  compareRgbaPictures,
  compareTemporalRgba,
  decodePng,
  decodeReference64,
  encodePng,
  evaluateDlssPcResults,
  extractTimings,
  formatReportTxt,
  formatSequenceLines,
  makeComparisonSheet,
  parseDlssPcArgs,
  prepareTempRuntime,
  resolveScenePlan,
  runPreflight,
  stageFaultyRuntime,
} from './dlss-pc-lib.mjs';
import { catalogEffectNames } from './effect-list.mjs';

const root = resolve(import.meta.dirname, '../../..');

function printHelp() {
  console.log([
    'Usage: node examples/kit-check/upscaling/dlss-pc.mjs --sdk <folder> [options]',
    '  --sdk <folder>         Local folder containing NVIDIA Streamline/DLSS signed release files',
    '  --out <folder>         Fresh output folder (default: out/dlss-pc/run-<timestamp>)',
    '  --build <folder>       CMake build folder (default: out/dlss-pc-build)',
    '  --size <WxH>           Base comparison output size in pixels (default: 1920x1080)',
    '  --frames <N>           Measured frames for starter-moving (default: 40)',
    '  --other-frames <M>     Measured frames for non-Quality modes on extra scenes (default: 16)',
    `  --modes <csv>          Modes for starter-moving (default: ${ALL_MODES.join(',')})`,
    '  --scenes <proof|all|csv>  Default: proof (full RTX verification suite, <15 min post-build)',
    '  --no-effects           Run only the starter scene across all modes',
    '  --no-build             Reuse the already built player binary in --build',
    '  --launcher <script>    Node script to queue each player invocation on a shared GPU',
    '  --fetch-slang          Download pinned Slang 2026.24 if not already installed',
    '  --project-id <uuid>    Override NVIDIA project UUID',
    '  --app-id <uint32>      Use an assigned NVIDIA application ID instead of project UUID',
    '  --timeout <seconds>    Post-build execution deadline in seconds (default: 840, max: 900)',
  ].join('\n'));
}

function defaultOutDir() {
  const stamp = new Date().toISOString().replace(/[:.]/g, '-').replace('T', '_').slice(0, 19);
  return resolve(root, 'out/dlss-pc', `run-${stamp}`);
}

function queryWindowsNvidiaDriver() {
  if (process.platform !== 'win32') return null;
  const smi = spawnSync('nvidia-smi', ['--query-gpu=name,driver_version', '--format=csv,noheader'], {
    encoding: 'utf8', windowsHide: true, timeout: 8000,
  });
  if (!smi.error && smi.status === 0 && smi.stdout.trim()) {
    const first = smi.stdout.trim().split(/\r?\n/)[0];
    const parts = first.split(',').map(s => s.trim());
    if (parts.length >= 2) return { gpuName: parts[0], driverVersion: parts[1] };
  }
  const shell = join(process.env.SystemRoot ?? 'C:\\Windows', 'System32/WindowsPowerShell/v1.0/powershell.exe');
  const script = 'Get-CimInstance Win32_VideoController | Where-Object { $_.Name -match "NVIDIA" } | Select-Object -First 1 Name,DriverVersion | ConvertTo-Json -Compress';
  const ps = spawnSync(shell, ['-NoLogo', '-NoProfile', '-NonInteractive', '-Command', script], {
    encoding: 'utf8', windowsHide: true, timeout: 10000,
  });
  if (!ps.error && ps.status === 0 && ps.stdout.trim()) {
    try {
      const data = JSON.parse(ps.stdout.replace(/^\uFEFF/, '').trim());
      if (data?.Name) return { gpuName: String(data.Name), driverVersion: String(data.DriverVersion ?? '') };
    } catch { /* fall through */ }
  }
  return null;
}

function killTree(child) {
  if (!child || child.exitCode !== null) return;
  if (process.platform === 'win32') {
    spawnSync('taskkill', ['/PID', String(child.pid), '/T', '/F'], { stdio: 'ignore', timeout: 3000, windowsHide: true });
  } else {
    try { child.kill('SIGKILL'); } catch { /* already exited */ }
  }
}

function runBounded(command, args, { cwd, env, timeoutMs, logLines }) {
  return new Promise((done, reject) => {
    const child = spawn(command, args, { cwd, env, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
    activeChildren.add(child);
    let timedOut = false;
    const timer = setTimeout(() => {
      timedOut = true;
      killTree(child);
    }, timeoutMs);
    const collect = chunk => {
      const text = chunk.toString();
      logLines.push(text);
      process.stdout.write(text);
    };
    child.stdout.on('data', collect);
    child.stderr.on('data', collect);
    child.once('error', error => {
      clearTimeout(timer);
      activeChildren.delete(child);
      reject(error);
    });
    child.once('close', (code, signal) => {
      clearTimeout(timer);
      activeChildren.delete(child);
      if (timedOut) reject(Error(`${command} exceeded ${Math.round(timeoutMs / 1000)}s deadline`));
      else if (code !== 0) reject(Object.assign(Error(`${command} exited ${code ?? signal}`), { exitCode: code }));
      else done();
    });
  });
}

const activeChildren = new Set();
let outDir = null;
let runtimeRoot = null;
let hardTimer = null;
const logLines = [];

function failAndExit(reason) {
  if (outDir && existsSync(outDir)) {
    try {
      writeFileSync(join(outDir, 'dlss-pc.log'), logLines.join(''));
      if (!existsSync(join(outDir, 'report.txt'))) {
        writeFileSync(join(outDir, 'report.txt'), `FAIL: ${reason}\n`);
      }
    } catch { /* best effort */ }
  }
  console.log(`FAIL: ${reason}${outDir ? ` (out=${outDir})` : ''}`);
  process.exitCode = 1;
}

try {
  const options = parseDlssPcArgs(process.argv.slice(2));
  if (options.help) {
    printHelp();
    process.exit(0);
  }

  // 1. Upfront preflight: report every missing prerequisite (one line each) before touching anything.
  const preflight = runPreflight({
    platform: process.platform,
    arch: process.arch,
    root,
    sdk: options.sdk,
    outDir: options.out ? resolve(options.out) : root,
    noBuild: options.noBuild,
    fetchSlangAllowed: options.fetchSlang,
    env: process.env,
    findVisualStudio,
    which,
    bundledTools,
    findSlang,
    inspectSignature: inspectWindowsSignature,
    queryGpuDriver: queryWindowsNvidiaDriver,
  });
  if (!preflight.ok) {
    for (const item of preflight.missing) console.log(`MISSING: ${item}`);
    throw Error(`preflight failed (${preflight.missing.length} missing prerequisite(s))`);
  }

  outDir = options.out ? resolve(options.out) : defaultOutDir();
  if (existsSync(outDir)) throw Error(`Choose a fresh output folder: ${outDir} already exists`);
  mkdirSync(join(outDir, 'pictures'), { recursive: true });
  mkdirSync(join(outDir, 'runs'), { recursive: true });

  const catalogEffects = catalogEffectNames(import.meta.dirname);
  const selectedIds = resolveScenePlan(options.scenes, catalogEffects);
  const proofById = new Map(PROOF_SCENES.map(s => [s.id, s]));
  const isProofMode = options.scenes === 'proof';

  // 2. Stage temporary verified NVIDIA runtime lock without modifying --sdk.
  const discovered = preflight.info.discovered;
  runtimeRoot = join(outDir, 'runtime');
  const staged = prepareTempRuntime(discovered, join(runtimeRoot, 'nvidia'), { inspect: inspectWindowsSignature });

  // 3. Build the starter + effects DLSS PC host with RAYSYNAPSE_ENABLE_STREAMLINE=ON.
  // Build time is bounded separately so the <15-minute post-build proof budget is strictly measured after build.
  const buildDir = resolve(root, options.build);
  const playerExe = join(buildDir, 'player/playtest.exe');
  if (!options.noBuild) {
    if (options.fetchSlang) await fetchSlang(process.env);
    const env = await activate(process.env);
    const rootSlash = root.replaceAll('\\', '/');
    const configureArgs = [
      '-S', 'examples/starter/template',
      '-B', buildDir,
      '-G', 'Ninja',
      '-DCMAKE_BUILD_TYPE=Release',
      `-DRAYSYNAPSE_ROOT=${rootSlash}`,
      '-DRAYSYNAPSE_ENABLE_STREAMLINE=ON',
      `-DCMAKE_PROJECT_INCLUDE=${rootSlash}/examples/kit-check/upscaling/dlss-pc.cmake`,
    ];
    if (discovered.interfaceDir) {
      configureArgs.push(`-DRAYSYNAPSE_STREAMLINE_INTERFACE_DIR=${discovered.interfaceDir.replaceAll('\\', '/')}`);
    }
    await runBounded('cmake', configureArgs, { cwd: root, env, timeoutMs: 300000, logLines });
    await runBounded('cmake', ['--build', buildDir, '--parallel', '2'], { cwd: root, env, timeoutMs: 600000, logLines });
  }
  if (!existsSync(playerExe)) throw Error(`Built DLSS PC player not found at ${playerExe}`);
  if (!existsSync(join(dirname(playerExe), 'dlss-pc-host.txt')))
    throw Error(`${playerExe} was not built with examples/kit-check/upscaling/dlss-pc.cmake`);
  if (!existsSync(join(dirname(playerExe), 'licenses/streamline.txt')))
    throw Error('Missing staged Streamline MIT notice beside built player');

  // Start the strict post-build (<15 minute) deadline now.
  const postBuildBegan = performance.now();
  const hardLimitMs = options.timeoutSeconds * 1000;
  const remainingMs = () => Math.max(1000, hardLimitMs - (performance.now() - postBuildBegan));
  hardTimer = setTimeout(() => {
    for (const child of activeChildren) killTree(child);
    failAndExit(`post-build ${options.timeoutSeconds}s deadline expired`);
    process.exit(1);
  }, hardLimitMs);

  const playerFolder = dirname(playerExe);
  let observedAdapter = preflight.info.gpuName || '';
  const shutdownFailures = [];

  const invokeRun = async ({
    scene, labelPrefix, provider, modes, width, height, frames, otherFrames = 0,
    captures, referenceFrames = [], motion = 'moving', cutFrame = 0, resizeMid = null, reversedDepth = false,
    hdrOff = false, checkAutomatic = false, checkOneSample = false, memorySoak = false,
    control = null, runtimeDir = null, allowLargeDxgi = false, runTag,
  }) => {
    const runOut = join(outDir, 'runs', runTag || `${labelPrefix}-${provider}`);
    const args = [
      playerFolder,
      runOut,
      '--scene', scene,
      '--label', labelPrefix,
      '--provider', provider,
      '--modes', modes.join(','),
      '--motion', motion,
      '--width', String(width),
      '--height', String(height),
      '--frames', String(frames),
      '--captures', captures.join(','),
      '--debug',
      '--timeout', String(Math.min(180, Math.max(30, Math.floor(remainingMs() / 1000)))),
    ];
    if (otherFrames) args.push('--other-frames', String(otherFrames));
    if (referenceFrames.length) args.push('--reference64', referenceFrames.join(','));
    if (cutFrame) args.push('--cut-frame', String(cutFrame));
    if (resizeMid) args.push('--resize-mid', resizeMid);
    if (reversedDepth) args.push('--reversed-depth');
    if (hdrOff) args.push('--hdr-off');
    if (checkAutomatic) args.push('--check-automatic');
    if (checkOneSample) args.push('--check-one-sample');
    if (memorySoak) args.push('--memory-soak');
    if (allowLargeDxgi) args.push('--allow-large-dxgi');
    if (control) args.push('--control', control);
    if (provider === 'dlss' || provider === 'dlss-fallback') {
      args.push('--runtime', runtimeDir || staged.runtimeDir, '--engine-version', options.engineVersion);
      if (options.appId) args.push('--app-id', String(options.appId));
      else if (options.projectId) args.push('--project-id', options.projectId);
    }
    let report = 'run.json';
    try {
      // Queue waits count toward the same deadline. A launcher must forward
      // the player arguments and exit status unchanged.
      const command = options.launcher ? process.execPath : playerExe;
      const argv = options.launcher ? [resolve(options.launcher), playerExe, ...args] : args;
      await runBounded(command, argv, {
        cwd: playerFolder,
        env: process.env,
        timeoutMs: Math.min(200000, remainingMs()),
        logLines,
      });
    } catch (error) {
      // Exit 125 is reserved for the shutdown watchdog after the last capture.
      // Record a hard failure and keep measuring independent runs in fresh processes.
      if (error.exitCode !== 125 || provider !== 'dlss' || !existsSync(join(runOut, 'captured.json'))) throw error;
      shutdownFailures.push(runTag || `${labelPrefix}-${provider}`);
      report = 'captured.json';
    }
    const runJson = JSON.parse(readFileSync(join(runOut, report), 'utf8'));
    if (runJson.adapter) observedAdapter = runJson.adapter;
    const entries = runJson.runs.map(summary => {
      const frameRows = JSON.parse(readFileSync(join(runOut, `${summary.label}-frames.json`), 'utf8'));
      const trace = JSON.parse(readFileSync(join(runOut, `${summary.label}-trace.json`), 'utf8'));
      const profilePath = join(runOut, `${summary.label}-profile.json`);
      const profile = existsSync(profilePath) ? JSON.parse(readFileSync(profilePath, 'utf8')) : null;
      const timings = extractTimings(trace, frameRows, profile, provider);
      const copiedPictures = [];
      for (const file of summary.pictures ?? []) {
        const src = join(runOut, 'pictures', file);
        const dst = join(outDir, 'pictures', file);
        writeFileSync(dst, readFileSync(src));
        copiedPictures.push(file);
      }
      return { ...summary, frames: frameRows, timings, pictures: copiedPictures };
    });
    return { ...runJson, entries, runOut };
  };

  // Helper to read decoded PNGs with cache.
  const pngCache = new Map();
  const loadPng = (fileName) => {
    const full = join(outDir, 'pictures', fileName);
    if (!existsSync(full)) return null;
    if (!pngCache.has(full)) pngCache.set(full, decodePng(readFileSync(full)));
    return pngCache.get(full);
  };
  const frameFile = (prefix, tag, frame) => `${prefix}-${tag}-${String(frame).padStart(2, '0')}.png`;

  // 4. Execute requested scenes (Native 4x, Built-in FSR, NVIDIA DLSS).
  const sceneResults = [];
  const pictureMetrics = {};
  const sheetRows = [];

  for (const id of selectedIds) {
    // Keep only this scene's working set. The sheet holds its own selected pictures.
    pngCache.clear();
    const spec = proofById.get(id) ?? {
      id,
      scene: id,
      motion: 'moving',
      modes: options.modes,
      frames: options.frames,
      otherFrames: id === 'starter' ? 0 : options.otherFrames,
      hdrOff: id !== 'hdr-output',
      checkAutomatic: id === 'starter',
      checkOneSample: id === 'starter',
      expectTarget: id === 'hud-feed',
    };
    const sceneModes = id === 'starter-moving' ? options.modes : spec.modes;
    const frames = id === 'starter-moving' ? options.frames : spec.frames;
    const otherFrames = spec.otherFrames ?? 0;
    const baseCaptures = Array.from(new Set([
      Math.min(8, frames),
      ...(spec.cutFrame ? [spec.cutFrame] : []),
      ...(otherFrames ? [Math.max(1, otherFrames - 1), otherFrames] : []),
      Math.max(1, frames - 1),
      frames,
    ])).sort((a, b) => a - b);

    const common = {
      scene: spec.scene,
      labelPrefix: spec.id,
      modes: sceneModes,
      width: options.width,
      height: options.height,
      frames,
      otherFrames,
      captures: baseCaptures,
      motion: spec.motion ?? 'moving',
      cutFrame: spec.cutFrame ?? 0,
      resizeMid: spec.resizeMid ?? null,
      reversedDepth: Boolean(spec.reversedDepth),
      hdrOff: Boolean(spec.hdrOff),
    };

    const lastFrame = mode => otherFrames && mode !== 'quality' && spec.scene !== 'starter' ? otherFrames : frames;
    const referenceFrames = [...new Set(sceneModes.flatMap(mode => [lastFrame(mode) - 1, lastFrame(mode)]))];
    const nativeRun = await invokeRun({
      ...common, provider: 'native', frames: Math.max(frames, ...referenceFrames),
      checkOneSample: Boolean(spec.checkOneSample), referenceFrames,
    });
    const fsrRun = await invokeRun({ ...common, provider: 'fsr' });
    const dlssRun = await invokeRun({ ...common, provider: 'dlss', checkAutomatic: Boolean(spec.checkAutomatic) });

    const fallback = dlssRun.fallback ?? fsrRun.fallback ?? nativeRun.fallback ?? null;
    sceneResults.push({
      name: spec.id,
      fallback,
      modes: sceneModes,
      width: options.width,
      height: options.height,
      hdrOff: Boolean(spec.hdrOff),
      reversedDepth: Boolean(spec.reversedDepth),
      expectCut: Boolean(spec.expectCut),
      expectResize: Boolean(spec.expectResize),
      expectTarget: Boolean(spec.expectTarget),
      runs: [nativeRun, fsrRun, dlssRun],
    });

    pictureMetrics[spec.id] = {};
    const fixed = new Map();
    const reference64 = frame => {
      if (!fixed.has(frame)) {
        const bytes = readFileSync(join(nativeRun.runOut, `reference64-${frame}.rgba16`));
        fixed.set(frame, decodeReference64(bytes, options.width, options.height));
      }
      return fixed.get(frame);
    };
    for (const mode of sceneModes) {
      const fCurr = lastFrame(mode);
      const fPrev = Math.max(1, fCurr - 1);
      const refCurr = loadPng(frameFile(spec.id, 'native-4x', fCurr));
      const fsrCurr = loadPng(frameFile(spec.id, `fsr-${mode}`, fCurr));
      const dlssCurr = loadPng(frameFile(spec.id, `dlss-${mode}`, fCurr));
      if (refCurr && fsrCurr && dlssCurr) {
        const refPrev = loadPng(frameFile(spec.id, 'native-4x', fPrev));
        const fsrPrev = loadPng(frameFile(spec.id, `fsr-${mode}`, fPrev));
        const dlssPrev = loadPng(frameFile(spec.id, `dlss-${mode}`, fPrev));
        const measure = (prev, curr, before, now) => {
          const metric = compareRgbaPictures(curr, now);
          if (prev && before && fPrev !== fCurr)
            metric.temporalRmsCode = compareTemporalRgba(prev, curr, before, now);
          return metric;
        };
        const meanPrev = reference64(fPrev), meanCurr = reference64(fCurr);
        pictureMetrics[spec.id][mode] = {
          frame: fCurr,
          dlssVsNative4x: measure(dlssPrev, dlssCurr, refPrev, refCurr),
          fsrVsNative4x: measure(fsrPrev, fsrCurr, refPrev, refCurr),
          dlssVsFixed64: measure(dlssPrev, dlssCurr, meanPrev, meanCurr),
          fsrVsFixed64: measure(fsrPrev, fsrCurr, meanPrev, meanCurr),
          dlssVsFsr: compareRgbaPictures(dlssCurr, fsrCurr),
        };
        if ((mode === 'quality' || (spec.id === 'starter-moving' && mode === 'performance')) && sheetRows.length < 10) {
          sheetRows.push({ label: `${spec.id}/${mode}`, native: refCurr, fsr: fsrCurr, dlss: dlssCurr });
        }
      }
    }
  }

  // Save the comparison before the soak and timings so a late failure still
  // leaves the original captures available for inspection.
  const sheetFile = 'comparison-sheet.png';
  if (sheetRows.length) {
    writeFileSync(join(outDir, sheetFile), encodePng(makeComparisonSheet(sheetRows)));
    sheetRows.length = 0;
  }

  // 5. Three negative controls (wrong jitter sign, wrong motion scale, wrong depth direction).
  pngCache.clear();
  const controls = [];
  const controlRefScene = selectedIds.includes('starter-moving') ? 'starter-moving' : selectedIds[0];
  const controlFrames = controlRefScene === 'starter-moving' ? options.frames : 24;
  const controlPrev = Math.max(1, controlFrames - 1);
  if (isProofMode) {
    const refCurr = loadPng(frameFile(controlRefScene, 'native-4x', controlFrames));
    const refPrev = loadPng(frameFile(controlRefScene, 'native-4x', controlPrev));
    const fsrMetric = pictureMetrics[controlRefScene]?.quality?.fsrVsNative4x ?? null;
    for (const control of REQUIRED_CONTROLS) {
      const ctrlPrefix = `control-${control}`;
      const ctrlRun = await invokeRun({
        scene: 'starter',
        labelPrefix: ctrlPrefix,
        provider: 'dlss',
        modes: ['quality'],
        width: options.width,
        height: options.height,
        frames: controlFrames,
        captures: [controlPrev, controlFrames],
        motion: 'moving',
        hdrOff: true,
        control,
        runTag: ctrlPrefix,
      });
      const entry = ctrlRun.entries[0] ?? null;
      const candCurr = loadPng(frameFile(ctrlPrefix, 'dlss-quality', controlFrames));
      const candPrev = loadPng(frameFile(ctrlPrefix, 'dlss-quality', controlPrev));
      let dlssVsNative4x = null;
      if (candCurr && refCurr) {
        dlssVsNative4x = compareRgbaPictures(candCurr, refCurr);
        if (candPrev && refPrev && controlPrev !== controlFrames) {
          dlssVsNative4x.temporalRmsCode = compareTemporalRgba(candPrev, candCurr, refPrev, refCurr);
        }
      }
      controls.push({
        control,
        debugMessages: ctrlRun.debugMessages,
        controlIntercepts: ctrlRun.controlIntercepts,
        entry,
        dlssVsNative4x,
        fsrVsNative4x: fsrMetric,
      });
    }
  }

  // 6. Missing-file and wrong-file fallback checks on the RTX PC.
  pngCache.clear();
  const fallbacks = [];
  if (isProofMode) {
    for (const [name, expectedReason] of [['missing-file', 'filesMissing'], ['wrong-file', 'signatureRejected']]) {
      const badDir = stageFaultyRuntime(name, join(runtimeRoot, `faulty-${name}`));
      const fbRun = await invokeRun({
        scene: 'starter',
        labelPrefix: `fallback-${name}`,
        provider: 'dlss-fallback',
        modes: ['quality'],
        width: options.width,
        height: options.height,
        frames: 8,
        captures: [8],
        motion: 'still',
        hdrOff: true,
        runtimeDir: badDir,
        runTag: `fallback-${name}`,
      });
      fallbacks.push({
        name,
        expectedReason,
        debugMessages: fbRun.debugMessages,
        entry: fbRun.entries[0] ?? null,
      });
    }
  }

  // 7. 500-frame memory non-growth soak.
  let memorySoak = null;
  if (isProofMode) {
    const soakRun = await invokeRun({
      scene: 'starter',
      labelPrefix: 'memory-500',
      provider: 'dlss',
      modes: ['quality'],
      width: options.width,
      height: options.height,
      frames: 500,
      captures: [16, 500],
      motion: 'moving',
      hdrOff: true,
      memorySoak: true,
      runTag: 'memory-500',
    });
    memorySoak = { debugMessages: soakRun.debugMessages, entry: soakRun.entries[0] ?? null };
  }

  // 8. Dedicated 1440p and 4K GPU timing passes (Native 4x, Native 1x, FSR Quality, DLSS Quality).
  const resolutionTimings = {};
  if (isProofMode) {
    for (const [tag, rw, rh, allowLargeDxgi] of [['1440p', 2560, 1440, false], ['4k', 3840, 2160, true]]) {
      const timingCommon = {
        scene: 'starter',
        labelPrefix: `timing-${tag}`,
        modes: ['quality'],
        width: rw,
        height: rh,
        frames: 40,
        captures: [40],
        motion: 'moving',
        hdrOff: true,
        allowLargeDxgi,
      };
      const tNative = await invokeRun({ ...timingCommon, provider: 'native', checkOneSample: true, runTag: `timing-${tag}-native` });
      const tFsr = await invokeRun({ ...timingCommon, provider: 'fsr', runTag: `timing-${tag}-fsr` });
      const tDlss = await invokeRun({ ...timingCommon, provider: 'dlss', runTag: `timing-${tag}-dlss` });
      resolutionTimings[tag] = { runs: [tNative, tFsr, tDlss] };
    }
  }

  const verdict = evaluateDlssPcResults({
    adapter: observedAdapter,
    driverVersion: preflight.info.driverVersion,
    streamlineVersion: staged.streamlineVersion || preflight.info.streamlineVersion,
    dlssVersion: staged.dlssVersion || preflight.info.dlssVersion,
    width: options.width,
    height: options.height,
    modes: options.modes,
    scenes: sceneResults,
    pictureMetrics,
    controls,
    fallbacks,
    memorySoak,
    resolutionTimings,
    shutdownFailures,
    outDir,
  });

  const elapsedSeconds = Number(((performance.now() - postBuildBegan) / 1000).toFixed(2));
  const reportText = formatReportTxt({ verdict, elapsedSeconds, sheetFile });
  writeFileSync(join(outDir, 'report.txt'), reportText);
  writeFileSync(join(outDir, 'sequences.txt'), formatSequenceLines(verdict).join('\n') + '\n');
  writeFileSync(join(outDir, 'times.json'), JSON.stringify(verdict.times, null, 2) + '\n');
  writeFileSync(join(outDir, 'memory.json'), JSON.stringify(verdict.memory, null, 2) + '\n');
  writeFileSync(join(outDir, 'metrics.json'), JSON.stringify(pictureMetrics, null, 2) + '\n');
  writeFileSync(join(outDir, 'report.json'), JSON.stringify({
    ok: verdict.ok,
    summary: verdict.summaryLine,
    reasons: verdict.reasons,
    adapter: observedAdapter,
    driverVersion: preflight.info.driverVersion,
    streamlineVersion: staged.streamlineVersion,
    dlssVersion: staged.dlssVersion,
    width: options.width,
    height: options.height,
    modes: options.modes,
    scenes: selectedIds,
    debugMessages: verdict.totalDebugMessages,
    peakBytes: verdict.peakBytes,
    peakUsed: verdict.peakUsed,
    memoryDelta500Bytes: verdict.memoryDelta500Bytes,
    elapsedSeconds,
    comparisonSheet: sheetFile,
    controls: verdict.controlResults,
    referencePolicy: verdict.referencePolicy,
    sequenceChecks: verdict.sequenceChecks,
    sdk: {
      offlineInterfacesUsed: Boolean(discovered.interfaceDir),
      sharedNotice: discovered.sharedNotice,
      files: staged.manifest.files,
    },
    times: verdict.times,
    memory: verdict.memory,
    metrics: pictureMetrics,
  }, null, 2) + '\n');
  writeFileSync(join(outDir, 'summary.txt'), verdict.summaryLine + '\n');
  writeFileSync(join(outDir, 'dlss-pc.log'), logLines.join(''));
  console.log(verdict.summaryLine);
  process.exitCode = verdict.ok ? 0 : 1;
} catch (error) {
  failAndExit(error?.message ?? String(error));
} finally {
  if (hardTimer) clearTimeout(hardTimer);
  for (const child of activeChildren) killTree(child);
  if (runtimeRoot && existsSync(runtimeRoot)) {
    try { rmSync(runtimeRoot, { recursive: true, force: true, maxRetries: 5 }); } catch { /* best effort */ }
  }
}
