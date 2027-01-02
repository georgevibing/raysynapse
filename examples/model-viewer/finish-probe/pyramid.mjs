// Schema-3 hardware probe of the bloom pyramid (Finish::bloomFilter pyramid). Uploads each
// case of buildPyramidSuite() as the output pass's RGBA16F linear image, runs the production
// shaders (raysynapse/device/shaders/bloom.slang and output.slang's bloomGlow) and writes the
// normalized blur for finish-oracle.mjs --eval. See README.md#bloom-pyramid.
//   node pyramid.mjs --native <pyramid-probe.exe> --out <new.json> [--debug] [--eval]
//   node pyramid.mjs --web --out <new.json> [--slangc <path>] [--playwright <spec>] [--eval]
// D3D12 runs raysynapse/device/passes/bloom.hpp itself (pyramid/native.cpp). The browser runs
// the same WGSL with the bindings of raysynapse/device/webgpu/effects.hpp, set up below.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { once } from 'node:events';
import { dirname, resolve } from 'node:path';
import { PYRAMID_SCHEMA_VERSION, buildPyramidSuite, evaluatePyramidProbe, pyramidField } from '../finish-oracle.mjs';
import { loadPlaywright, resolveHardware } from './capture.mjs';
import { REPO_ROOT } from './compile.mjs';

const MAGIC = 0x33525950; // "PYR3"
export const PYRAMID_SHADERS = Object.freeze([
  'raysynapse/device/shaders/bloom.slang', 'raysynapse/device/shaders/output.slang', 'raysynapse/device/shaders/display.slang',
  'examples/model-viewer/finish-probe/pyramid/glow.slang',
]);

export function parseArgs(argv) {
  const o = { slangc: process.env.SLANGC || 'slangc', playwright: process.env.PLAYWRIGHT_MODULE };
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i], next = () => { if (i + 1 >= argv.length) throw RangeError('Missing value for ' + arg); return argv[++i]; };
    if (arg === '--native') o.native = resolve(next());
    else if (arg === '--web') o.web = true;
    else if (arg === '--out') o.out = resolve(next());
    else if (arg === '--slangc') o.slangc = next();
    else if (arg === '--playwright') o.playwright = next();
    else if (arg === '--debug') o.debug = true;
    else if (arg === '--eval') o.evaluate = true;
    else throw RangeError('Unknown option ' + arg);
  }
  if (!o.out || !!o.native === !!o.web) throw RangeError('Choose --native <exe> or --web, and --out <new.json>');
  if (o.web && o.debug) throw RangeError('--debug is the D3D12 debug layer');
  return o;
}

// The committed revision whose shaders ran. Refuses shader sources that differ from HEAD.
export function shaderProvenance(root = REPO_ROOT) {
  const git = (...args) => execFileSync('git', args, { cwd: root, encoding: 'utf8', stdio: 'pipe' });
  const revision = git('rev-parse', '--verify', 'HEAD').trim();
  const hash = createHash('sha256');
  for (const file of PYRAMID_SHADERS) {
    const current = readFileSync(resolve(root, file), 'utf8').replaceAll('\r\n', '\n');
    if (git('show', 'HEAD:' + file).replaceAll('\r\n', '\n') !== current) throw Error('Shader differs from HEAD: ' + file);
    hash.update(file + '\0' + current);
  }
  return { revision, shaderSha256: hash.digest('hex') };
}

export function pyramidCases() {
  const suite = buildPyramidSuite();
  const cases = Object.values(suite.bloom).flat();
  return { suite, cases, fields: cases.map((c) => pyramidField(c)) };
}

// Float32 RGBA fields, row-major, alpha 1.
export function encodeRequest(fields, width, height) {
  const pixels = width * height, bytes = Buffer.alloc(16 + fields.length * pixels * 16);
  bytes.writeUInt32LE(MAGIC, 0); bytes.writeUInt32LE(width, 4); bytes.writeUInt32LE(height, 8); bytes.writeUInt32LE(fields.length, 12);
  const out = new Float32Array(bytes.buffer, bytes.byteOffset + 16, fields.length * pixels * 4);
  fields.forEach((field, c) => { for (let p = 0; p < pixels; p++) { for (let k = 0; k < 3; k++) out[(c * pixels + p) * 4 + k] = field[p * 3 + k]; out[(c * pixels + p) * 4 + 3] = 1; } });
  return bytes;
}

