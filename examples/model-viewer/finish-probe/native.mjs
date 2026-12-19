import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { delimiter, dirname, resolve } from 'node:path';
import { buildReferenceSuite, evaluateProbe } from '../finish-oracle.mjs';
import { captureReference, makeBloomCases, geometryCapture } from './area.mjs';
import { resolveRevision } from './capture.mjs';
import {
  FIELD_SLANG,
  PROBE_SLANG,
  REPO_ROOT,
  SHARED_SHADER_PATHS,
  extractResolve,
  hashSharedShaders,
  sha256Hex,
} from './compile.mjs';
import {
  MODE_AREA,
  MODE_BLOOM,
  MODE_COLOUR,
  PARAMS_BYTE_LENGTH,
  PROBE_WIDTH,
  PROBE_HEIGHT,
  buildBloomField,
  buildSwatchField,
  buildUniformBuffer,
  extractFieldRGB,
  extractPixelRGB,
  extractPixelUnorm8,
  requireFourLanes,
} from './harness.mjs';

export const NATIVE_CPP = resolve(import.meta.dirname, 'native.cpp');
export const DEFAULT_NATIVE_OUT = resolve(REPO_ROOT, 'out/finish-probe/finish-d3d12.json');
export const DEFAULT_NATIVE_BUILD_DIR = resolve(REPO_ROOT, 'out/finish-probe/native');
export const REQ_MAGIC = 0x46505251; // 'FPRQ'
export const RSP_MAGIC = 0x46505253; // 'FPRS'
export const PROTOCOL_VERSION = 1;
export const NVIDIA_VENDOR_ID = 0x10de;
export const DEFAULT_TIMEOUT_MS = 120_000;

const DXBC_MAGIC = Buffer.from('DXBC', 'ascii');
const REQ_HEADER_BYTES = 24;
const RSP_HEADER_BYTES = 44;

const USAGE = `Usage: node examples/model-viewer/finish-probe/native.mjs [options]

Compiles field.slang and probe.slang to DXIL via slangc, builds native.cpp with
MSVC cl.exe (x64 C++23 developer prompt), executes the 4x MSAA raster + compute
probe on a hardware NVIDIA RTX 4090 D3D12 adapter, and writes a Schema 2 JSON
readback file for finish-oracle.mjs.

Options:
  --compile-only      Build and check the request offline, without using a GPU
  --out <path>        Output JSON path (default: out/finish-probe/finish-d3d12.json)
  --build-dir <path>  Parent of fresh artifact directory (default: out/finish-probe/native)
  --slangc <path>     Path to slangc executable (default: SLANGC env or "slangc")
  --cl <path>         Path to MSVC cl.exe (default: "cl.exe")
  --revision <40-hex> Assert checkout revision or supply export revision
  --driver <version>  Require this exact DXGI driver version (default: FINISH_DRIVER)
  --adapter <name>    Require this substring in the active DXGI adapter name
  --debug             Enable D3D12 debug layer validation inside native.exe
  --coverage-input    Provide geometric alpha, keep post-coverage extraction as control
  --coverage-bloom    Provide geometric alpha and use production coverage extraction
  --geometry <mode>   Rasterize squares at nominal or dense scale (use nominal or dense)
  --eval              Print numeric results and return 1 for a missed target
  --help, -h          Show this help`;

const sourceText = (file) => readFileSync(file, 'utf8').replaceAll('\r\n', '\n');

