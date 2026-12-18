// Compare analytic area integration and four discrete coverage samples on CPU.
// Keep the shader model and limits in the original oracle.
import { bloomExtract, bloomIndex, bloomWeight, GATES, LUMA } from './finish-oracle.mjs';

export const W = 21, H = 16;
export const EXPOSURES = Object.freeze([0.0625, 0.25, 1, 4]);
// Model a fixed four-point rotated grid in pixel units about the pixel centre.
export const MSAA4_OFFSETS = Object.freeze([
  [-0.125, -0.375], [0.375, -0.125], [-0.375, 0.125], [0.125, 0.375],
]);

export const luma = (c) => c[0] * LUMA[0] + c[1] * LUMA[1] + c[2] * LUMA[2];
const zero3 = () => [0, 0, 0];
const add3 = (a, b, s = 1) => [a[0] + b[0] * s, a[1] + b[1] * s, a[2] + b[2] * s];

export const linearExtract = (rgb, exp = 1) => [
  Math.max(0, rgb[0] * exp), Math.max(0, rgb[1] * exp), Math.max(0, rgb[2] * exp),
];

const overlap1D = (a0, a1, b0, b1) => Math.max(0, Math.min(a1, b1) - Math.max(a0, b0));
const inHalfOpen = (x, y, e) => {
  const h = e.size / 2;
  return x >= e.cx - h && x < e.cx + h && y >= e.cy - h && y < e.cy + h;
};

// Sample disjoint axis-aligned square emitters with both exact pixel-area coverage
// and explicit 4x MSAA subpixel lanes at actual point positions (i + dx, j + dy).
// Optional emitter.alpha (default 1) scales linear energy on covered lanes without altering mask.
export function sampleScene(emitters) {
  const width = W, height = H, offsets = MSAA4_OFFSETS;
  for (const [i, e] of emitters.entries()) {
    if (!e || ![e.cx, e.cy, e.size, e.alpha === undefined ? 1 : e.alpha].every(Number.isFinite) || e.size <= 0 ||
        e.alpha < 0 || e.alpha > 1 || !Array.isArray(e.rgb) || e.rgb.length !== 3 ||
        !e.rgb.every((v) => Number.isFinite(v) && v >= 0)) throw new RangeError('Invalid emitter');
    for (const other of emitters.slice(0, i)) {
      const extent = (e.size + other.size) / 2;
      if (Math.abs(e.cx - other.cx) < extent && Math.abs(e.cy - other.cy) < extent)
        throw new RangeError('Exact area integration requires disjoint emitters');
    }
  }
  const n = width * height, exactAvg = Array.from({ length: n }, zero3);
  const exactAreas = new Array(n), lanes = new Array(n);
  let unequalPixels = 0;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const idx = y * width + x, areas = [];
      let avg = zero3();
      for (const e of emitters) {
        const h = e.size / 2, alpha = e.alpha ?? 1;
        const a = overlap1D(x - 0.5, x + 0.5, e.cx - h, e.cx + h) * overlap1D(y - 0.5, y + 0.5, e.cy - h, e.cy + h);
        if (a > 0) {
          const eff = [e.rgb[0] * alpha, e.rgb[1] * alpha, e.rgb[2] * alpha];
          areas.push({ area: a, rgb: eff });
          avg = add3(avg, eff, a);
        }
      }
      exactAreas[idx] = areas; exactAvg[idx] = avg;
      const pxLanes = offsets.map(([dx, dy]) => {
        const sx = x + dx, sy = y + dy;
        let rgb = zero3();
        for (const e of emitters) if (inHalfOpen(sx, sy, e)) rgb = add3(rgb, e.rgb, e.alpha ?? 1);
        return { pos: [sx, sy], rgb };
      });
      lanes[idx] = pxLanes;
      if (pxLanes.some((s) => s.rgb[0] !== pxLanes[0].rgb[0] || s.rgb[1] !== pxLanes[0].rgb[1] || s.rgb[2] !== pxLanes[0].rgb[2])) unequalPixels++;
    }
  }
  return { width, height, exactAreas, exactAvg, lanes, unequalPixels };
}