export function decodeResponse(bytes, count, width, height) {
  if (bytes.readUInt32LE(0) !== MAGIC || bytes.readUInt32LE(4) !== count) throw Error('Malformed pyramid response');
  const levels = bytes.readUInt32LE(8), nameLength = bytes.readUInt32LE(12), driverLength = bytes.readUInt32LE(16);
  const text = bytes.toString('utf8', 20, 20 + nameLength + driverLength);
  const start = 20 + Math.ceil((nameLength + driverLength) / 4) * 4, pixels = width * height;
  if (bytes.length !== start + count * pixels * 16) throw Error('Pyramid response length does not match');
  const floats = new Float32Array(bytes.buffer.slice(bytes.byteOffset + start, bytes.byteOffset + bytes.length));
  const fields = Array.from({ length: count }, (_, c) => {
    const rgb = new Array(pixels * 3);
    for (let p = 0; p < pixels; p++) for (let k = 0; k < 3; k++) rgb[p * 3 + k] = floats[(c * pixels + p) * 4 + k];
    return rgb;
  });
  return { levels, adapter: text.slice(0, nameLength), driver: text.slice(nameLength), fields };
}

function compileWgsl(slangc, source, entry, stage = 'compute') {
  return execFileSync(slangc, [resolve(REPO_ROOT, source), '-stage', stage, '-entry', entry, '-I', REPO_ROOT,
    '-target', 'wgsl', '-matrix-layout-column-major', '-O2', '-DWEB=1'], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] });
}