export function parseNativeArgs(argv) {
  const options = {
    out: DEFAULT_NATIVE_OUT,
    buildDir: DEFAULT_NATIVE_BUILD_DIR,
    slangc: process.env.SLANGC || 'slangc',
    cl: 'cl.exe',
    revision: process.env.FINISH_REVISION,
    driver: process.env.FINISH_DRIVER,
    adapter: process.env.FINISH_ADAPTER,
    compileOnly: false,
    debug: false,
    evaluate: false,
    help: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    const next = () => {
      if (i + 1 >= argv.length || argv[i + 1].startsWith('--')) {
        throw new RangeError(`Missing value for ${arg}`);
      }
      return argv[++i];
    };
    if (arg === '--help' || arg === '-h') options.help = true;
    else if (arg === '--coverage-bloom') options.coverageBloom = true;
    else if (arg === '--coverage-input') options.coverageInput = true;
    else if (arg === '--geometry') {
      options.geometry = next();
      if (!['nominal', 'dense'].includes(options.geometry)) throw new RangeError('Expected nominal or dense');
    } else if (arg === '--out') options.out = resolve(next());
    else if (arg === '--build-dir') options.buildDir = resolve(next());
    else if (arg === '--slangc') options.slangc = next();
    else if (arg === '--cl') options.cl = next();
    else if (arg === '--revision') options.revision = next();
    else if (arg === '--driver') options.driver = next();
    else if (arg === '--adapter') options.adapter = next();
    else if (arg === '--compile-only') options.compileOnly = true;
    else if (arg === '--debug') options.debug = true;
    else if (arg === '--eval') options.evaluate = true;
    else throw new RangeError(`Unknown option "${arg}"`);
  }
  if (options.compileOnly && (options.debug || options.evaluate))
    throw new RangeError('--compile-only cannot run a GPU evaluation or debug layer');
  if (options.geometry && (options.coverageBloom || options.coverageInput))
    throw new RangeError('--geometry records both bloom paths with hardware sample coverage');
  if (options.coverageBloom && options.coverageInput)
    throw new RangeError('Choose one of --coverage-bloom or --coverage-input');
  return options;
}

export function buildNativeSlangArgs({
  source = PROBE_SLANG,
  stage = 'compute',
  entry = 'csProbe',
  outPath = resolve(DEFAULT_NATIVE_BUILD_DIR, 'csProbe.dxil'),
  repoRoot = REPO_ROOT,
} = {}) {
  return [
    source,
    '-stage', stage,
    '-entry', entry,
    '-I', repoRoot,
    '-I', dirname(outPath),
    '-DPHOTOMETRIC=1',
    '-DFOUR_SAMPLES=1',
    '-target', 'dxil',
    '-profile', 'sm_6_5',
    '-matrix-layout-column-major',
    '-O2',
    '-o', outPath,
  ];
}

export function buildClArgs({
  source = NATIVE_CPP,
  buildDir = DEFAULT_NATIVE_BUILD_DIR,
} = {}) {
  const dir = resolve(buildDir);
  const objPath = resolve(dir, 'native.obj');
  const exePath = resolve(dir, 'native.exe');
  return {
    objPath,
    exePath,
    args: [
      '/nologo',
      '/std:c++latest',
      '/W4',
      '/permissive-',
      '/Zc:__cplusplus',
      '/utf-8',
      '/EHsc',
      '/O2',
      '/DNOMINMAX',
      '/DWIN32_LEAN_AND_MEAN',
      '/DUNICODE',
      '/D_UNICODE',
      `/Fo${objPath}`,
      `/Fe${exePath}`,
      resolve(source),
      '/link',
      'd3d12.lib',
      'dxgi.lib',
    ],
  };
}

// Some developer shells put an older VS dxcompiler.dll ahead of the Windows
// SDK's dxil.dll. Feed Slang a matched pair without changing the caller's PATH.
function sdkEnvironment() {
  const env = { ...process.env };
  if (env.WindowsSdkVerBinPath) {
    const dir = resolve(env.WindowsSdkVerBinPath, 'x64');
    if (['dxcompiler.dll', 'dxil.dll'].every(name => existsSync(resolve(dir, name)))) {
      const key = Object.keys(env).find(k => k.toUpperCase() === 'PATH') ?? 'PATH';
      env[key] = dir + delimiter + (env[key] ?? '');
    }
  }
  return env;
}

