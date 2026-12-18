import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { OVERRUN_MS, analyzeRunDir } from './spikes.mjs';
import { width, height, summary, budgets, sha } from './verify.mjs';

const CLI = fileURLToPath(new URL('./spikes.mjs', import.meta.url));

function makeRow(i, overrides = {}) {
  const { timing = true, queue = false, ...rest } = overrides;
  const row = {
    cpuMs: 1.5, wallMs: 8.0,
    view: { seconds: i / 60, historyReset: i === 0 },
  };
  if (timing) {
    Object.assign(row, { lightMs: 1.0, sceneMs: 4.0, resolveMs: 1.0, gpuMs: 6.5, videoBytes: 64 * 1024 * 1024 });
  }
  if (queue) {
    row.queue = {
      writeCalls: 4, writeBytes: 2048, writeInvalidCalls: 0,
      writeMs: 0.2, submitCalls: 1, submitMs: 0.3, issued: 1_700_000_000_000 + i * 16.6,
    };
  }
  return Object.assign(row, rest);
}

function withRunDir(setup, fn) {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'rs-spikes-'));
  try {
    setup(root);
    return fn(root);
  } finally {
    fs.rmSync(root, { recursive: true, force: true });
  }
}

function writeRun(root, opts = {}) {
  const {
    mode = 'timing', trace = false, warm = 2, frames = 6, trials = 1,
    apis = ['native'], requested = ['default'], setupMs = 12.5,
    makeRows, mutateTrial, mutateInputs, mutateResults,
  } = opts;
  const inputs = {
    mode, trace, samples: 1, warm, frames, trials, route: 'orbit', width, height,
    requested, apis,
  };
  inputs.routeSteps = Array.from({length: warm + frames}, (_, tick) => ({tick}));
  inputs.hashRoute = sha(JSON.stringify(inputs.routeSteps));
  if (mutateInputs) mutateInputs(inputs);
  fs.writeFileSync(path.join(root, 'inputs.json'), JSON.stringify(inputs, null, 2));

  const reports = [];
  for (const api of apis) {
    for (let trial = 0; trial < trials; ++trial) {
      const order = trial % 2 ? [...requested].reverse() : [...requested];
      for (const name of order) {
        const label = `trial-${trial}`;
        const wantQueue = trace && api === 'web' && mode === 'timing';
        const rows = makeRows
          ? makeRows({ api, name, trial, label, wantQueue })
          : Array.from({ length: warm + frames }, (_, i) => makeRow(i, { timing: mode === 'timing', queue: wantQueue }));
        const stats = summary(rows.slice(warm));
        const report = {
          api, name, label, profile: mode, warmup: warm, sampleCount: rows.length - warm,
          setupMs, output: [], stats, failures: budgets(stats),
        };
        const sum = structuredClone(report);
        const frameDoc = { setupMs, rows };
        const dir = path.join(root, `${api}-${name}-${label}`);
        fs.mkdirSync(dir, { recursive: true });
        if (mutateTrial) mutateTrial({ api, name, trial, label, dir, report, sum, frameDoc });
        fs.writeFileSync(path.join(dir, 'frames.json'), JSON.stringify(frameDoc, null, 2));
        fs.writeFileSync(path.join(dir, 'summary.json'), JSON.stringify(sum, null, 2));
        reports.push(report);
      }
    }
  }
  const results = { mode, preflight: [], reports, failures: 0 };
  if (mutateResults) mutateResults(results);
  fs.writeFileSync(path.join(root, 'results.json'), JSON.stringify(results, null, 2));
}

