// SPDX-License-Identifier: MIT
// ./dev measure: plays the same frames several times and reports their duration. To compare with an earlier build it
// plays both in turns, because a warm computer is slower than a cold one. When the runs differ too much among
// themselves for an answer, it reports "cannot tell".
import { cpSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import {
  MAX_KEPT_RUNS, acquireProjectLock, buildPlayer, defaultShotTarget, fitJsonBudget, markAutoRunDir, pruneRunDirs,
  runDoctor, runWindowsPlayer, setupProblemsFor,
  TIME_LIMIT,
} from './agent.mjs';
import { runWebMeasure } from './browser.mjs';
import { ProblemError, boundProblems, makeProblem, problemFromError, writeLogFile } from './errors.mjs';
import { compileScript, loadScript } from './script.mjs';

export const DEFAULT_RUNS = 6, DEFAULT_FRAMES = 300, WARM_FRAMES = 60, DEFAULT_TOLERANCE = 5;
const FLOOR_MS = 0.2; // Differences below this are treated as noise, regardless of their share. About 1% of a frame.
const PART_MS = 0.05; // The same threshold for one part of the frame.
const round = (value) => Math.round(value * 1000) / 1000;
const sorted = (values) => [...values].sort((a, b) => a - b);
export const median = (values) => {
  const list = sorted(values), half = list.length >> 1;
  return list.length % 2 ? list[half] : (list[half - 1] + list[half]) / 2;
};
const percentile = (values, share) => sorted(values)[Math.max(0, Math.ceil(values.length * share) - 1)];

/** One run, from the table and the summary that the profiler wrote. */
export function readRun({ table, summary, warm = WARM_FRAMES }) {
  const [head, ...lines] = table.trim().split('\n');
  const columns = head.split(',').slice(0, 5);
  if (columns.join() !== 'frame,ms,cpu_ms,gpu_ms,hitch') throw new Error('The profiler wrote an unknown table.');
  const rows = lines.map((line) => line.split(',', 5)).filter(([frame]) => Number(frame) > warm);
  if (!rows.length) throw new Error('The profiler recorded no frames.');
  const times = (at) => {
    const values = rows.map((row) => row[at]).filter((text) => text !== '').map(Number);
    return values.length < rows.length / 2 ? null
      : { medianMs: round(median(values)), p95Ms: round(percentile(values, 0.95)), p99Ms: round(percentile(values, 0.99)) };
  };
  const parts = {};
  for (const [kind, list] of [['cpu', summary.game], ['gpu', summary.graphics]]) {
    const path = [];
    for (const { name, depth, ms, wait } of list ?? []) {
      path.length = depth;
      path.push(name);
      if (!wait && depth < 3) parts[`${kind}: ${path.join(' > ')}`] = ms;
    }
  }
  return { frames: rows.length, frame: times(1), cpu: times(2), gpu: times(3), hitches: rows.filter((row) => row[4] === '1').length, parts };
}

/** How many of the smallest and largest of n values lie outside the range that holds the true middle in 19 of 20 cases. */
export function outside(n) {
  let ways = 1, below = 0, count = 0;
  for (let k = 0; k < n / 2; ++k) {
    below += ways;
    if (2 * below / 2 ** n > 0.05) break;
    count = k;
    ways = ways * (n - k) / (k + 1);
  }
  return count;
}

/**
 * Compares runs that were played in turns, each with its neighbour. What slows both, such as heat, falls out. The
 * range holds the true change in 19 of 20 cases, and only when all of it is on one side is there a change.
 */
export function judge(before, now, tolerance = DEFAULT_TOLERANCE) {
  const share = tolerance / 100, was = median(before), is = median(now);
  const changes = sorted(now.map((value, i) => value / before[i] - 1)), differences = sorted(now.map((value, i) => value - before[i]));
  const skip = outside(now.length), last = now.length - 1 - skip;
  const change = median(changes), low = changes[skip], high = changes[last], difference = median(differences);
  const small = Math.max(Math.abs(differences[skip]), Math.abs(differences[last])) <= FLOOR_MS;
  const verdict = small || (low >= -share && high <= share) ? 'same'
    : low > 0 && change > share && difference > FLOOR_MS ? 'slower'
      : high < 0 && change < -share && difference < -FLOOR_MS ? 'faster' : 'cannot tell';
  const percent = (value) => Math.round(value * 1000) / 10;
  return { beforeMs: round(was), nowMs: round(is), changePercent: percent(change), fromPercent: percent(low), toPercent: percent(high), verdict };
}

const METRICS = [['processor, usual frame', 'cpu', 'medianMs'], ['processor, slow frame', 'cpu', 'p95Ms'],
  ['graphics card, usual frame', 'gpu', 'medianMs'], ['graphics card, slow frame', 'gpu', 'p95Ms']];
const has = (runs, kind) => runs.every((run) => run[kind]);

/** What changed between two builds. The parts are those whose time changed in every pair, the largest first. */
export function compareRuns(before, now, tolerance = DEFAULT_TOLERANCE) {
  const metrics = METRICS.filter(([, kind]) => has(before, kind) && has(now, kind))
    .map(([name, kind, value]) => ({ name, ...judge(before.map((run) => run[kind][value]), now.map((run) => run[kind][value]), tolerance) }));
  const parts = [];
  for (const name of new Set([...before, ...now].flatMap((run) => Object.keys(run.parts)))) {
    const was = before.map((run) => run.parts[name] ?? 0), is = now.map((run) => run.parts[name] ?? 0);
    const each = is.map((value, i) => value - was[i]), difference = median(each);
    const apart = each.every((value) => value > 0) || each.every((value) => value < 0);
    if (apart && Math.abs(difference) > PART_MS) parts.push({ name, beforeMs: round(median(was)), nowMs: round(median(is)), differenceMs: round(difference) });
  }
  parts.sort((a, b) => Math.abs(b.differenceMs) - Math.abs(a.differenceMs));
  // The tail of the frame times varies strongly between runs. It can turn the result to slower, but not to uncertain.
  const usual = metrics.filter(({ name }) => name.endsWith('usual frame')).map(({ verdict }) => verdict);
  const verdict = metrics.some((metric) => metric.verdict === 'slower') ? 'slower' : ['cannot tell', 'faster'].find((word) => usual.includes(word)) ?? 'same';
  return { verdict, metrics, parts: parts.slice(0, 8) };
}

/** Whether the slow frames of both the processor and the graphics card stay inside the time for a frame. */
export function judgeBudget(runs, ms) {
  const values = ['cpu', 'gpu'].filter((kind) => has(runs, kind)).map((kind) => runs.map((run) => run[kind].p95Ms));
  const over = values.some((list) => list.every((value) => value > ms)), inside = values.every((list) => list.every((value) => value <= ms));
  return { ms, verdict: over ? 'over' : inside ? 'inside' : 'cannot tell', worstMs: round(Math.max(...values.map(median))) };
}

const summarize = (runs, kind) => !has(runs, kind) ? null
  : Object.fromEntries(['medianMs', 'p95Ms', 'p99Ms'].map((value) => [value, round(median(runs.map((run) => run[kind][value])))]));

/** Where ./dev measure --keep NAME puts a build. */
export const keptFolder = (project, target, name) => resolve(project, 'out/measure/kept', target, name);
const keptNames = (project, target) => {
  const folder = resolve(project, 'out/measure/kept', target);
  return existsSync(folder) ? readdirSync(folder) : [];
};

export async function runMeasure(project, context, options = {}) {
  const projectDir = resolve(project), log = options.log ?? (() => {});
  const target = options.web ? 'web' : options.windows ? 'windows' : defaultShotTarget();
  const runs = options.runs ?? DEFAULT_RUNS, tolerance = options.tolerance ?? DEFAULT_TOLERANCE;
  const locale = options.locale || process.env.RAYSYNAPSE_LOCALE || 'en-US';
  const outDir = options.out ? resolve(process.cwd(), options.out) : resolve(projectDir, 'out/measure', `${target}-${Date.now()}-${process.pid}`);
  const limit = options.timeout ?? TIME_LIMIT, playLimit = options.timeout ?? 600;
  let deadline = Date.now() + limit * 1000;
  const remaining = () => Math.max(1000, deadline - Date.now());
  const base = { command: 'measure', project: projectDir, target, outDir, timeoutSeconds: limit };
  const stop = (stage, problems, more = {}) => fitJsonBudget({ ok: false, ...base, stage, adapter: '', dropped: 0, ...more, problems });

  // Everything that can be wrong with the request comes before the build.
  let schedule = null, width = options.width ?? 1280, height = options.height ?? 720, quality = options.quality ?? 'high';
  const against = options.against && keptFolder(projectDir, target, options.against);
  try {
    if (options.input) {
      schedule = compileScript(loadScript(options.input, process.cwd()).data, options);
      ({ width, height, quality } = schedule);
      if (schedule.frames.length < 2 * WARM_FRAMES)
        throw new ProblemError('RS-SHOT-SCRIPT-INVALID', `The input script has ${schedule.frames.length} frames. A measurement needs ${2 * WARM_FRAMES}, and the first ${WARM_FRAMES} do not count.`, { stage: 'measure' });
    }
    if (against && !existsSync(against)) {
      const names = keptNames(projectDir, target);
      throw new ProblemError('RS-MEASURE-KEPT', `No build of the ${target} player is kept as "${options.against}". ${names.length ? `Kept: ${names.join(', ')}.` : 'None is kept yet.'}`, { stage: 'measure', file: against });
    }
  } catch (error) {
    return stop('measure', [problemFromError(error, 'measure', 'RS-MEASURE-KEPT')]);
  }
  const total = schedule ? schedule.frames.length : (options.frames ?? DEFAULT_FRAMES) + WARM_FRAMES;

  const lock = acquireProjectLock(projectDir, 'measure');
  try {
    if (!options.out) {
      const deletedRuns = pruneRunDirs(resolve(projectDir, 'out/measure'), `${target}-`, MAX_KEPT_RUNS - 1, log);
      if (deletedRuns.length) base.deletedRuns = deletedRuns;
      markAutoRunDir(outDir);
    }
    const doctor = await runDoctor(projectDir, context);
    const setup = setupProblemsFor(doctor, target);
    if (setup.length) return stop('setup', setup);
    const logPath = join(outDir, `${target}.log`);
    const built = await buildPlayer(projectDir, context, target, {
      clean: Boolean(options.clean), capture: true, timeoutMs: remaining(), limitSeconds: limit, log, cachedVsEnv: doctor._vsEnv, cachedStudio: doctor._studio, logFile: logPath,
    });
    if (!built.ok) return stop(built.stage, built.problems, { dropped: built.dropped, ...(built.log ? { log: built.log } : {}) });
    if (options.timeout === undefined) deadline = Date.now() + playLimit * 1000; // A long first build leaves the runs their time.

    mkdirSync(outDir, { recursive: true });
    const file = join(outDir, '.schedule.txt'), reportPath = join(outDir, '.report.json');
    if (schedule) writeFileSync(file, schedule.scheduleText.split('\n').map((line, at) => (at ? line.split(' ').slice(0, 4).join(' ') : line)).join('\n'));
    let adapter = '', software = false;
    const play = async (player, name) => {
      const folder = join(outDir, name);
      let result;
      if (target === 'web') {
        result = await runWebMeasure({
          player, frames: schedule ? schedule.frames.map(({ held, edges, look }) => [held, edges, ...look]) : total, seconds: 1 / (schedule?.fps ?? 60),
          warm: WARM_FRAMES, width, height, quality, locale, timeoutMs: remaining(), limitSeconds: playLimit, browserInfo: doctor._browser,
        });
        if (result.ok) {
          mkdirSync(folder, { recursive: true });
          writeFileSync(join(folder, 'profile.json'), JSON.stringify(result.recording.summary));
          writeFileSync(join(folder, 'frames.csv'), result.recording.table);
          writeFileSync(join(folder, 'trace.json'), result.recording.trace);
        }
      } else {
        result = await runWindowsPlayer({
          project: projectDir, player, reportPath, logPath, timeoutMs: remaining(), limitSeconds: playLimit, log: () => {}, locale,
          args: [...(schedule ? ['--script', file, '--out', outDir] : ['--smoke', String(total)]), '--size', `${width}x${height}`, '--quality', quality,
            '--report', reportPath, '--locale', locale, '--record', folder, '--warm', String(WARM_FRAMES)],
        });
      }
      adapter = result.adapter || adapter, software ||= Boolean(result.softwareAdapter) || /basic render/i.test(adapter);
      if (result.ok) return readRun({ summary: JSON.parse(readFileSync(join(folder, 'profile.json'), 'utf8')), table: readFileSync(join(folder, 'frames.csv'), 'utf8') });
      const bounded = boundProblems(result.problems);
      throw Object.assign(new Error('stopped'), { report: stop(result.stage, bounded.problems, { adapter, dropped: bounded.dropped, log: result.log ?? writeLogFile(logPath, result.rawLog || '') }) });
    };
    const measured = [], earlier = [];
    try {
      for (let i = 0; i < runs; ++i) {
        log(against ? `Pair ${i + 1} of ${runs}\n` : `Run ${i + 1} of ${runs}\n`);
        const now = async () => measured.push(await play(built.player, `run-${i + 1}`));
        const before = async () => earlier.push(await play(against, `${options.against}-${i + 1}`));
        // Alternate the order, so that the position within a pair does not bias the result.
        for (const turn of !against ? [now] : i % 2 ? [now, before] : [before, now]) await turn();
      }
    } catch (error) {
      if (error.report) return error.report;
      throw error;
    }

    const problems = [];
    let comparison = null, budget = null;
    if (against) {
      comparison = { name: options.against, tolerancePercent: tolerance, ...compareRuns(earlier, measured, tolerance) };
      if (comparison.verdict === 'slower') {
        const worst = comparison.metrics.filter(({ verdict }) => verdict === 'slower').sort((a, b) => b.changePercent - a.changePercent)[0];
        problems.push(makeProblem('RS-MEASURE-SLOWER', { stage: 'measure', message: `Slower than "${options.against}": ${worst.name}, ${worst.beforeMs} ms before and ${worst.nowMs} ms now.` }));
      }
    }
    if (options.budget) {
      budget = judgeBudget(measured, options.budget);
      if (budget.verdict === 'over') problems.push(makeProblem('RS-MEASURE-BUDGET', { stage: 'measure', message: `Slow frames take ${budget.worstMs} ms. The budget is ${budget.ms} ms.` }));
    }
    const kept = options.keep && keptFolder(projectDir, target, options.keep);
    if (kept) {
      rmSync(kept, { recursive: true, force: true });
      cpSync(built.player, kept, { recursive: true });
    }
    return fitJsonBudget({
      ok: !problems.length, ...base, stage: problems.length ? 'measure' : null, adapter, ...(software ? { softwareAdapter: true } : {}),
      width, height, quality, frames: total - WARM_FRAMES, runs,
      frame: summarize(measured, 'frame'), cpu: summarize(measured, 'cpu'), gpu: summarize(measured, 'gpu'),
      hitches: median(measured.map((run) => run.hitches)),
      ...(comparison ? { against: comparison } : {}), ...(budget ? { budget } : {}), ...(kept ? { kept } : {}), dropped: 0, problems,
    });
  } finally {
    lock.release();
  }
}

export function formatMeasureText(report) {
  const lines = [];
  if (report.cpu) {
    const line = (name, times) => `  ${name.padEnd(14)} ${times ? `${String(times.medianMs).padStart(7)} ms usual   ${String(times.p95Ms).padStart(7)} ms slow   ${String(times.p99Ms).padStart(7)} ms slowest 1%` : 'not measured here'}`;
    lines.push(`${report.runs} runs of ${report.frames} frames, ${report.width}x${report.height}, ${report.quality}, ${report.adapter}${report.softwareAdapter ? ' [drawn by the processor, so the times say little]' : ''}`,
      line('Processor', report.cpu), line('Graphics card', report.gpu), line('Whole frame', report.frame));
  }
  if (report.against?.metrics) {
    lines.push('', `Compared with "${report.against.name}", played in turns: ${report.against.verdict.toUpperCase()}`);
    for (const m of report.against.metrics)
      lines.push(`  ${m.name.padEnd(28)} ${String(m.beforeMs).padStart(7)} -> ${String(m.nowMs).padStart(7)} ms   ${(m.changePercent > 0 ? '+' : '') + m.changePercent}% (${m.fromPercent}% to ${m.toPercent}%)   ${m.verdict}`);
    for (const p of report.against.parts) lines.push(`  ${p.name}: ${p.beforeMs} -> ${p.nowMs} ms`);
  }
  if (report.budget) lines.push('', `Budget ${report.budget.ms} ms: ${report.budget.verdict}`);
  if (report.against?.verdict === 'cannot tell') lines.push('  The runs differ too much. More of them narrow the range: --runs 12');
  if (report.kept) lines.push('', `Kept in ${report.kept}`);
  for (const p of report.problems) lines.push(`[${p.code}] ${p.message}${p.fix ? `\n  Fix: ${p.fix}` : ''}`);
  if (report.log) lines.push(`Log: ${report.log}`);
  else if (report.cpu) lines.push(`Traces for Perfetto and a table of every frame: ${report.outDir}`);
  return lines.join('\n').trim();
}