function compiledDigest(vs, ps, cs) {
  const sep = Buffer.from([0]);
  return sha256Hex(Buffer.concat([vs, sep, ps, sep, cs]));
}

export function compileNativeShaders({
  buildDir = DEFAULT_NATIVE_BUILD_DIR,
  slangc = process.env.SLANGC || 'slangc',
  repoRoot = REPO_ROOT,
  timeoutMs = DEFAULT_TIMEOUT_MS,
} = {}) {
  const dir = resolve(buildDir);
  mkdirSync(dir, { recursive: true });
  const shaderSha256 = hashSharedShaders(repoRoot);
  const production = sourceText(resolve(repoRoot, SHARED_SHADER_PATHS[1]));
  const generated = extractResolve(production);
  const includePath = resolve(dir, 'resolve-probe.generated.slang');
  writeFileSync(includePath, generated, 'utf8');

  function compile(source, stage, entry, fileName) {
    const outPath = resolve(dir, fileName);
    const args = buildNativeSlangArgs({ source, stage, entry, outPath, repoRoot });
    try {
      execFileSync(slangc, args, { stdio: 'pipe', encoding: 'utf8', timeout: timeoutMs, env: sdkEnvironment() });
    } catch (error) {
      throw new Error(`Failed to compile ${entry} to DXIL: ${error.stderr?.trim() || error.message}`);
    }
    const bytes = readFileSync(outPath);
    if (bytes.length < 4 || !bytes.subarray(0, 4).equals(DXBC_MAGIC)) {
      throw new Error(`Compiled ${entry} DXIL is missing DXBC container header: ${outPath}`);
    }
    return { outPath, bytes };
  }

  const vs = compile(FIELD_SLANG, 'vertex', 'vsField', 'vsField.dxil');
  const ps = compile(FIELD_SLANG, 'fragment', 'psField', 'psField.dxil');
  const cs = compile(PROBE_SLANG, 'compute', 'csProbe', 'csProbe.dxil');

  if (hashSharedShaders(repoRoot) !== shaderSha256 || readFileSync(includePath, 'utf8') !== generated) {
    throw new Error('Shader inputs changed during DXIL compilation');
  }

  return {
    buildDir: dir,
    vsPath: vs.outPath,
    psPath: ps.outPath,
    csPath: cs.outPath,
    shaderSha256,
    extractedSha256: sha256Hex(generated),
    playerSha256: compiledDigest(vs.bytes, ps.bytes, cs.bytes),
  };
}

export function compileNativeExecutable({
  buildDir = DEFAULT_NATIVE_BUILD_DIR,
  cl = 'cl.exe',
  timeoutMs = DEFAULT_TIMEOUT_MS,
} = {}) {
  if (process.platform !== 'win32') {
    throw new Error('Native D3D12 finish probe is supported on Windows x64 only.');
  }
  const dir = resolve(buildDir);
  mkdirSync(dir, { recursive: true });
  const { exePath, args } = buildClArgs({ source: NATIVE_CPP, buildDir: dir });
  try {
    const log = execFileSync(cl, args, { stdio: 'pipe', encoding: 'utf8', timeout: timeoutMs });
    if (/warning /i.test(log)) process.stderr.write(log);
  } catch (error) {
    const detail = [error.stdout, error.stderr].filter(Boolean).join('\n').trim();
    throw new Error(`Failed to compile native.cpp with ${cl}: ${detail || error.message}`);
  }
  if (!existsSync(exePath)) {
    throw new Error(`MSVC did not produce expected executable: ${exePath}`);
  }
  return exePath;
}

