// Produce one model-viewer review manifest per backend and variant from real captured timing runs.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { checkFrame, expectsTemporal, width, height, sha, summary, parseStage } from './verify.mjs';

const [arg, ...extra] = process.argv.slice(2);
if (!arg || extra.length) throw Error('Usage: node convert.mjs COMPLETED_TIMING_DIRECTORY');
const root = resolve(arg);
const read = file => JSON.parse(readFileSync(join(root, file)));
const source = read('inputs.json');
const result = read('results.json');
const { trials, frames, warm, samples, requested, programs, routeSteps, looks, stage } = source;
if (stage) {
  const data = readFileSync(resolve(root, source.stagePath));
  assert.equal(sha(data), source.stageHash);
  assert.deepEqual(parseStage(data.toString('utf8')), stage);
}
assert.equal(result.mode, 'timing');
assert.equal(source.mode, 'timing');
assert(requested.length >= 2 && requested.includes('default'), 'Measure the control and candidate together');
assert.equal(source.hashRoute, sha(JSON.stringify(routeSteps)));
assert.equal(source.packHash, sha(readFileSync(resolve(root, source.pack))));
assert.equal(routeSteps.length, warm + frames);
assert.equal(result.reports.length, source.apis.length * requested.length * trials);
for (const api of source.apis) {
  const proofs = result.preflight.filter(p => p.api === api);
  const control = proofs.find(p => p.name === 'default');
  const on = proofs.find(p => p.name !== 'default');
  assert(control && on && on.probe !== control.probe && on.clean === on.probe);
  const { camera, tick, frame } = control.witnesses;
  const entryPoints = Object.entries(programs[api]).map(([name, expectedSha256]) => {
    const path = join(source[api], name);
    const actualDigest = sha(readFileSync(resolve(root, path)));
    assert.equal(expectedSha256, actualDigest);
    return { name, path, expectedSha256, expectedRevision: 'sha256-' + expectedSha256,
      actualRevision: 'sha256-' + actualDigest };
  });
  const sourceProof = source.sources?.[api];
  if (sourceProof) {
    assert(sourceProof.fresh, 'Source edits after build. Rebuild and repeat');
    assert.equal(sourceProof.build, programs[api]['sources.sha256']);
    for (const { digest, current } of sourceProof.inputs) assert.equal(digest, current);
  }
  const gpuSource = api === 'web' ? 'webgpu-timestamp-query' : 'd3d12-timestamp-query';
  const base = api + '-default-check/';
  function verifyHardware(data) {
    if (api === 'web') {
      assert(data.browser && !data.adapter.fallback && data.adapter.vendor === 'nvidia' &&
        (data.active.deviceString.includes('4090') || data.adapter.description.includes('4090')));
      assert(data.requiredFeatures.includes('timestamp-query'));
    } else assert(data.adapter.includes('4090'));
  }
  for (const name of requested) {
    const check = api + '-' + name + '-check/';
    const probe = proofs.find(p => p.name === name);
    const enabled = api + '-' + (name === 'default' ? on.name : name) + '-check/';
    assert(probe && probe.probe === probe.clean);
    const first = read(check + 'frames.json');
    verifyHardware(first);
    const view = first.rows[frame].view;
    const target = { width, height, samples, temporal: expectsTemporal(looks[name]),
      filmic: looks[name].filmic, debug: looks[name].debug, photometric: samples === 4 };
    const observed = Object.fromEntries(Object.keys(target).map(k => [k, view[k]]));
    const readout = [];
    for (let t = 0; t < trials; ++t) {
      const label = 'trial-' + t;
      const all = result.reports.filter(r => r.label === label && r.api === api);
      const order = all.map(r => r.name);
      assert.deepEqual(order, t % 2 ? [...requested].reverse() : requested);
      const report = all.find(r => r.name === name);
      assert(report && report.profile === 'timing' && report.warmup === warm && report.sampleCount === frames);
      const measurement = read(api + '-' + name + '-' + label + '/frames.json');
      verifyHardware(measurement);
      assert.deepEqual(measurement.adapter, first.adapter);
      assert.equal(measurement.browser, first.browser);
      const { rows } = measurement;
      assert.equal(rows.length, warm + frames);
      for (let i = 0; i < rows.length; i++) checkFrame(rows[i], routeSteps[i], looks[name], samples, true, stage);
      assert.deepEqual(rows.slice(0, frame + 1).map(row => row.view),
        first.rows.slice(0, frame + 1).map(row => row.view), 'Timing entry point differs from preflight');
      const measured = rows.slice(warm);
      assert.deepEqual(summary(measured), report.stats);
      readout.push({ id: api + '-' + name + '-' + label, order, warmupFrames: warm, gpuSource,
        gpuBytes: report.stats.videoBytes.max, gpuMs: measured.map(r => r.gpuMs),
        cpuSubmitMs: measured.map(r => r.cpuMs) });
    }
    const manifest = {
      schemaVersion: 1,
      provenance: { build: sourceProof?.build, adapter: first.adapter, hashRoute: source.hashRoute,
        pack: source.packHash, stage: source.stageHash, activeLook: looks[name] },
      preflight: {
        entryPoints,
        target: { adapterType: 'hardware', isFallbackAdapter: false,
          expected: { ...target, backend: api === 'web' ? 'webgpu' : 'd3d12', quality: 'high' },
          actual: { ...observed, backend: first.browser ? 'webgpu' : 'd3d12',
            quality: view.shadowResolution === 2048 ? 'high' : 'other' } },
        evidence: {
          camera: { before: base + camera[0] + '.png', after: base + camera[1] + '.png' },
          tick: { before: base + tick[0] + '.png', after: base + tick[1] + '.png' },
          featureOff: { enabled: enabled + frame + '.png', disabled: base + frame + '.png' },
        },
      },
      images: [{ id: 'probe-overhead', reference: api + '-' + name + '-clean/' + frame + '.png',
        candidate: check + frame + '.png' }],
      timing: { gpuSource, gpuBytes: Math.max(...readout.map(t => t.gpuBytes)), trials: readout },
    };
    const file = join(root, api + '-' + name + '.review.json');
    writeFileSync(file, JSON.stringify(manifest, null, 2) + '\n', { flag: 'wx' });
    console.log(file);
  }
}
