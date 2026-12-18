#!/usr/bin/env node
// Reconcile the records of one completed timing or control run.
import { isDeepStrictEqual } from 'node:util';
import { sha, summary } from './verify.mjs';
import fs from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

export const OVERRUN_MS = 33;
export const USAGE = 'Usage: node examples/model-viewer/metrics/spikes.mjs <run-dir> [--compact]';
const NAME_RE = /^[a-z0-9][a-z0-9-]{0,40}$/;
const GPU_KEYS = ['gpuMs', 'lightMs', 'sceneMs', 'resolveMs'];
const isObj = v => Boolean(v) && typeof v === 'object' && !Array.isArray(v);
const isNonNeg = v => typeof v === 'number' && Number.isFinite(v) && v >= 0;
const isInt = (v, min = 0, max = Number.MAX_SAFE_INTEGER) => Number.isSafeInteger(v) && v >= min && v <= max;
const uniq = a => Array.isArray(a) && a.length > 0 && new Set(a).size === a.length;

function readJsonSafe(root, parts) {
  let cur = root;
  for (const part of parts) {
    if (typeof part !== 'string' || !part || part === '.' || part === '..' || /[/\\]/.test(part))
      throw new Error(`Invalid path segment: ${part}`);
    const next = path.resolve(cur, part), rel = path.relative(root, next);
    if (!rel || rel.startsWith('..') || path.isAbsolute(rel)) throw new Error(`Path escapes run dir: ${part}`);
    if (fs.lstatSync(next).isSymbolicLink()) throw new Error(`Refusing symlink inside run dir: ${rel}`);
    cur = next;
  }
  return JSON.parse(fs.readFileSync(cur, 'utf8'));
}

function parseInputs(inputs) {
  if (!isObj(inputs)) throw new Error('inputs.json must be an object');
  const { mode, trace = false, warm, frames, trials, apis, requested, routeSteps, hashRoute } = inputs;
  if (mode !== 'timing' && mode !== 'control') throw new Error(`Unsupported run mode: ${mode}`);
  if (typeof trace !== 'boolean') throw new Error('inputs.json: trace must be boolean');
  if (!isInt(warm, 0, 600) || !isInt(frames, 1, 3600) || !isInt(trials, 1, 12)) throw new Error('inputs.json: invalid warm, frames, or trials');
  if (!uniq(apis) || apis.some(a => a !== 'native' && a !== 'web')) throw new Error('inputs.json: invalid apis');
  if (trace && (mode !== 'timing' || !apis.includes('web'))) throw new Error('inputs.json: trace requires timing mode with web api');
  if (!uniq(requested) || requested.some(n => typeof n !== 'string' || !NAME_RE.test(n))) throw new Error('inputs.json: invalid requested variants');
  const expected = [];
  for (const api of apis)
    for (let trial = 0; trial < trials; ++trial) {
      const order = trial % 2 ? [...requested].reverse() : [...requested];
      order.forEach((name, orderPosition) => expected.push({ api, name, label: `trial-${trial}`, trial, order, orderPosition }));
    }
  if (!Array.isArray(routeSteps) || routeSteps.length !== warm + frames ||
      routeSteps.some(s => !isInt(s?.tick, 0, 24000)) || sha(JSON.stringify(routeSteps)) !== hashRoute)
    throw new Error('inputs.json: invalid or changed camera route');
  return { mode, trace, warm, frames, expected, routeSteps };
}

function checkRecord(rec, exp, cfg, ctx) {
  if (!isObj(rec) || rec.api !== exp.api || rec.name !== exp.name || rec.label !== exp.label ||
      rec.profile !== cfg.mode || rec.warmup !== cfg.warm || rec.sampleCount !== cfg.frames || !isNonNeg(rec.setupMs))
    throw new Error(`${ctx}: record mismatch for ${exp.api}-${exp.name}-${exp.label}`);
}