test('ordinary timing run: validates inputs/summary/alternating order, spikes, +/-2 neighbors, payload, overruns, and CLI', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'timing', trace: true, warm: 2, frames: 6, trials: 2,
      apis: ['native', 'web'], requested: ['default', 'viewer'],
      makeRows({ api, name, wantQueue }) {
        const rows = Array.from({ length: 8 }, (_, i) => makeRow(i, { timing: true, queue: wantQueue }));
        if (api === 'web' && name === 'default') {
          rows[4] = makeRow(4, { queue: true, lightMs: 4, sceneMs: 25, resolveMs: 6, gpuMs: 36.25, cpuMs: 5.5, wallMs: 39.5, videoBytes: 96 * 1024 * 1024 });
          rows[5] = makeRow(5, { queue: true, cpuMs: 11.2, wallMs: 18.0 });
        } else if (api === 'web' && name === 'viewer') {
          rows[3] = makeRow(3, { queue: true, gpuMs: 14.0, lightMs: 2, sceneMs: 9, resolveMs: 2.5, cpuMs: 2.8, wallMs: 16.0 });
        } else if (api === 'native' && name === 'default') {
          rows[6] = makeRow(6, { queue: false, lightMs: 2, sceneMs: 10, resolveMs: 2, gpuMs: 15.5, cpuMs: 3.1, wallMs: 17.2 });
        }
        return rows;
      },
    });
  }, root => {
    const report = analyzeRunDir(root);
    assert.equal(report.schemaVersion, 1);
    assert.equal(report.mode, 'timing');
    assert.equal(report.trace, true);
    assert.equal(report.overrunThresholdMs, OVERRUN_MS);
    assert.equal(report.clockAlignment, 'none-independent-per-domain-clocks');
    assert.equal(report.trialCount, 8);

    // Native trials: trial-0 forward, trial-1 reversed; queue clock explicitly absent even when trace=true
    const nat0 = report.trials[0];
    assert.equal(nat0.api, 'native');
    assert.deepEqual(nat0.order, ['default', 'viewer']);
    assert.equal(nat0.orderPosition, 0);
    assert.equal(nat0.clocks.gpu.source, 'd3d12-timestamp-query');
    assert.equal(nat0.clocks.queue.status, 'absent');
    assert.equal('queue' in nat0.spikes.gpuMs.neighbors[0], false);
    assert.deepEqual(report.trials[2].order, ['viewer', 'default']);
    assert.equal(report.trials[2].orderPosition, 0);
    assert.equal(report.trials[3].orderPosition, 1);

    // Web trial-0 default: traced queue counters, GPU/wall >33ms overrun, CPU peak on frame 5
    const web0 = report.trials[4];
    assert.equal(web0.api, 'web');
    assert.equal(web0.variant, 'default');
    assert.deepEqual(web0.order, ['default', 'viewer']);
    assert.equal(web0.orderPosition, 0);
    assert.equal(web0.trial, 0);
    assert.equal(web0.clocks.gpu.source, 'webgpu-timestamp-query');
    assert.equal(web0.clocks.queue.status, 'measured');
    assert.equal(web0.clocks.queue.wallTimeAlignment, 'unaligned-same-process-epoch-only');
    assert.deepEqual(web0.payload, { status: 'measured', maxVideoBytes: 96 * 1024 * 1024, p95VideoBytes: 96 * 1024 * 1024 });
    assert.deepEqual(web0.overruns33ms.gpuMs, { status: 'measured', count: 1, frameIndices: [4] });
    assert.deepEqual(web0.overruns33ms.cpuMs, { status: 'measured', count: 0, frameIndices: [] });
    assert.deepEqual(web0.overruns33ms.wallMs, { status: 'measured', count: 1, frameIndices: [4] });

    assert.equal(web0.spikes.gpuMs.frameIndex, 4);
    assert.equal(web0.spikes.gpuMs.measuredIndex, 2);
    assert.equal(web0.spikes.gpuMs.valueMs, 36.25);
    assert.equal(web0.spikes.gpuMs.overrun33ms, true);
    assert.deepEqual(web0.spikes.gpuMs.neighbors.map(n => n.frameIndex), [2, 3, 4, 5, 6]);
    assert.deepEqual(web0.spikes.gpuMs.neighbors.map(n => n.offset), [-2, -1, 0, 1, 2]);
    assert.deepEqual(web0.spikes.gpuMs.neighbors[2].passes, { lightMs: 4, sceneMs: 25, resolveMs: 6 });
    assert.equal(web0.spikes.gpuMs.neighbors[2].queue.writeBytes, 2048);
    assert.equal(web0.spikes.cpuMs.frameIndex, 5);
    assert.equal(web0.spikes.cpuMs.valueMs, 11.2);

    // Web trial-1 reversed order
    assert.deepEqual(report.trials[6].order, ['viewer', 'default']);
    assert.equal(report.trials[6].variant, 'viewer');
    assert.equal(report.trials[7].variant, 'default');

    // CLI machine-readable JSON output and usage error
    const ok = spawnSync(process.execPath, [CLI, root, '--compact'], { encoding: 'utf8' });
    assert.equal(ok.status, 0);
    assert.deepEqual(JSON.parse(ok.stdout), report);
    const bad = spawnSync(process.execPath, [CLI], { encoding: 'utf8' });
    assert.equal(bad.status, 2);
    assert.match(bad.stderr, /Usage:/);
  });
});

