import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { buildReferenceSuite, evaluateProbe, measureBloomPoint, toFinishedDisplay } from './finish-oracle.mjs';
const ref = buildReferenceSuite(), { colour, bloom, dimensions, exposure, finish, schemaVersion } = ref;
const close = (x, y) => assert.ok(Math.abs(x-y) < 1e-10, x + ' != ' + y);
const rgb8 = v => Math.round(v*255)/255;
test('independent SDR code checks for isolated swatches at unity exposure with 12% bloom', () => {
  assert.equal(ref.hardwarePassed, false);
  assert.equal(colour.ramp20Stop.length, 21);
  const mid = colour.ramp20Stop[10];
  close(mid.disabledLinear[0], .18);
  close(mid.disabledEncoded[0]*255, 108.8712640332664);
  close(mid.finishedEncoded[0]*255, 106.45582606199338);
  const warm = colour.brightSwatches.find(row => row.id === 'bright_warm_sign');
  [249.96033188516844,195.25148956454606,163.48360808007803].forEach((code,c) => close(warm.finishedEncoded[c]*255, code));
  for (const [i, row] of colour.ramp20Stop.entries()) {
    close(row.disabledLinear[0], .18 * 2**(i-10));
    if (i) assert(row.finishedEncoded[0] > colour.ramp20Stop[i-1].finishedEncoded[0]);
  }
  const grey = toFinishedDisplay([4,1,.2], { filmic:true, saturation:0 });
  close(Math.max(...grey), Math.min(...grey));
});
test('reflected kernel moments and phase error expose a failing baseline', () => {
  assert.equal(bloom.phases32.length, 32);
  for (const [i,p] of bloom.phases32.entries()) {
    assert.deepEqual(p.coord,[6+i/8,8]);
    close(p.gridEnergy,p.analyticEnergy); close(p.centroidErrorVsAnalytic,0);
    close(p.supersampledEnergy,56/15);
  }
  close(bloom.phases32[1].gridEnergy,24/7+8/65);
  close(bloom.phases32[4].gridEnergy,48/11);
  close(bloom.phases32[4].energyErrorVsSupersampled,13/77);
  assert.equal(bloom.phases32.filter(p => p.energyErrorVsSupersampled > .03).length,28);
  for (const [x,v] of [[0,7/16],[1,17/16],[19,19-1/16],[20,20-7/16]]) {
    close(measureBloomPoint(x,8,[8,8,8]).gridCentroid[0],v);
  }
  close(bloom.centerEdge[3].sourceOffsetPx,7*Math.SQRT2/16);
  close(bloom.centerEdge[3].centroidErrorVsSupersampled,0);
  close(bloom.constantGrey[1].center[0],8/9);
  assert.throws(() => measureBloomPoint(21,8,[8,8,8]), RangeError);
});
// Independent forward scatter with mirror padding. Test vectors only, never hardware evidence.
function scatter({kind,coord:[x,y],inputLinear}) {
  const values = new Array(21*16).fill(0);
  if (kind === 'constant' || kind === 'empty') return new Array(21*16*3).fill(inputLinear[0] === 2 ? 8/9 : 0);
  const kernel = [1,4,6,4,1], reflect = (j,n) => j<0 ? -j-1 : j>=n ? 2*n-j-1 : j;
  for (let u=Math.floor(x); u<=Math.ceil(x); u++) for (let j=0;j<5;j++) for (let i=0;i<5;i++) {
    const k=reflect(y+j-2,16)*21 + reflect(u+i-2,21);
    values[k] += (56/15)*(1-Math.abs(x-u))*kernel[i]*kernel[j]/256;
  }
  return values.flatMap(v => [v,v,v]);
}
function synthetic() {
  const device = { backend:'d3d12', adapter:'Synthetic RTX 4090', driver:'test', revision:'1'.repeat(40),
    shaderSha256:'2'.repeat(64), playerSha256:'3'.repeat(64), isFallbackAdapter:false, samples:4 };
  return { schemaVersion, dimensions, exposure, finish, device,
    colourReadbacks:Object.values(colour).flat().map(r => ({
      ...r, disabledEncoded:r.disabledEncoded.map(rgb8), finishedEncoded:r.finishedEncoded.map(rgb8) })),
    bloomReadbacks:Object.values(bloom).flat().map(r => ({ ...r,linearRGB:scatter(r) })) };
}
test('incomplete evidence, stale coordinates and invalid measurements fail closed', () => {
  for (const mutate of [p => { delete p.device; }, p => {p.device.isFallbackAdapter=true;},
    p => {p.colourReadbacks.length=1;}, p => {p.bloomReadbacks.length=1;},
    p => {p.bloomReadbacks[2]=p.bloomReadbacks[1];}, p => {p.colourReadbacks[0].coord=[999,0];},
    p => {p.bloomReadbacks[1].coord=[6,8];}, p => {p.bloomReadbacks[1].inputLinear=[0,0,0];},
    p => {delete p.bloomReadbacks[2].linearRGB;}, p => {p.bloomReadbacks[0].linearRGB[3]=Infinity;},
    p => {p.exposure=NaN;}, p => {p.colourReadbacks[0].finishedEncoded=[1.01,0,0];}]) {
    const p=synthetic(); mutate(p); assert.throws(() => evaluateProbe(p), RangeError);
  }
});
test('even a complete synthetic match cannot certify hardware, and injecting faults changes the verdict', () => {
  const p=synthetic(), report=evaluateProbe(p);
  assert.equal(report.numericPassed,true); assert.equal(report.hardwarePassed,false);
  const a=p.colourReadbacks[10];
  a.disabledLinear=a.disabledEncoded;
  a.finishedEncoded[2]+=2/255; a.neutral=false;
  p.bloomReadbacks[4].linearRGB=p.bloomReadbacks[4].linearRGB.map(v=>v*90/77);
  p.bloomReadbacks.at(-1).linearRGB[0]=.01;
  const point=p.bloomReadbacks[0].linearRGB;
  for (let i=0;i<point.length;++i) point[i]*=1+.8*(i%63>=21 ? 1 : i%63<18 ? -1 : 0);
  const bad=evaluateProbe(p);
  assert.equal(bad.numericPassed,false);
  for (const reason of ['disabledLinear','neutral spread','bloom_phase_4 energy err','dark leak','centroid err'])
    assert(bad.failures.some(msg=>msg.includes(reason)),reason);
});
const { FINISH_D3D12: native, FINISH_WEBGPU: web } = process.env;
test('matched RTX 4090 capture pair', { skip: !native && !web && 'set FINISH_D3D12 and FINISH_WEBGPU' }, () => {
  assert(native && web);
  const [a,b]=[native,web].map(path=>JSON.parse(readFileSync(path,'utf8')));
  assert.equal(a.device.backend,'d3d12'); assert.equal(b.device.backend,'webgpu');
  assert.equal(a.device.revision,b.device.revision); assert.equal(a.device.shaderSha256,b.device.shaderSha256);
  assert.notEqual(a.device.playerSha256,b.device.playerSha256); assert.deepEqual(a.finish,b.finish);
  assert.equal(a.device.driver,b.device.driver);
  for (const run of [a,b]) {
    assert.doesNotMatch(run.device.adapter,/synthetic|swiftshader|software|llvmpipe|warp/i);
    assert.deepEqual(evaluateProbe(run).failures,[]);
  }
});