function filterAndMeasure(preField, width, height) {
  let energy = 0, gx = 0, gy = 0;
  for (let py = 0; py < height; py++) {
    for (let px = 0; px < width; px++) {
      let r = 0, g = 0, b = 0;
      for (let dy = -2; dy <= 2; dy++) {
        const wy = bloomWeight(dy), sy = bloomIndex(py + dy, height) * width;
        for (let dx = -2; dx <= 2; dx++) {
          const w = wy * bloomWeight(dx), c = preField[sy + bloomIndex(px + dx, width)];
          r += c[0] * w; g += c[1] * w; b += c[2] * w;
        }
      }
      const e = luma([r, g, b]);
      energy += e; gx += px * e; gy += py * e;
    }
  }
  return { energy, centroid: energy > 0 ? [gx / energy, gy / energy] : null };
}

export function compareEnergy(measured, expected) {
  const signedError = measured - expected, absError = Math.abs(signedError);
  if (expected === 0) return { measured, expected, signedError, absError, relError: null, signedRelError: null, errorKind: 'absolute' };
  const denom = Math.abs(expected);
  return { measured, expected, signedError, absError, relError: absError / denom, signedRelError: signedError / denom, errorKind: 'relative' };
}

const dist = (a, b) => (a && b ? Math.hypot(a[0] - b[0], a[1] - b[1]) : null);

function evaluateOperator(scene, exposure, extract) {
  const { width, height, exactAreas, exactAvg, lanes } = scene, n = width * height;
  const exactTarget = new Array(n), afterExact = new Array(n), postAvg4x = new Array(n), perSample4x = new Array(n);
  for (let i = 0; i < n; i++) {
    let t = zero3();
    for (const { area, rgb } of exactAreas[i]) t = add3(t, extract(rgb, exposure), area);
    exactTarget[i] = t;
    afterExact[i] = extract(exactAvg[i], exposure);
    const px = lanes[i], inv = 1 / px.length;
    let avg = zero3(), pre = zero3();
    for (const s of px) { avg = add3(avg, s.rgb, inv); pre = add3(pre, extract(s.rgb, exposure), inv); }
    postAvg4x[i] = extract(avg, exposure);
    perSample4x[i] = pre;
  }
  const ref = filterAndMeasure(exactTarget, width, height);
  const score = (field) => {
    const m = filterAndMeasure(field, width, height);
    return { ...compareEnergy(m.energy, ref.energy), centroid: m.centroid, centroidErrorPx: dist(m.centroid, ref.centroid) };
  };
  const post = score(postAvg4x), pre = score(perSample4x);
  return {
    exactTarget: ref, afterExactArea: score(afterExact), postAverage4x: post, perSample4x: pre,
    commutationDiffAbs: Math.abs(post.measured - pre.measured),
  };
}

export function evaluateScene(emitters, exposure = 1) {
  if (!Number.isFinite(exposure) || exposure <= 0) throw new RangeError('Invalid exposure');
  const scene = sampleScene(emitters);
  return {
    exposure, emitters, unequalPixels: scene.unequalPixels,
    nonlinear: evaluateOperator(scene, exposure, bloomExtract),
    linearControl: evaluateOperator(scene, exposure, linearExtract),
  };
}