function validateRow(r, i, wantGpu, tick) {
  if (!isObj(r) || !isNonNeg(r.cpuMs) || !isNonNeg(r.wallMs) || r.wallMs < r.cpuMs) throw new Error(`Frame ${i}: invalid cpuMs/wallMs`);
  if (!isNonNeg(r.view?.seconds) || Math.abs(r.view.seconds - tick / 60) > 4e-5 ||
      typeof r.view.historyReset !== 'boolean') throw new Error(`Frame ${i}: invalid view or tick`);
  if (wantGpu) {
    for (const k of GPU_KEYS) if (!isNonNeg(r[k])) throw new Error(`Frame ${i}: missing or invalid ${k}`);
    if (!(r.gpuMs > 0) || r.gpuMs + 1e-5 < r.lightMs + r.sceneMs + r.resolveMs) throw new Error(`Frame ${i}: inconsistent GPU pass timings`);
    if (!isInt(r.videoBytes, 1)) throw new Error(`Frame ${i}: invalid videoBytes`);
  } else for (const k of [...GPU_KEYS, 'videoBytes']) if (k in r) throw new Error(`Frame ${i}: unexpected ${k} in control trial`);
  if (!('queue' in r) || r.queue === undefined) return false;
  const q = r.queue;
  if (!isObj(q) || !isInt(q.writeCalls) || !isInt(q.submitCalls) || !isInt(q.writeInvalidCalls) ||
      !isNonNeg(q.writeMs) || !isNonNeg(q.submitMs) || typeof q.issued !== 'number' || !Number.isFinite(q.issued) || q.issued <= 0)
    throw new Error(`Frame ${i}: missing or invalid queue counters`);
  if (q.writeInvalidCalls === 0 ? !isInt(q.writeBytes) : q.writeBytes !== null) throw new Error(`Frame ${i}: inconsistent queue.writeBytes`);
  return true;
}

function pickSpike(rows, warmup, metric, hasGpu, hasQueue) {
  let maxVal = -Infinity, tied = [];
  for (let i = warmup; i < rows.length; ++i) {
    const v = rows[i][metric];
    if (v > maxVal) { maxVal = v; tied = [i]; } else if (v === maxVal) tied.push(i);
  }
  const peak = tied[0], neighbors = [];
  for (let j = Math.max(warmup, peak - 2); j <= Math.min(rows.length - 1, peak + 2); ++j) {
    const r = rows[j], q = r.queue;
    const item = {
      frameIndex: j, measuredIndex: j - warmup, offset: j - peak,
      seconds: r.view.seconds,
      historyReset: r.view.historyReset,
      cpuMs: r.cpuMs, wallMs: r.wallMs,
    };
    if (hasGpu) Object.assign(item, { gpuMs: r.gpuMs, passes: { lightMs: r.lightMs, sceneMs: r.sceneMs, resolveMs: r.resolveMs }, videoBytes: r.videoBytes });
    if (hasQueue) item.queue = { writeCalls: q.writeCalls, writeBytes: q.writeBytes, writeInvalidCalls: q.writeInvalidCalls, writeMs: q.writeMs, submitCalls: q.submitCalls, submitMs: q.submitMs, issued: q.issued };
    neighbors.push(item);
  }
  return { status: 'measured', frameIndex: peak, measuredIndex: peak - warmup, valueMs: maxVal, tiedFrameIndices: tied, overrun33ms: maxVal > OVERRUN_MS, neighbors };
}

