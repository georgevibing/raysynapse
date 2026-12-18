// Compare the native and WebGPU outputs of one full metrics capture.
// Keep all validation and PNG reads outside the measured players.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { createComparison } from './differences.mjs';
import { width, height, sha, checkFrame } from './verify.mjs';

export function compareCapture(source, results, name, loadRows, loadImage) {
  const { frames, samples, requested, looks, routeSteps, stage, warm } = source;
  assert(source.mode === 'capture' && results.mode === 'capture', 'Expected a completed capture');
  assert(source.width === width && source.height === height && [1, 4].includes(samples));
  assert(Number.isInteger(frames) && frames >= 1 && frames <= 3600);
  assert(Number.isInteger(warm) && warm >= 0 && warm <= 600);
  assert(routeSteps.length === warm + frames && sha(JSON.stringify(routeSteps)) === source.hashRoute,
    'Route length or hash mismatch');
  assert(typeof name === 'string' && /^[a-z0-9][a-z0-9-]{0,40}$/.test(name) && requested.includes(name) && Object.hasOwn(looks, name),
    'Choose a captured variant');
  const pair = ['native', 'web'].map(api => {
    const reports = results.reports.filter(r => r.api === api && r.name === name);
    assert(reports.length === 1, 'Expected one ' + api + ' capture');
    const { output, profile, sampleCount, warmup } = reports[0];
    assert(profile === 'capture' && sampleCount === frames && warmup === warm && output.length === frames,
      'Capture every measured frame on both APIs. Omit --capture-at');
    const dir = api + '-' + name + '-capture';
    const rows = loadRows(dir);
    assert.equal(rows.length, warm + frames);
    for (let i = 0; i < rows.length; i++)
      checkFrame(rows[i], routeSteps[i], looks[name], samples, false, stage);
    return { dir, output };
  });

  const compare = createComparison(width, height);
  for (let i = warm; i < warm + frames; i++) {
    const index = i - warm;
    const rgba = pair.map(({ dir, output }) => {
      const expected = output[index];
      assert.equal(expected.i, i, 'Missing or out-of-order frame');
      const image = loadImage(dir, i);
      assert(image.width === width && image.height === height && sha(image.data) === expected.digest,
        'Image size or digest mismatch in ' + dir + '/' + i + '.png');
      return image.data;
    });
    compare.push(index, rgba[0], rgba[1]);
  }
  const report = compare.report();
  // File index and simulation tick can differ on custom schedules.
  report.worst = report.worst.map(({ tick, ...rest }) => ({
    fileIndex: tick + warm, tick: routeSteps[tick + warm].tick, ...rest,
  }));
  return { variant: name, route: source.route, routeHash: source.hashRoute, packHash: source.packHash,
    stageHash: source.stageHash, samples, look: looks[name], ...report };
}

if (import.meta.main) {
  const [, , root, name] = process.argv;
  assert(root && name && process.argv.length === 4,
    'Usage: node examples/model-viewer/metrics/compare.mjs CAPTURE_DIRECTORY VARIANT');
  const { PNG } = await import('pngjs');
  const json = (...parts) => JSON.parse(readFileSync(join(root, ...parts), 'utf8'));
  const report = compareCapture(json('inputs.json'), json('results.json'), name,
    dir => json(dir, 'frames.json').rows,
    (dir, i) => PNG.sync.read(readFileSync(join(root, dir, i + '.png'))));
  console.log(JSON.stringify(report, null, 2));
}