// Identical averaged pixel input [4,4,4] from two different underlying coverages:
// (A) uniform radiance 4 OR radiance 8 with fractional alpha 0.5 on all 4 lanes;
// (B) opaque radiance 8 covering 2 of 4 MSAA lanes over black.
export function ambiguityWitness(exposure = 1) {
  if (!Number.isFinite(exposure) || exposure <= 0) throw new RangeError('Invalid exposure');
  const avgOf = (ls) => ls.reduce((a, c) => add3(a, c, 1 / ls.length), zero3());
  const preOf = (ls) => ls.reduce((a, c) => add3(a, bloomExtract(c, exposure), 1 / ls.length), zero3());
  const uniformOrFractionalAlpha = [[4, 4, 4], [4, 4, 4], [4, 4, 4], [4, 4, 4]];
  const halfCoverageOpaque = [[8, 8, 8], [8, 8, 8], [0, 0, 0], [0, 0, 0]];
  const avgA = avgOf(uniformOrFractionalAlpha), avgB = avgOf(halfCoverageOpaque);
  const inputDiff = Math.max(...avgA.map((v, i) => Math.abs(v - avgB[i])));
  const targetA = luma(preOf(uniformOrFractionalAlpha)), targetB = luma(preOf(halfCoverageOpaque));
  return {
    exposure, averagedInput: avgA, inputDiff, postAverageEnergy: luma(bloomExtract(avgA, exposure)),
    uniformOrFractionalAlpha: { lanes: uniformOrFractionalAlpha, exactTargetEnergy: targetA, perSample4xEnergy: targetA },
    halfCoverageOpaque: { lanes: halfCoverageOpaque, exactTargetEnergy: targetB, perSample4xEnergy: targetB },
    conflictVsHalfCoverage: compareEnergy(targetA, targetB),
    conflictVsUniform: compareEnergy(targetB, targetA),
    fractionalAlphaNote: 'Premultiplied alpha=0.5 on [8,8,8] writes [4,4,4] to all 4 lanes, matching uniform radiance 4 even under per-sample MSAA extraction.',
  };
}

function summarizeGroup(rows) {
  const methods = ['afterExactArea', 'postAverage4x', 'perSample4x'];
  const summary = { count: rows.length, maxUnequalPixels: Math.max(...rows.map((r) => r.unequalPixels)) };
  for (const op of ['nonlinear', 'linearControl']) {
    summary[op] = { maxCommutationDiffAbs: Math.max(...rows.map((r) => r[op].commutationDiffAbs)) };
    for (const m of methods) {
      let maxAbsError = 0, maxRelError = null, maxCentroidErrorPx = null;
      for (const r of rows) {
        const s = r[op][m];
        maxAbsError = Math.max(maxAbsError, s.absError);
        if (s.relError !== null) maxRelError = maxRelError === null ? s.relError : Math.max(maxRelError, s.relError);
        if (s.centroidErrorPx !== null) maxCentroidErrorPx = maxCentroidErrorPx === null ? s.centroidErrorPx : Math.max(maxCentroidErrorPx, s.centroidErrorPx);
      }
      summary[op][m] = { maxAbsError, maxRelError, maxCentroidErrorPx };
    }
  }
  return summary;
}

// An integer-width square covers exactly the same total number of samples
// at every shift on this pattern. Also vary width to expose missed sources.
export function sizeSweep() {
  return [.375, .625, .9375, 1, 1.375, 2].map((size) => {
    let misses = 0, failures = 0, worst = 0;
    for (let x = 0; x < 8; x++) {
      for (let y = 0; y < 8; y++) {
        const source = { cx: 6 + x / 8, cy: 8 + y / 8, size, rgb: [8, 8, 8] };
        const { perSample4x: sample } = evaluateScene([source]).nonlinear;
        if (sample.measured === 0) misses++;
        if (sample.relError > GATES.maxBloomEnergyErrorRatio) failures++;
        worst = Math.max(worst, sample.relError);
      }
    }
    return { size, count: 64, misses, failures, worst };
  });
}