test('absent GPU clocks and untraced queue counters remain explicit without inventing values', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'control', trace: false, warm: 2, frames: 4, trials: 1, apis: ['web'], requested: ['default'],
      makeRows: () => Array.from({ length: 6 }, (_, i) => makeRow(i, { timing: false, queue: false, cpuMs: 1 + i * 0.2, wallMs: 5 + i })),
    });
  }, root => {
    const [t] = analyzeRunDir(root).trials;
    assert.equal(t.clocks.gpu.status, 'absent');
    assert.equal(t.clocks.queue.status, 'absent');
    assert.equal(t.payload.status, 'absent');
    assert.equal(t.spikes.gpuMs.status, 'absent');
    assert.equal(t.overruns33ms.gpuMs.status, 'absent');
    assert.equal(t.overruns33ms.gpuMs.count, null);
    assert.equal(t.spikes.cpuMs.frameIndex, 5);
    assert.equal(t.spikes.wallMs.frameIndex, 5);
    assert.equal('gpuMs' in t.spikes.wallMs.neighbors[0], false);
    assert.equal('queue' in t.spikes.wallMs.neighbors[0], false);
  });
});

test('unalignable queue counters are flagged explicitly instead of silently accepted', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'timing', trace: true, warm: 1, frames: 4, trials: 1, apis: ['web'], requested: ['viewer'],
      makeRows() {
        const rows = Array.from({ length: 5 }, (_, i) => makeRow(i, { timing: true, queue: true }));
        rows[3].queue = { writeCalls: 2, writeBytes: null, writeInvalidCalls: 1, writeMs: 0.4, submitCalls: 2, submitMs: 2.0, issued: rows[2].queue.issued - 5 };
        return rows;
      },
    });
  }, root => {
    const [t] = analyzeRunDir(root).trials;
    assert.equal(t.clocks.queue.status, 'unalignable');
    assert.deepEqual(t.clocks.queue.frameIndices, [3]);
    assert.deepEqual(new Set(t.clocks.queue.reasons),
      new Set(['invalid-write-calls', 'submit-count-mismatch', 'queue-exceeds-cpu', 'non-monotonic-issued']));
  });
});

test('warmup exclusions: huge warmup spike is excluded from peaks, overruns, and neighbor window', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'timing', trace: false, warm: 2, frames: 5, trials: 1, apis: ['native'], requested: ['viewer'],
      makeRows() {
        const rows = Array.from({ length: 7 }, (_, i) => makeRow(i));
        rows[0] = makeRow(0, { lightMs: 10, sceneMs: 60, resolveMs: 10, gpuMs: 88, cpuMs: 45, wallMs: 95 });
        rows[2] = makeRow(2, { lightMs: 2, sceneMs: 12, resolveMs: 2, gpuMs: 17.5, cpuMs: 3.5, wallMs: 20.0 });
        return rows;
      },
    });
  }, root => {
    const [t] = analyzeRunDir(root).trials;
    assert.equal(t.spikes.gpuMs.frameIndex, 2);
    assert.equal(t.spikes.gpuMs.measuredIndex, 0);
    assert.equal(t.spikes.gpuMs.valueMs, 17.5);
    assert.equal(t.overruns33ms.gpuMs.count, 0);
    assert.equal(t.overruns33ms.wallMs.count, 0);
    assert.deepEqual(t.spikes.gpuMs.neighbors.map(n => n.frameIndex), [2, 3, 4]);
    assert.deepEqual(t.spikes.gpuMs.neighbors.map(n => n.offset), [0, 1, 2]);
  });
});

