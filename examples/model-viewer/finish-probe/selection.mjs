// Offline comparison on isolated, unoccluded squares. The uniform radiance
// cancels in the energy ratio. Work counts are equivalent 2D midpoint tests.
import { readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { AREA_GATES, AREA_H, AREA_W, areaCases, evaluateArea } from './area-oracle.mjs';

export function coverageTrial({ cx, cy, size }, grid, masks) {
  const h = size / 2;
  if (![cx, cy, size].every(Number.isFinite) || !(size > 0) || cx - h < -.5 || cy - h < -.5 ||
      cx + h > AREA_W - .5 || cy + h > AREA_H - .5 || !(cx + h > cx - h && cy + h > cy - h))
    throw new RangeError('Expected a positive square inside the raster');
  if (!Number.isInteger(grid) || grid < 1 || grid > 128) throw new RangeError('Grid must be 1..128');
  if (masks !== undefined && (!(masks instanceof Uint8Array) || masks.length !== AREA_W * AREA_H ||
      masks.some(m => m > 15))) throw new RangeError('Expected one four-bit source mask per pixel');

  function count(pixel, centre) {
    let n = 0;
    for (let i = 0; i < grid; ++i) {
      const t = pixel - .5 + (i + .5) / grid;
      if (t >= centre - h && t < centre + h) n++;
    }
    return n;
  }
  let hits = 0, mx = 0, my = 0, selected = 0;
  for (let y = 0; y < AREA_H; y++) for (let x = 0; x < AREA_W; x++) {
    const overlaps = x + .5 > cx - h && x - .5 < cx + h && y + .5 > cy - h && y - .5 < cy + h;
    if (!(masks ? masks[y * AREA_W + x] : overlaps)) continue;
    selected++;
    const samples = count(x, cx) * count(y, cy);
    hits += samples;
    mx += samples * x;
    my += samples * y;
  }
  const energyError = Math.abs(hits / (grid * size) ** 2 - 1);
  if (!Number.isFinite(energyError)) throw new RangeError('Square too small to measure');
  const centroidError = hits ? Math.hypot(mx / hits - cx, my / hits - cy) : null;
  const passed = energyError <= AREA_GATES.maxEnergyErrorRatio && centroidError !== null &&
    centroidError <= AREA_GATES.maxCentroidErrorPx;
  return { selected, tests: selected * grid * grid, energyError, centroidError, passed };
}

export function selectionReport(capture) {
  const cases = areaCases();
  if (capture?.schemaVersion !== 'geometry-1' || capture.mode !== 'nominal' ||
      !Array.isArray(capture.results) || capture.results.length !== cases.length)
    throw Error('Expected complete nominal geometry capture');
  const masks = cases.map((def, i) => {
    const row = capture.results[i];
    if (Object.entries(def).some(([k, v]) => row?.[k] !== v) ||
        !Array.isArray(row.postSampleMask) || !row.postSampleMask.every(Number.isFinite))
      throw Error('Invalid emitter ' + def.id);
    const field = Float64Array.from(row.postSampleMask);
    if (evaluateArea(def, field).maskResidual > AREA_GATES.maxMaskResidual)
      throw Error('Inconsistent coverage for ' + def.id);
    return Uint8Array.from(field.filter((_, n) => n % 3 === 2));
  });
  // A non-aligned width avoids phase locking to 1/8-pixel multiples.
  const offset = Array.from({ length: 32 }, (_, i) => ({
    cx: 6 + Math.SQRT2 * i / 32, cy: 8 + .1 * Math.cos(i), size: Math.sqrt(.13),
  }));
  function summarize(defs, n, useMask = false) {
    const runs = defs.map((def, i) => coverageTrial(def, n, useMask ? masks[i] : undefined));
    return { fields: runs.length, failures: runs.filter(r => !r.passed).length,
      tests: runs.reduce((a, r) => a + r.tests, 0), worst: Math.max(...runs.map(r => r.energyError)) };
  }
  return [4, 8, 16, 32, 64, 128].map(grid => ({ grid, fromMask: summarize(cases, grid, true),
    fromBounds: summarize(cases, grid), offsetBounds: summarize(offset, grid) }));
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  if (process.argv.length !== 3) throw Error('Usage: node selection.mjs nominal-capture.json');
  console.log(JSON.stringify(selectionReport(JSON.parse(readFileSync(process.argv[2], 'utf8'))), null, 2));
}