// Runs in the page. Mirrors raysynapse/device/webgpu/effects.hpp: one uniform slice per pass,
// mirrored linear sampling, rgba16float levels, then bloomGlow into a storage buffer.
async function runPyramidInPage({ down, up, glow, fields, width, height, levels }) {
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
  const info = adapter.info ?? {};
  const device = await adapter.requestDevice();
  const errors = [];
  device.addEventListener('uncapturederror', (e) => errors.push(e.error?.message || String(e.error)));
  device.pushErrorScope('validation');
  const module = async (code, label) => {
    const m = device.createShaderModule({ code, label });
    const bad = (await m.getCompilationInfo()).messages.filter((x) => x.type === 'error');
    if (bad.length) throw Error(label + ': ' + bad.map((x) => x.message).join('\n'));
    return m;
  };
  const C = GPUShaderStage.COMPUTE;
  const layout = device.createBindGroupLayout({ entries: [
    { binding: 0, visibility: C, buffer: { type: 'uniform' } },
    { binding: 1, visibility: C, texture: { sampleType: 'float' } }, { binding: 2, visibility: C, texture: { sampleType: 'float' } },
    { binding: 3, visibility: C, storageTexture: { access: 'write-only', format: 'rgba16float' } },
    { binding: 4, visibility: C, sampler: { type: 'filtering' } }] });
  const pipeLayout = device.createPipelineLayout({ bindGroupLayouts: [layout] });
  const downPipe = device.createComputePipeline({ layout: pipeLayout, compute: { module: await module(down, 'down'), entryPoint: 'bloomDown' } });
  const upPipe = device.createComputePipeline({ layout: pipeLayout, compute: { module: await module(up, 'up'), entryPoint: 'bloomUp' } });
  const glowPipe = device.createComputePipeline({ layout: 'auto', compute: { module: await module(glow, 'glow'), entryPoint: 'csGlow' } });
  const mirror = device.createSampler({ addressModeU: 'mirror-repeat', addressModeV: 'mirror-repeat', magFilter: 'linear', minFilter: 'linear' });
  const image = (w, h, extra = 0) => device.createTexture({ size: [w, h], format: 'rgba16float',
    usage: GPUTextureUsage.STORAGE_BINDING | GPUTextureUsage.TEXTURE_BINDING | extra });
  const linear = device.createTexture({ size: [width, height], format: 'rgba16float',
    usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST });
  const sizes = [], downs = [], ups = [];
  let w = width, h = height;
  for (let i = 0; i < levels; i++) {
    w = Math.ceil(w / 2); h = Math.ceil(h / 2);
    sizes.push([w, h]); downs.push(image(w, h));
    if (i + 1 < levels) ups.push(image(w, h));
  }
  const passes = 2 * levels - 1;
  const constants = device.createBuffer({ size: passes * 256, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
  const groups = [], dispatch = [];
  const pass = (p, from, to, input, detail, output, pipe) => {
    device.queue.writeBuffer(constants, p * 256, new Float32Array([from[0], from[1], 1 / from[0], 1 / from[1], to[0], to[1], 1 / to[0], 1 / to[1]]));
    groups.push(device.createBindGroup({ layout, entries: [
      { binding: 0, resource: { buffer: constants, offset: p * 256, size: 32 } },
      { binding: 1, resource: input.createView() }, { binding: 2, resource: detail.createView() },
      { binding: 3, resource: output.createView() }, { binding: 4, resource: mirror }] }));
    dispatch.push([pipe, Math.ceil(to[0] / 8), Math.ceil(to[1] / 8)]);
  };
  let p = 0, from = [width, height];
  for (let i = 0; i < levels; i++, p++) {
    const input = i === 0 ? linear : downs[i - 1];
    pass(p, from, sizes[i], input, input, downs[i], downPipe);
    from = sizes[i];
  }
  for (let i = levels - 1; i-- > 0; p++) pass(p, sizes[i + 1], sizes[i], i + 2 === levels ? downs[i + 1] : ups[i + 1], downs[i], ups[i], upPipe);
  const sum = ups.length ? ups[0] : downs[0];
  const frame = device.createBuffer({ size: 112, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
  device.queue.writeBuffer(frame, 80, new Uint32Array([0, width, height, levels]));
  const result = device.createBuffer({ size: width * height * 16, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC });
  const read = device.createBuffer({ size: width * height * 16, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
  const glowGroup = device.createBindGroup({ layout: glowPipe.getBindGroupLayout(0), entries: [
    { binding: 0, resource: { buffer: frame } }, { binding: 5, resource: sum.createView() },
    { binding: 6, resource: mirror }, { binding: 7, resource: { buffer: result } }] });
  // IEEE half from float, round to nearest even, as the D3D12 probe's XMConvertFloatToHalf.
  const f32 = new Float32Array(1), u32 = new Uint32Array(f32.buffer);
  const half = (v) => {
    f32[0] = v; const x = u32[0], sign = (x >>> 16) & 0x8000, e = (x >>> 23) & 0xff, m = x & 0x7fffff;
    if (e === 0xff) return sign | 0x7c00 | (m ? 0x200 : 0);
    const he = e - 127 + 15;
    if (he >= 0x1f) return sign | 0x7c00;
    if (he <= 0) {
      if (he < -10) return sign;
      const mant = m | 0x800000, shift = 14 - he, r = mant >>> shift, rem = mant & ((1 << shift) - 1), halfway = 1 << (shift - 1);
      return sign | (r + (rem > halfway || (rem === halfway && (r & 1)) ? 1 : 0));
    }
    const r = (he << 10) | (m >>> 13), rem = m & 0x1fff;
    return sign | (r + (rem > 0x1000 || (rem === 0x1000 && (r & 1)) ? 1 : 0));
  };
  const out = [];
  for (const field of fields) {
    const data = new Uint16Array(width * height * 4);
    for (let i = 0; i < width * height; i++) { for (let k = 0; k < 3; k++) data[i * 4 + k] = half(field[i * 3 + k]); data[i * 4 + 3] = half(1); }
    device.queue.writeTexture({ texture: linear }, data, { bytesPerRow: width * 8 }, [width, height]);
    const encoder = device.createCommandEncoder();
    const compute = encoder.beginComputePass();
    dispatch.forEach(([pipe, x, y], i) => { compute.setPipeline(pipe); compute.setBindGroup(0, groups[i]); compute.dispatchWorkgroups(x, y); });
    compute.setPipeline(glowPipe); compute.setBindGroup(0, glowGroup); compute.dispatchWorkgroups(Math.ceil(width / 8), Math.ceil(height / 8));
    compute.end();
    encoder.copyBufferToBuffer(result, 0, read, 0, width * height * 16);
    device.queue.submit([encoder.finish()]);
    await read.mapAsync(GPUMapMode.READ);
    const f = new Float32Array(read.getMappedRange().slice(0));
    read.unmap();
    const rgb = new Array(width * height * 3);
    for (let i = 0; i < width * height; i++) for (let k = 0; k < 3; k++) rgb[i * 3 + k] = f[i * 4 + k];
    out.push(rgb);
  }
  const validation = await device.popErrorScope();
  if (validation) errors.push(validation.message);
  device.destroy();
  return { info: { vendor: info.vendor, architecture: info.architecture, description: info.description ?? '', isFallbackAdapter: info.isFallbackAdapter ?? adapter.isFallbackAdapter }, errors, fields: out };
}

async function runWeb(options, cases, fields, suite) {
  const width = suite.dimensions.width, height = suite.dimensions.height;
  const code = {
    down: compileWgsl(options.slangc, 'raysynapse/device/shaders/bloom.slang', 'bloomDown'),
    up: compileWgsl(options.slangc, 'raysynapse/device/shaders/bloom.slang', 'bloomUp'),
    glow: compileWgsl(options.slangc, 'examples/model-viewer/finish-probe/pyramid/glow.slang', 'csGlow'),
  };
  const chromium = await loadPlaywright(options.playwright);
  const server = createServer((req, res) => { res.writeHead(200, { 'Content-Type': 'text/html' }); res.end('<!doctype html><title>Pyramid probe</title>'); });
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const browser = await chromium.launch({ channel: 'chromium', headless: true, args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu'] });
  try {
    const page = await browser.newPage();
    const pageErrors = [];
    page.on('pageerror', (e) => pageErrors.push(e.message));
    await page.goto(`http://127.0.0.1:${server.address().port}/`);
    const result = await page.evaluate(`(${runPyramidInPage.toString()})(${JSON.stringify({ ...code, fields: fields.map((f) => Array.from(f)), width, height, levels: suite.levels })})`);
    if (pageErrors.length || result.errors.length) throw Error('WebGPU errors: ' + [...pageErrors, ...result.errors].join('; '));
    const { gpu } = await (await browser.newBrowserCDPSession()).send('SystemInfo.getInfo');
    const { adapter, driver } = resolveHardware(result.info, gpu.devices[0]);
    const player = createHash('sha256').update(code.down + code.up + code.glow).digest('hex');
    return { device: { backend: 'webgpu', adapter, driver, browser: `Chromium ${browser.version()}`, isFallbackAdapter: result.info.isFallbackAdapter, adapterInfo: result.info, playerSha256: player }, fields: result.fields };
  } finally {
    await browser.close();
    server.close();
  }
}

function runNative(options, cases, fields, suite) {
  const { width, height } = suite.dimensions;
  const dir = dirname(options.out), request = options.out + '.request.bin', response = options.out + '.response.bin';
  mkdirSync(dir, { recursive: true });
  writeFileSync(request, encodeRequest(fields, width, height));
  execFileSync(options.native, [request, response, ...(options.debug ? ['--debug'] : [])], { stdio: 'inherit' });
  const decoded = decodeResponse(readFileSync(response), fields.length, width, height);
  if (decoded.levels !== suite.levels) throw Error(`The probe ran ${decoded.levels} levels, the oracle ${suite.levels}`);
  const shaders = resolve(dirname(options.native), 'shaders');
  const player = createHash('sha256');
  for (const name of ['bloom-down.dxil', 'bloom-up.dxil', 'pyramid-glow.dxil']) player.update(readFileSync(resolve(shaders, name)));
  return { device: { backend: 'd3d12', adapter: decoded.adapter, driver: decoded.driver, isFallbackAdapter: false, debugLayer: !!options.debug, playerSha256: player.digest('hex') }, fields: decoded.fields };
}

export async function capturePyramid(options) {
  if (existsSync(options.out)) throw Error('Choose a fresh output path: ' + options.out);
  const provenance = shaderProvenance();
  const { suite, cases, fields } = pyramidCases();
  const ran = options.web ? await runWeb(options, cases, fields, suite) : runNative(options, cases, fields, suite);
  if (shaderProvenance().shaderSha256 !== provenance.shaderSha256) throw Error('Shader sources changed during capture');
  const capture = {
    schemaVersion: PYRAMID_SCHEMA_VERSION, exposure: 1, dimensions: suite.dimensions, levels: suite.levels, finish: suite.finish,
    device: { ...ran.device, input: 'rgba16f-linear', ...provenance },
    bloomReadbacks: cases.map((c, i) => ({ id: c.id, kind: c.kind, coord: c.coord, inputLinear: c.inputLinear, linearRGB: ran.fields[i] })),
  };
  mkdirSync(dirname(options.out), { recursive: true });
  writeFileSync(options.out, JSON.stringify(capture) + '\n', { flag: 'wx' });
  return { capture, report: evaluatePyramidProbe(capture) };
}

if (import.meta.main) {
  try {
    const options = parseArgs(process.argv.slice(2));
    const { report } = await capturePyramid(options);
    console.log(JSON.stringify(options.evaluate ? report : report.bloomSummary, null, 2));
    if (options.evaluate && !report.numericPassed) process.exitCode = 1;
  } catch (error) {
    console.error(error.stack || error.message);
    process.exitCode = 2;
  }
}