// Schema 3: the bloom pyramid (Finish::bloomFilter pyramid). Every gate has a fault that must fail it.
import { PYRAMID_SCHEMA_VERSION, buildPyramidSuite, evaluatePyramidProbe, measurePyramidPoint, pyramidBloom, pyramidField, bloomLevels } from './finish-oracle.mjs';
const pyramid = buildPyramidSuite();
const provenance = { backend: 'd3d12', isFallbackAdapter: false, adapter: 'NVIDIA GeForce RTX 4090', input: 'rgba16f-linear',
  driver: 'test', revision: 'a'.repeat(40), shaderSha256: 'b'.repeat(64), playerSha256: 'c'.repeat(64) };
// A capture of the double-precision pyramid itself, with one case changed by `fault`.
function pyramidCapture(fault = () => {}) {
  const rows = Object.values(pyramid.bloom).flat().map((c) => ({ id: c.id, kind: c.kind, coord: c.coord, inputLinear: c.inputLinear,
    linearRGB: Array.from(pyramidBloom(pyramidField(c), 96, 64)) }));
  for (const row of rows) fault(row);
  return { schemaVersion: PYRAMID_SCHEMA_VERSION, exposure: 1, dimensions: pyramid.dimensions, levels: pyramid.levels,
    finish: pyramid.finish, device: provenance, bloomReadbacks: rows };
}
test('schema 3 levels follow detail::bloomLevels', () => {
  assert.equal(bloomLevels(96, 64), 4);
  assert.equal(bloomLevels(1672, 941), 6);
  assert.equal(bloomLevels(8, 8), 1);
  assert.equal(pyramid.bloom.phases32.length, 32);
});
test('the pyramid keeps the energy and position of a point at every 1/8 pixel phase', () => {
  for (const p of pyramid.bloom.phases32) {
    assert(p.energyErrorVsSupersampled < 1e-9, p.id + ' energy ' + p.energyErrorVsSupersampled);
    assert(p.centroidErrorVsSupersampled < 0.1, p.id + ' centroid ' + p.centroidErrorVsSupersampled);
  }
  const radii = pyramid.bloom.phases32.map((p) => p.radius);
  assert(Math.max(...radii) / Math.min(...radii) < 1.01, 'halo radius changes with phase: ' + radii);
});
test('Karis firefly weights at full strength make a moving point pulse (why the pyramid ships without them)', () => {
  const worst = Math.max(...Array.from({ length: 32 }, (_, p) =>
    Math.abs(measurePyramidPoint(40 + p / 8, 32, [8, 8, 8], { fireflies: 1 }).energyErrorVsSupersampled)));
  assert(worst > 0.03, 'firefly weights passed the 3% energy limit: ' + worst);
});
test('schema 3 accepts the double-precision pyramid as a capture', () => {
  const report = evaluatePyramidProbe(pyramidCapture());
  assert.deepEqual(report.failures, []);
  assert(report.bloomSummary.maxEnergyErrorRatio < 1e-9 && report.bloomSummary.maxCentroidErrorPx < 0.1);
});
test('schema 3 fails each frozen gate with a fault', () => {
  const fails = (fault, pattern) => {
    const { failures } = evaluatePyramidProbe(pyramidCapture(fault));
    assert(failures.some((f) => pattern.test(f)), 'expected ' + pattern + ', got ' + JSON.stringify(failures));
  };
  // Energy: one phase 4% too bright.
  fails((r) => { if (r.id === 'pyramid_phase_7') r.linearRGB = r.linearRGB.map((v) => v * 1.04); }, /pyramid_phase_7 energy/);
  // Centroid: one phase drawn a pixel to the right.
  fails((r) => { if (r.id === 'pyramid_phase_3') r.linearRGB = [0, 0, 0, ...r.linearRGB.slice(0, -3)]; }, /pyramid_phase_3 centroid/);
  // Constant field: a flat grey changed by 4%.
  fails((r) => { if (r.id === 'pyramid_flat_0.18') r.linearRGB = r.linearRGB.map((v) => v * 0.96); }, /pyramid_flat_0.18 energy/);
  // Dark leakage: a black field with one value of 0.00001.
  fails((r) => { if (r.id === 'pyramid_empty') r.linearRGB[5] = 1e-5; }, /pyramid_empty dark leak/);
  assert.throws(() => evaluatePyramidProbe({ ...pyramidCapture(), device: { ...provenance, adapter: 'AMD Radeon(TM) Graphics' } }), /provenance/);
});