function overruns(rows, warmup, metric) {
  const frameIndices = [];
  for (let i = warmup; i < rows.length; ++i) if (rows[i][metric] > OVERRUN_MS) frameIndices.push(i);
  return { status: 'measured', count: frameIndices.length, frameIndices };
}
export function analyzeRunDir(runDir) {
  if (typeof runDir !== 'string' || !runDir) throw new Error('Expected run directory path');
  const root = path.resolve(runDir);
  if (!fs.lstatSync(root).isDirectory()) throw new Error('Run path must be a directory');
  const cfg = parseInputs(readJsonSafe(root, ['inputs.json'])), results = readJsonSafe(root, ['results.json']);
  if (!isObj(results) || results.mode !== cfg.mode || !Array.isArray(results.reports) || results.reports.length !== cfg.expected.length)
    throw new Error(`results.json: expected mode=${cfg.mode} with ${cfg.expected.length} trial reports`);
  const wantGpu = cfg.mode === 'timing', absentGpu = { status: 'absent', reason: 'no GPU timestamp samples in trial' };
  const trials = cfg.expected.map((exp, idx) => {
    const rep = results.reports[idx], { api, name, label, trial, order, orderPosition } = exp, dir = `${api}-${name}-${label}`;
    checkRecord(rep, exp, cfg, `results.json[${idx}]`);
    const sum = readJsonSafe(root, [dir, 'summary.json']), data = readJsonSafe(root, [dir, 'frames.json']);
    checkRecord(sum, exp, cfg, `${dir}/summary.json`);
    if (!isDeepStrictEqual(sum, rep)) throw new Error(`${dir}: summary.json differs from results.json`);
    if (!isObj(data) || !Array.isArray(data.rows) || data.rows.length !== cfg.warm + cfg.frames)
      throw new Error(`${dir}: invalid frames.json or row count`);
    if ((data.api !== undefined && data.api !== api) || (data.name !== undefined && data.name !== name) ||
        (data.label !== undefined && data.label !== label) || !isNonNeg(data.setupMs) || data.setupMs !== rep.setupMs)
      throw new Error(`${dir}: frames.json metadata mismatch`);
    const wantTrace = cfg.trace && api === 'web' && wantGpu, queueIssues = new Set(), queueIssueFrames = [];
    let queueCount = 0, prevIssued = null;
    for (let i = 0; i < data.rows.length; ++i) {
      if (!validateRow(data.rows[i], i, wantGpu, cfg.routeSteps[i].tick)) continue;
      queueCount++;
      if (i < cfg.warm) continue;
      const r = data.rows[i], q = r.queue, bad = [];
      if (!q.writeCalls || q.writeBytes === 0) bad.push('missing-writes');
      if (q.writeInvalidCalls > 0) bad.push('invalid-write-calls');
      if (q.submitCalls !== 1) bad.push('submit-count-mismatch');
      if (q.writeMs + q.submitMs > r.cpuMs + 0.05) bad.push('queue-exceeds-cpu');
      if (prevIssued !== null && q.issued < prevIssued) bad.push('non-monotonic-issued');
      prevIssued = q.issued;
      if (bad.length) { bad.forEach(b => queueIssues.add(b)); queueIssueFrames.push(i); }
    }
    if (queueCount !== 0 && queueCount !== data.rows.length) throw new Error(`${dir}: partial queue counters`);
    const hasQueue = queueCount === data.rows.length;
    if (wantTrace !== hasQueue) throw new Error(`${dir}: ${wantTrace ? 'missing requested' : 'unexpected'} queue trace counters`);
    const computed = summary(data.rows.slice(cfg.warm));
    if (!isDeepStrictEqual(rep.stats, computed)) throw new Error(`${dir}: frame statistics differ from report`);
    return {
      api, variant: name, label, trial, profile: cfg.mode, order, orderPosition, warmup: cfg.warm, sampleCount: cfg.frames,
      clocks: {
        gpu: wantGpu ? { status: 'measured', source: api === 'web' ? 'webgpu-timestamp-query' : 'd3d12-timestamp-query', passes: true }
          : { status: 'absent', source: null, passes: false, reason: 'no GPU timestamp samples in trial' },
        cpu: { status: 'measured', source: api === 'web' ? 'performance.now' : 'std::chrono::steady_clock' },
        wall: { status: 'measured', source: api === 'web' ? 'performance.now-onSubmittedWorkDone' : 'std::chrono::steady_clock-benchmarkWait' },
        queue: hasQueue ? { status: queueIssues.size ? 'unalignable' : 'measured', source: 'webgpu-queue-trace',
          wallTimeAlignment: 'unaligned-same-process-epoch-only', ...(queueIssues.size ? { reasons: [...queueIssues], frameIndices: queueIssueFrames } : {}) }
          : { status: 'absent', source: null, reason: 'no queue trace counters in trial' },
      },
      payload: wantGpu ? { status: 'measured', maxVideoBytes: computed.videoBytes.max, p95VideoBytes: computed.videoBytes.p95 }
        : { status: 'absent', reason: 'no videoBytes samples in trial' },
      overruns33ms: {
        gpuMs: wantGpu ? overruns(data.rows, cfg.warm, 'gpuMs') : { status: 'absent', count: null, frameIndices: [] },
        cpuMs: overruns(data.rows, cfg.warm, 'cpuMs'), wallMs: overruns(data.rows, cfg.warm, 'wallMs'),
      },
      spikes: {
        gpuMs: wantGpu ? pickSpike(data.rows, cfg.warm, 'gpuMs', true, hasQueue) : absentGpu,
        cpuMs: pickSpike(data.rows, cfg.warm, 'cpuMs', wantGpu, hasQueue), wallMs: pickSpike(data.rows, cfg.warm, 'wallMs', wantGpu, hasQueue),
      },
    };
  });
  return { schemaVersion: 1, mode: cfg.mode, trace: cfg.trace, overrunThresholdMs: OVERRUN_MS, clockAlignment: 'none-independent-per-domain-clocks', trialCount: trials.length, trials };
}
if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  const args = process.argv.slice(2), compact = args.includes('--compact'), pos = args.filter(a => a !== '--compact');
  if (pos.length !== 1 || pos[0] === '-h' || pos[0] === '--help' || args.some(a => a.startsWith('-') && a !== '--compact')) {
    console.error(USAGE); process.exitCode = 2;
  } else try { console.log(JSON.stringify(analyzeRunDir(pos[0]), null, compact ? 0 : 2)); }
  catch (err) { console.error(err.message); process.exitCode = 2; }
}
