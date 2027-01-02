import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';

export const REPO_ROOT = resolve(import.meta.dirname, '../../..');
export const PROBE_SLANG = resolve(import.meta.dirname, 'probe.slang');
export const FIELD_SLANG = resolve(import.meta.dirname, 'field.slang');
export const DEFAULT_WGSL_OUT = resolve(REPO_ROOT, 'out/finish-probe/probe.wgsl');
export const SHARED_SHADER_PATHS = Object.freeze([
  'raysynapse/device/shaders/display.slang',
  'raysynapse/device/shaders/resolve.slang',
]);

export function sha256Hex(data) {
  return createHash('sha256').update(data).digest('hex');
}


const sourceText = file => readFileSync(file, 'utf8').replaceAll('\r\n','\n');

// Copy complete production functions unchanged, including conditional branches.
// Isolate the two display expressions from the production resolve entry point.
// Reject source layout changes instead of silently running a stale copy.
export function extractResolve(source) {
  function one(marker) {
    const pos = source.indexOf(marker);
    if (pos < 0 || pos !== source.lastIndexOf(marker)) throw Error('Review resolve shader anchor: ' + marker);
    return pos;
  }
  function body(signature) {
    const start = one(signature), end = source.indexOf('\n}', start);
    if (end < 0) throw Error('Incomplete Slang function: ' + signature);
    return source.slice(start, end + 2);
  }
  const macroStart = one('#if defined(RECONSTRUCTION) && defined(FOUR_SAMPLES) && !defined(WEB)\n');
  const macroEnd = source.indexOf('\n#endif', macroStart);
  if (macroEnd < 0) throw Error('Incomplete Slang macro: RESOLVE_LOOP');
  const lines = [
    source.slice(macroStart, macroEnd + 7),
    'static float bloomExposureScale=1.;',
    body('float3 sceneUnits(float3 stored) {'), body('float4 readScene(int2 p) {'),
    body('float3 bloomPixel(int2 p) {'), body('float3 coveredBloom(int2 p,float3 clearGlow) {'),
    body('float3 opticalBloom(int2 pixel,float3 center) {'),
  ];
  const statement = prefix => {
    const start = one(prefix), end = source.indexOf(';', start);
    if (end < 0) throw Error('Unterminated Slang statement: ' + prefix);
    return source.slice(start, end + 1);
  };
  return [...lines,
    'struct ProbeOutput { float4 display; };',
    'float3 probeDisabled(float3 value) { ProbeOutput o;',
    statement('o.display=float4(toDisplay('), 'return o.display.rgb; }',
    'float3 probeFinished(int2 pixel,float3 value) { ProbeOutput o;',
    statement('float3 bloomCenter=value;'), statement('float3 exposed=max(0,value*frame.ambientExposure.w);'),
    statement('[branch] if(frame.finishBloom.x>0.)'),
    statement('o.display=float4(toFinishedDisplay('), 'return o.display.rgb; }',
  ].join('\n') + '\n';
}

export function hashSharedShaders(repoRoot = REPO_ROOT) {
  const hash = createHash('sha256');
  for (const rel of SHARED_SHADER_PATHS) {
    hash.update(rel, 'utf8');
    hash.update('\0', 'utf8');
    hash.update(sourceText(resolve(repoRoot, rel)));
  }
  return hash.digest('hex');
}

export function buildSlangArgs({
  source = PROBE_SLANG, stage = 'compute', entry = 'csProbe',
  outPath = DEFAULT_WGSL_OUT,
  repoRoot = REPO_ROOT,
} = {}) {
  return [
    source,
    '-stage', stage,
    '-entry', entry,
    '-I', repoRoot, '-I', dirname(outPath),
    '-DPHOTOMETRIC=1', '-DFOUR_SAMPLES=1',
    '-target', 'wgsl',
    '-matrix-layout-column-major',
    '-O2',
    '-DWEB=1',
    '-o', outPath,
  ];
}

export function compileProbeShader({
  outPath = DEFAULT_WGSL_OUT,
  slangc = process.env.SLANGC || 'slangc',
  repoRoot = REPO_ROOT,
} = {}) {
  const resolvedOut = resolve(outPath);
  mkdirSync(dirname(resolvedOut), { recursive: true });
  const shaderSha256 = hashSharedShaders(repoRoot);
  const production = sourceText(resolve(repoRoot, SHARED_SHADER_PATHS[1]));
  const generated = extractResolve(production);
  const include = resolve(dirname(resolvedOut), 'resolve-probe.generated.slang');
  writeFileSync(include, generated);
  function compile(source, stage, entry, result) {
    const args = buildSlangArgs({ source, stage, entry, outPath: result, repoRoot });
    try {
      execFileSync(slangc, args, { stdio: 'pipe', encoding: 'utf8' });
    } catch (error) {
      throw new Error('Failed to compile ' + entry + ': ' + (error.stderr?.trim() || error.message));
    }
    const code = readFileSync(result, 'utf8');
    if (!code.includes('fn ' + entry + '(')) throw Error('Missing compiled entry ' + entry);
    return code;
  }
  const wgslSource = compile(PROBE_SLANG, 'compute', 'csProbe', resolvedOut);
  const vertex = compile(FIELD_SLANG, 'vertex', 'vsField', resolvedOut + '.vs.wgsl');
  const fragment = compile(FIELD_SLANG, 'fragment', 'psField', resolvedOut + '.ps.wgsl');
  if (hashSharedShaders(repoRoot) !== shaderSha256 || readFileSync(include, 'utf8') !== generated)
    throw Error('Shader inputs changed during compilation');
  return {
    wgslPath: resolvedOut, wgslSource, vertex, fragment, shaderSha256,
    extractedSha256: sha256Hex(generated),
    playerSha256: sha256Hex([vertex, fragment, wgslSource].join('\0')),
  };
}

if (import.meta.main) {
  const args = process.argv.slice(2);
  if (args.includes('--help') || args.includes('-h')) {
    console.log('Usage: node examples/model-viewer/finish-probe/compile.mjs [out/finish-probe/probe.wgsl]');
    process.exit(0);
  }
  const outPath = args[0] ? resolve(args[0]) : DEFAULT_WGSL_OUT;
  const result = compileProbeShader({ outPath });
  console.log(JSON.stringify({
    wgslPath: result.wgslPath,
    shaderSha256: result.shaderSha256,
    playerSha256: result.playerSha256,
  }, null, 2));
}