export function encodeNativeRequest({
  width,
  height,
  colourUniforms,
  bloomUniforms,
  colourFields,
  bloomFields,
}) {
  if (width !== PROBE_WIDTH || height !== PROBE_HEIGHT)
    throw new RangeError('Schema 2 needs exactly 21x16 fields');
  if (!(colourUniforms instanceof ArrayBuffer) || colourUniforms.byteLength !== PARAMS_BYTE_LENGTH ||
      !(bloomUniforms instanceof ArrayBuffer) || bloomUniforms.byteLength !== PARAMS_BYTE_LENGTH) {
    throw new RangeError(`Uniform buffers must be ${PARAMS_BYTE_LENGTH}-byte ArrayBuffers`);
  }
  if (!Array.isArray(colourFields) || colourFields.length !== 35 ||
      !Array.isArray(bloomFields) || bloomFields.length !== (new Float32Array(bloomUniforms)[2] === MODE_AREA ? 256 : 41))
    throw new RangeError('Expected 35 colour fields and 41 bloom fields or 256 geometry fields');

  const vec4Bytes = width * height * 16;
  const totalBytes =
    REQ_HEADER_BYTES + 2 * PARAMS_BYTE_LENGTH + (colourFields.length + bloomFields.length) * vec4Bytes;
  const out = Buffer.allocUnsafe(totalBytes);
  out.writeUInt32LE(REQ_MAGIC, 0);
  out.writeUInt32LE(PROTOCOL_VERSION, 4);
  out.writeUInt32LE(width, 8);
  out.writeUInt32LE(height, 12);
  out.writeUInt32LE(colourFields.length, 16);
  out.writeUInt32LE(bloomFields.length, 20);

  let offset = REQ_HEADER_BYTES;
  Buffer.from(colourUniforms).copy(out, offset);
  offset += PARAMS_BYTE_LENGTH;
  Buffer.from(bloomUniforms).copy(out, offset);
  offset += PARAMS_BYTE_LENGTH;

  for (const field of [...colourFields, ...bloomFields]) {
    if (!(field instanceof Float32Array) || field.byteLength !== vec4Bytes) {
      throw new RangeError(`Expected Float32Array of ${vec4Bytes} bytes`);
    }
    Buffer.from(field.buffer, field.byteOffset, field.byteLength).copy(out, offset);
    offset += vec4Bytes;
  }
  return out;
}