export function runCoverageProbe() {
  const sweeps = [], mixedColour = [];
  for (const size of [1, 2]) {
    for (const motion of ['horizontal', 'diagonal']) {
      for (const exposure of EXPOSURES) {
        const rows = Array.from({ length: 8 }, (_, p) => {
          const cx = 6 + p / 8, cy = motion === 'diagonal' ? 8 + p / 8 : 8;
          return { phase: p, ...evaluateScene([{ cx, cy, size, rgb: [8, 8, 8] }], exposure) };
        });
        sweeps.push({ id: `square_${size}x${size}_${motion}_exp${exposure}`, size, motion, exposure, summary: summarizeGroup(rows), rows });
      }
    }
  }
  for (const motion of ['horizontal', 'diagonal']) {
    for (const exposure of EXPOSURES) {
      const rows = Array.from({ length: 8 }, (_, p) => {
        const dx = p / 8, dy = motion === 'diagonal' ? p / 8 : 0;
        return { phase: p, ...evaluateScene([
          { cx: 6 + dx, cy: 8 + dy, size: 1, rgb: [12, 4, 0.5] },
          { cx: 7 + dx, cy: 8 + dy, size: 1, rgb: [0.5, 10, 14] },
        ], exposure) };
      });
      mixedColour.push({ id: `mixed_warm_cyan_${motion}_exp${exposure}`, motion, exposure, summary: summarizeGroup(rows), rows });
    }
  }
  const p4 = sweeps.find((s) => s.id === 'square_1x1_horizontal_exp1').rows[4];
  return {
    mode: 'cpu-research-probe', hardwarePassed: false, qualifyingTest: false, gpuFixClaimed: false,
    dimensions: { width: W, height: H }, exposures: EXPOSURES, msaa4Offsets: MSAA4_OFFSETS,
    canonical: {
      frozenTarget: 56 / 15, measuredExactTarget: p4.nonlinear.exactTarget.energy,
      halfPixelAfterExactArea: p4.nonlinear.afterExactArea,
      halfPixelPostAverage4x: p4.nonlinear.postAverage4x,
      halfPixelPerSample4x: p4.nonlinear.perSample4x,
    },
    ambiguity: EXPOSURES.map((e) => ambiguityWitness(e)),
    sweeps, mixedColour, bySize: sizeSweep(),
  };
}

const fmtPct = (v) => (v === null ? 'n/a(0)' : `${(v * 100).toFixed(2)}%`);
const fmtPx = (v) => (v === null ? 'n/a' : `${v.toFixed(3)}px`);

if (import.meta.main) {
  const args = process.argv.slice(2);
  if (args.length === 1 && ['--help', '-h'].includes(args[0])) {
    console.log('Usage: node examples/model-viewer/coverage-probe.mjs [--json]');
  } else if (args.length > 1 || (args.length && args[0] !== '--json')) {
    console.error('Use --json for all measurements or --help for usage.');
    process.exitCode = 2;
  } else {
    const report = runCoverageProbe();
    if (args.includes('--json')) console.log(JSON.stringify(report, null, 2));
    else {
      console.log('Bloom coverage on CPU (research only)');
      console.log(`1 px at unit exposure and x=6.5, target=${report.canonical.measuredExactTarget.toFixed(6)} (56/15), ` +
        `afterExact=${report.canonical.halfPixelAfterExactArea.measured.toFixed(6)} (${fmtPct(report.canonical.halfPixelAfterExactArea.relError)}), ` +
        `perSample4x=${report.canonical.halfPixelPerSample4x.measured.toFixed(6)} (${fmtPct(report.canonical.halfPixelPerSample4x.relError)})`);
      const w1 = report.ambiguity.find((w) => w.exposure === 1);
      console.log(`For the same average RGB [4,4,4], uniform or alpha=${w1.uniformOrFractionalAlpha.exactTargetEnergy.toFixed(6)}, ` +
        `halfOpaque=${w1.halfCoverageOpaque.exactTargetEnergy.toFixed(6)}, conflict=${fmtPct(w1.conflictVsHalfCoverage.relError)}`);
      for (const row of report.bySize) {
        console.log(`width ${row.size} px, before averaging, ${row.misses} missed, ` +
          `${row.failures}/${row.count} over budget, peak error ${fmtPct(row.worst)}`);
      }
      for (const g of [...report.sweeps, ...report.mixedColour]) {
        const nl = g.summary.nonlinear, lc = g.summary.linearControl;
        console.log(`${g.id}: afterExact=${fmtPct(nl.afterExactArea.maxRelError)} (abs ${nl.afterExactArea.maxAbsError.toExponential(2)}), ` +
          `post4x=${fmtPct(nl.postAverage4x.maxRelError)}, pre4x=${fmtPct(nl.perSample4x.maxRelError)} ` +
          `(cErr ${fmtPx(nl.perSample4x.maxCentroidErrorPx)}), linComm=${lc.maxCommutationDiffAbs.toExponential(1)}`);
      }
    }
  }
}