test('tied peak selects earliest measured frame and preserves all tied frame indices', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'timing', trace: false, warm: 2, frames: 6, trials: 1, apis: ['native'], requested: ['default'],
      makeRows() {
        const rows = Array.from({ length: 8 }, (_, i) => makeRow(i));
        rows[3] = makeRow(3, { lightMs: 2, sceneMs: 14, resolveMs: 2, gpuMs: 19.75, cpuMs: 4.2, wallMs: 22.0 });
        rows[6] = makeRow(6, { lightMs: 2, sceneMs: 14, resolveMs: 2, gpuMs: 19.75, cpuMs: 4.2, wallMs: 22.0 });
        return rows;
      },
    });
  }, root => {
    const [t] = analyzeRunDir(root).trials;
    assert.equal(t.spikes.gpuMs.frameIndex, 3);
    assert.equal(t.spikes.gpuMs.valueMs, 19.75);
    assert.deepEqual(t.spikes.gpuMs.tiedFrameIndices, [3, 6]);
    assert.deepEqual(t.spikes.cpuMs.tiedFrameIndices, [3, 6]);
    assert.deepEqual(t.spikes.wallMs.tiedFrameIndices, [3, 6]);
  });
});

test('last-frame spike clamps +/-2 neighbor table cleanly at end of trial', () => {
  withRunDir(root => {
    writeRun(root, {
      mode: 'timing', trace: false, warm: 2, frames: 4, trials: 1, apis: ['native'], requested: ['cinema'],
      makeRows() {
        const rows = Array.from({ length: 6 }, (_, i) => makeRow(i));
        rows[5] = makeRow(5, { lightMs: 3, sceneMs: 28, resolveMs: 4, gpuMs: 35.5, cpuMs: 6.0, wallMs: 38.0 });
        return rows;
      },
    });
  }, root => {
    const [t] = analyzeRunDir(root).trials;
    assert.equal(t.spikes.gpuMs.frameIndex, 5);
    assert.equal(t.spikes.gpuMs.measuredIndex, 3);
    assert.equal(t.spikes.gpuMs.valueMs, 35.5);
    assert.deepEqual(t.spikes.gpuMs.neighbors.map(n => n.frameIndex), [3, 4, 5]);
    assert.deepEqual(t.spikes.gpuMs.neighbors.map(n => n.offset), [-2, -1, 0]);
  });
});