export function decodeNativeResponse(buffer, { width, height, colourCases, bloomCases }) {
  if (!Buffer.isBuffer(buffer) || buffer.length < RSP_HEADER_BYTES) {
    throw new RangeError('Truncated native probe response');
  }
  const magic = buffer.readUInt32LE(0);
  const version = buffer.readUInt32LE(4);
  const rspWidth = buffer.readUInt32LE(8);
  const rspHeight = buffer.readUInt32LE(12);
  const sampleCount = buffer.readUInt32LE(16);
  const colourCount = buffer.readUInt32LE(20);
  const bloomCount = buffer.readUInt32LE(24);
  const vendorId = buffer.readUInt32LE(28);
  const deviceId = buffer.readUInt32LE(32);
  const adapterLen = buffer.readUInt32LE(36);
  const driverLen = buffer.readUInt32LE(40);

  if (magic !== RSP_MAGIC || version !== PROTOCOL_VERSION) {
    throw new RangeError('Invalid native probe response header');
  }
  if (rspWidth !== width || rspHeight !== height || sampleCount !== 4) {
    throw new RangeError(`Unexpected response geometry ${rspWidth}x${rspHeight} (${sampleCount}x MSAA)`);
  }
  if (colourCount !== colourCases.length || bloomCount !== bloomCases.length) {
    throw new RangeError('Native probe response case count mismatch');
  }

  const pixelCount = width * height;
  const vec4Bytes = pixelCount * 16;
  const metaBytes = RSP_HEADER_BYTES + adapterLen + driverLen;
  const padBytes = (4 - (metaBytes % 4)) % 4;
  const dataStart = metaBytes + padBytes;
  const expectedLength = dataStart + (colourCount * 3 + bloomCount) * vec4Bytes;
  if (buffer.length !== expectedLength) {
    throw new RangeError(`Native response length mismatch: got ${buffer.length}, expected ${expectedLength}`);
  }

  const adapter = buffer.subarray(RSP_HEADER_BYTES, RSP_HEADER_BYTES + adapterLen).toString('utf8');
  const driver = buffer
    .subarray(RSP_HEADER_BYTES + adapterLen, RSP_HEADER_BYTES + adapterLen + driverLen)
    .toString('utf8');

  // The host transmits little-endian float4 or uint4 fields. Copy out of
  // Buffer's possibly unaligned backing store before making a typed view.
  const slice = offset => Uint8Array.from(buffer.subarray(offset, offset + vec4Bytes)).buffer;
  const sliceF32 = offset => new Float32Array(slice(offset));
  const sliceU32 = offset => new Uint32Array(slice(offset));

  let cursor = dataStart;
  let verifiedLanePixels = 0;
  const colourReadbacks = [];
  for (const swatch of colourCases) {
    const linearData = sliceF32(cursor);
    cursor += vec4Bytes;
    const disabledData = sliceU32(cursor);
    cursor += vec4Bytes;
    const finishedData = sliceU32(cursor);
    cursor += vec4Bytes;
    requireFourLanes(linearData, pixelCount);
    verifiedLanePixels += pixelCount;
    const [cx, cy] = swatch.coord;
    colourReadbacks.push({
      id: swatch.id,
      coord: swatch.coord,
      inputLinear: swatch.inputLinear,
      disabledLinear: extractPixelRGB(linearData, cx, cy, width),
      disabledEncoded: extractPixelUnorm8(disabledData, cx, cy, width),
      finishedEncoded: extractPixelUnorm8(finishedData, cx, cy, width),
    });
  }

  const bloomReadbacks = [];
  for (const item of bloomCases) {
    const bloomData = sliceF32(cursor);
    cursor += vec4Bytes;
    requireFourLanes(bloomData, pixelCount);
    verifiedLanePixels += pixelCount;
    bloomReadbacks.push({
      id: item.id,
      kind: item.kind,
      coord: item.coord,
      inputLinear: item.inputLinear,
      linearRGB: extractFieldRGB(bloomData, width, height),
    });
  }

  return {
    adapter,
    driver,
    vendorId,
    deviceId,
    sampleCount,
    verifiedLanePixels,
    colourReadbacks,
    bloomReadbacks,
  };
}

export function resolveNativeHardware(info, options = {}) {
  const adapter = info?.adapter?.trim();
  const driver = info?.driver?.trim();
  if (info?.vendorId !== NVIDIA_VENDOR_ID || !adapter || !/\bRTX 4090\b/i.test(adapter) ||
      /software|warp|swiftshader|llvmpipe|basic render|synthetic|laptop/i.test(adapter) ||
      !Number.isInteger(info.deviceId) || info.deviceId < 1 || info.deviceId > 65535 ||
      !driver || !/^\d+(\.\d+){3}$/.test(driver) || driver === '0.0.0.0') {
    throw new RangeError(
      'Expected a hardware NVIDIA RTX 4090 D3D12 adapter and DXGI driver version, got ' +
      JSON.stringify({ adapter, driver, vendorId: info?.vendorId, deviceId: info?.deviceId }),
    );
  }
  if (options.adapter && !adapter.includes(options.adapter)) {
    throw new RangeError('Adapter mismatch: ' + adapter);
  }
  if (options.driver && driver !== options.driver) {
    throw new RangeError('Driver mismatch: ' + driver);
  }
  return { adapter, driver };
}

