import { AREA_GATES, AREA_INTENSITY, areaCases, evaluateArea } from './area-oracle.mjs';

// Replace only the bloom input. The original 35 colour swatches still run to
// check that switching between the two raster modes preserves their controls.
export function captureReference(reference, mode) {
  if (mode === undefined) return reference;
  if (mode !== 'nominal' && mode !== 'dense') throw new RangeError('Expected nominal or dense');
  const area = areaCases(mode === 'dense').map(({ id, cx, cy, size, opacity }) => ({
    id, kind: 'area', coord: [cx, cy], size, inputLinear: Array(3).fill(AREA_INTENSITY * opacity),
  }));
  return { ...reference, bloom: { area } };
}

export function makeBloomCases(reference) {
  return Object.values(reference.bloom).flat().map(({ id, kind, coord, inputLinear, size }) => ({
    id, kind, coord, inputLinear, ...(kind === 'area' ? { size } : {}),
  }));
}

// The native and browser transports share three float channels. On disk, label
// their actual meaning so a geometry diagnostic cannot enter the RGB evaluator.
export function geometryCapture(capture, mode) {
  const { bloomReadbacks, ...common } = capture;
  if (mode !== 'nominal' && mode !== 'dense') throw new RangeError('Expected nominal or dense');
  const cases = areaCases(mode === 'dense');
  if (bloomReadbacks.length !== cases.length) throw Error('Incomplete geometry capture');
  const results = cases.map((def, i) => {
    const row = bloomReadbacks[i];
    if (row.id !== def.id || row.kind !== 'area' || row.coord[0] !== def.cx || row.coord[1] !== def.cy ||
        row.inputLinear.length !== 3 || row.inputLinear.some(v => v !== AREA_INTENSITY * def.opacity)) {
      throw Error('Unexpected emitter at ' + def.id);
    }
    if (!Array.isArray(row.linearRGB) || !row.linearRGB.every(Number.isFinite)) {
      throw Error('Invalid emitter readback at ' + def.id);
    }
    const measured = evaluateArea(def, Float64Array.from(row.linearRGB));
    if (measured.maskResidual > AREA_GATES.maxMaskResidual) throw Error('Light output disagrees with sample mask at ' + def.id);
    for (const result of [measured.post, measured.perSample]) {
      if (result.centroidError !== null) result.centroidError /= def.scale;
      result.passed = measured.coverage > 0 && result.centroidError !== null &&
        result.relativeError <= AREA_GATES.maxEnergyErrorRatio &&
        result.centroidError <= AREA_GATES.maxCentroidErrorPx;
    }
    return { ...def, ...measured, postSampleMask: row.linearRGB };
  });
  const failures = key => results.filter(row => !row[key].passed).map(row => row.id);
  const postFailures = failures('post'), sampleFailures = failures('perSample');
  return {
    ...common, schemaVersion: 'geometry-1', mode, results,
    report: {
      numericPassed: sampleFailures.length === 0,
      fields: results.length, missed: results.filter(row => !row.coverage).length,
      maxMaskResidual: Math.max(...results.map(row => row.maskResidual)),
      postFailures, sampleFailures,
    },
  };
}