test('rejects missing files, missing/duplicated/misordered/relabelled trials, trace violations, malformed timers, and disagreeing peaks', () => {
  const cases = [
    ['missing inputs.json', root => {
      writeRun(root);
      fs.unlinkSync(path.join(root, 'inputs.json'));
    }],
    ['missing results.json', root => {
      writeRun(root);
      fs.unlinkSync(path.join(root, 'results.json'));
    }],
    ['missing individual summary.json', root => {
      writeRun(root);
      fs.unlinkSync(path.join(root, 'native-default-trial-0', 'summary.json'));
    }],
    ['missing individual frames.json', root => {
      writeRun(root);
      fs.unlinkSync(path.join(root, 'native-default-trial-0', 'frames.json'));
    }],
    ['missing trial in results.json', root => {
      writeRun(root, { trials: 2, mutateResults: res => { res.reports.pop(); } });
    }],
    ['duplicated trial report (same total length)', root => {
      writeRun(root, { trials: 2, mutateResults: res => { res.reports[1] = structuredClone(res.reports[0]); } });
    }],
    ['differently labelled report', root => {
      writeRun(root, { mutateResults: res => { res.reports[0].label = 'trial-9'; } });
    }],
    ['odd trial not reversed per runner.mjs', root => {
      writeRun(root, {
        trials: 2, requested: ['default', 'viewer'],
        mutateResults: res => { [res.reports[2], res.reports[3]] = [res.reports[3], res.reports[2]]; },
      });
    }],
    ['wrong api order vs inputs.json', root => {
      writeRun(root, {
        apis: ['native', 'web'],
        mutateResults: res => { [res.reports[0], res.reports[1]] = [res.reports[1], res.reports[0]]; },
      });
    }],
    ['unsupported preflight mode in inputs.json', root => {
      writeRun(root, { mutateInputs: inp => { inp.mode = 'preflight'; }, mutateResults: res => { res.mode = 'preflight'; } });
    }],
    ['trace enabled on native-only run', root => {
      writeRun(root, { apis: ['native'], mutateInputs: inp => { inp.trace = true; } });
    }],
    ['path traversal in inputs.json requested variant', root => {
      writeRun(root, { mutateInputs: inp => { inp.requested = ['../escape']; } });
    }],
    ['missing trace counters when inputs.trace is true', root => {
      writeRun(root, {
        mode: 'timing', trace: true, apis: ['web'],
        makeRows: () => Array.from({ length: 8 }, (_, i) => makeRow(i, { timing: true, queue: false })),
      });
    }],
    ['unexpected trace counters when inputs.trace is false', root => {
      writeRun(root, {
        mode: 'timing', trace: false, apis: ['web'],
        makeRows: () => Array.from({ length: 8 }, (_, i) => makeRow(i, { timing: true, queue: true })),
      });
    }],
    ['partial queue counters across rows', root => {
      writeRun(root, {
        mode: 'timing', trace: true, apis: ['web'],
        makeRows: () => [makeRow(0, { queue: true }), makeRow(1, { queue: true }), makeRow(2, { queue: false }), makeRow(3, { queue: true })],
        warm: 1, frames: 3,
      });
    }],
    ['truncated row count vs inputs.warm + inputs.frames', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows.pop(); } });
    }],
    ['malformed timer: wallMs < cpuMs', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].wallMs = 0.5; } });
    }],
    ['malformed timer: negative cpuMs', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].cpuMs = -1; } });
    }],
    ['malformed timer: missing GPU timestamp in timing trial', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { delete frameDoc.rows[2].gpuMs; } });
    }],
    ['malformed timer: pass sum exceeds gpuMs', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].sceneMs = 20; } });
    }],
    ['missing view timestamp', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { delete frameDoc.rows[3].view.seconds; } });
    }],
    ['route modified after measurement', root => {
      writeRun(root, { mutateInputs: inp => { inp.routeSteps[4].tick++; } });
    }],
    ['wrong camera time', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows[3].view.seconds = 4; } });
    }],
    ['malformed timer: negative view.seconds', root => {
      writeRun(root, { mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].view.seconds = -0.1; } });
    }],
    ['malformed timer: negative queue.writeMs', root => {
      writeRun(root, {
        mode: 'timing', trace: true, apis: ['web'],
        mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].queue.writeMs = -0.2; },
      });
    }],
    ['disagreeing peak stats in results.json', root => {
      writeRun(root, { mutateResults: res => { res.reports[0].stats.gpuMs.max += 1.0; } });
    }],
    ['disagreeing peak stats in summary.json', root => {
      writeRun(root, { mutateTrial: ({ sum }) => { sum.stats.gpuMs.max += 1.0; } });
    }],
    ['summary.json warmup mismatch', root => {
      writeRun(root, { mutateTrial: ({ sum }) => { sum.warmup += 1; } });
    }],
    ['unexpected GPU timings in control trial', root => {
      writeRun(root, {
        mode: 'control',
        mutateTrial: ({ frameDoc }) => { frameDoc.rows[2].gpuMs = 5.0; },
      });
    }],
  ];
  for (const [desc, setup] of cases) {
    withRunDir(setup, root => assert.throws(() => analyzeRunDir(root), desc));
  }
});

test('refuses a linked trial directory inside a run', () => {
  withRunDir(root => {
    writeRun(root);
    const dir = path.join(root, 'native-default-trial-0');
    const target = path.join(root, 'stored');
    fs.renameSync(dir, target);
    fs.symlinkSync(target, dir, process.platform === 'win32' ? 'junction' : 'dir');
  }, root => assert.throws(() => analyzeRunDir(root), /symlink/i));
});

test('legacy inputs without trace metadata cannot claim a measured queue', () => {
  withRunDir(root => writeRun(root, { mutateInputs: inp => { delete inp.trace; } }),
    root => assert.equal(analyzeRunDir(root).trials[0].clocks.queue.status, 'absent'));
  withRunDir(root => writeRun(root, {
    apis: ['web'], trace: true,
    mutateTrial: ({ frameDoc }) => { frameDoc.rows[3].queue.writeBytes = 0; },
  }), root => assert.equal(analyzeRunDir(root).trials[0].clocks.queue.status, 'unalignable'));
});