export function assembleNativePayload({ reference, device, colourReadbacks, bloomReadbacks }) {
  if (!reference || reference.schemaVersion !== 2) {
    throw new RangeError('Expected schema version 2 reference suite');
  }
  if (!device || device.backend !== 'd3d12' || device.isFallbackAdapter !== false) {
    throw new RangeError('Expected non-fallback D3D12 hardware provenance');
  }
  if (typeof device.adapter !== 'string' || !/\bRTX 4090\b/i.test(device.adapter) ||
      /software|warp|swiftshader|llvmpipe|basic render|synthetic|laptop/i.test(device.adapter)) {
    throw new RangeError('Expected a hardware RTX 4090 adapter');
  }
  if (typeof device.driver !== 'string' || !device.driver.trim() || device.driver.trim() === '0.0.0.0') {
    throw new RangeError('device.driver must be a non-empty DXGI driver string');
  }
  if (typeof device.revision !== 'string' || !/^[a-f0-9]{40}$/.test(device.revision)) {
    throw new RangeError('device.revision must be a 40-character lowercase hex string');
  }
  if (!['verified-head-shaders', 'supplied-unverified'].includes(device.revisionSource))
    throw new RangeError('Missing revision provenance');
  for (const key of ['shaderSha256', 'extractedSha256', 'playerSha256']) {
    if (typeof device[key] !== 'string' || !/^[a-f0-9]{64}$/.test(device[key])) {
      throw new RangeError(`device.${key} must be a 64-character lowercase hex string`);
    }
  }
  const expectedPixels =
    (colourReadbacks.length + bloomReadbacks.length) *
    reference.dimensions.width * reference.dimensions.height;
  if (device.samples !== 4 || device.harness !== 'msaa4-raster-compute' ||
      device.verifiedLanePixels !== expectedPixels) {
    throw new RangeError('Expected verified four-sample raster attachments');
  }
  if (colourReadbacks.length !== Object.values(reference.colour).flat().length ||
      bloomReadbacks.length !== Object.values(reference.bloom).flat().length) {
    throw new RangeError('Incomplete colour or bloom readbacks');
  }
  return {
    schemaVersion: reference.schemaVersion,
    dimensions: {
      width: reference.dimensions.width,
      height: reference.dimensions.height,
    },
    exposure: reference.exposure,
    finish: { ...reference.finish },
    device: { ...device },
    colourReadbacks,
    bloomReadbacks,
  };
}

export function captureNativeProbe(options) {
  if (process.platform !== 'win32') throw new Error('Native D3D12 capture requires Windows x64.');
  const provenance = options.compileOnly ? null : resolveRevision(options.revision);
  if (!options.compileOnly && existsSync(options.out)) throw new Error('Choose a fresh output path: ' + options.out);

  // A second process can run the probe concurrently. Never mix a new request
  // with an old or neighbouring job's executable, shaders or binary response.
  const parent = options.buildDir ?? DEFAULT_NATIVE_BUILD_DIR;
  mkdirSync(parent, { recursive: true });
  const buildDir = mkdtempSync(resolve(parent, 'run-'));
  const compiled = compileNativeShaders({ buildDir, slangc: options.slangc });
  const exePath = compileNativeExecutable({ buildDir, cl: options.cl });

  const reference = captureReference(buildReferenceSuite(), options.geometry);
  const { width, height } = reference.dimensions;
  const colourCases = Object.values(reference.colour).flat().map(({ id, coord, inputLinear }) => ({
    id, coord, inputLinear,
  }));
  const bloomCases = makeBloomCases(reference);

  const colourUniforms = buildUniformBuffer({
    width, height, mode: MODE_COLOUR, finish: reference.finish, exposure: reference.exposure,
    coverageBloom: options.coverageBloom, coverageInput: options.coverageInput,
  });
  const bloomUniforms = buildUniformBuffer({
    width, height, mode: options.geometry ? MODE_AREA : MODE_BLOOM, finish: reference.finish, exposure: reference.exposure,
    coverageBloom: options.coverageBloom, coverageInput: options.coverageInput,
  });
  const colourFields = colourCases.map((c) => buildSwatchField(c.inputLinear, width, height));
  const bloomFields = bloomCases.map((c) => buildBloomField(c, width, height));

  const requestPath = resolve(compiled.buildDir, 'request.bin');
  const responsePath = resolve(compiled.buildDir, 'response.bin');
  writeFileSync(
    requestPath,
    encodeNativeRequest({ width, height, colourUniforms, bloomUniforms, colourFields, bloomFields }),
  );

  const runArgs = options.compileOnly ? ['--check-request', requestPath]
    : [compiled.vsPath, compiled.psPath, compiled.csPath, requestPath, responsePath];
  if (options.debug) runArgs.push('--debug');
  try {
    execFileSync(exePath, runArgs, { stdio: ['ignore', 'pipe', 'inherit'], timeout: DEFAULT_TIMEOUT_MS });
  } catch (error) {
    throw new Error('Native finish probe failed: ' + error.message);
  }

  const digest = compiledDigest(...[compiled.vsPath, compiled.psPath, compiled.csPath].map(file => readFileSync(file)));
  if (digest !== compiled.playerSha256 || compiled.shaderSha256 !== hashSharedShaders())
    throw new Error('Shader inputs changed during native probe');
  if (options.compileOnly) {
    return { buildDir, exePath, requestPath, compiled, mode: 'offline-build', hardwarePassed: false };
  }

  const gpuResult = decodeNativeResponse(readFileSync(responsePath), {
    width, height, colourCases, bloomCases,
  });
  const { adapter, driver } = resolveNativeHardware(gpuResult, options);

  const after = resolveRevision(provenance.revision);
  if (after.revisionSource !== provenance.revisionSource) throw Error('Revision source changed during capture');

  const capture = assembleNativePayload({
    reference,
    device: {
      backend: 'd3d12',
      adapter,
      isFallbackAdapter: false,
      samples: gpuResult.sampleCount,
      verifiedLanePixels: gpuResult.verifiedLanePixels,
      adapterInfo: {
        vendorId: gpuResult.vendorId,
        deviceId: gpuResult.deviceId,
        description: gpuResult.adapter,
      },
      driver,
      ...provenance,
      shaderSha256: compiled.shaderSha256,
      playerSha256: compiled.playerSha256,
      harness: 'msaa4-raster-compute',
      bloomPath: options.geometry ? 'both' : options.coverageBloom ? 'sample' : 'resolved',
      coverage: options.geometry ? 'raster' : options.coverageBloom || options.coverageInput ? 'area' : 'opaque',
      extractedSha256: compiled.extractedSha256,
    },
    colourReadbacks: gpuResult.colourReadbacks,
    bloomReadbacks: gpuResult.bloomReadbacks,
  });

  // Preserve all measured numbers (including expected baseline defects); reject malformed captures.
  const payload = options.geometry ? geometryCapture(capture, options.geometry) : capture;
  const report = options.geometry ? payload.report : evaluateProbe(payload);
  mkdirSync(dirname(options.out), { recursive: true });
  writeFileSync(options.out, `${JSON.stringify(payload, null, 2)}\n`, { flag: 'wx' });
  return { outPath: options.out, buildDir: compiled.buildDir, exePath, payload, report };
}

if (import.meta.main) {
  try {
    const options = parseNativeArgs(process.argv.slice(2));
    if (options.help) {
      console.log(USAGE);
      process.exit(0);
    }
    const result = captureNativeProbe(options);
    if (options.compileOnly) {
      console.log(JSON.stringify(result, null, 2));
      process.exit(0);
    }
    const { outPath, buildDir, exePath, payload, report } = result;
    if (options.evaluate) {
      console.log(JSON.stringify({ outPath, buildDir, exePath, report }, null, 2));
      if (!report.numericPassed) process.exitCode = 1;
    } else {
      console.log(JSON.stringify({
        outPath,
        buildDir,
        exePath,
        device: payload.device,
        colourReadbacks: payload.colourReadbacks.length,
        bloomReadbacks: (payload.results ?? payload.bloomReadbacks).length,
      }, null, 2));
    }
  } catch (error) {
    console.error(error.message);
    process.exitCode = 2;
  }
}
