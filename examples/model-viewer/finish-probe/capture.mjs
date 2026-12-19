import { execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { dirname, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { buildReferenceSuite, evaluateProbe } from '../finish-oracle.mjs';
import { captureReference, makeBloomCases, geometryCapture } from './area.mjs';
import {
  DEFAULT_WGSL_OUT,
  REPO_ROOT,
  compileProbeShader,
  hashSharedShaders,
  SHARED_SHADER_PATHS,
} from './compile.mjs';
import { assembleProbePayload } from './harness.mjs';

const HOST = '127.0.0.1';
const RUNNER_FILE = resolve(import.meta.dirname, 'webgpu-runner.mjs');
const HARNESS_FILE = resolve(import.meta.dirname, 'harness.mjs');

const USAGE = `Usage: node examples/model-viewer/finish-probe/capture.mjs [options]

Compiles probe.slang to WGSL via slangc, dispatches it on real WebGPU in Chromium
via Playwright, and writes a Schema 2 readback JSON file for finish-oracle.mjs.

Options:
  --out <path>              Output JSON path (default: out/finish-probe/finish-webgpu.json)
  --slangc <path>           Path to slangc executable (default: SLANGC env or "slangc")
  --revision <40-hex>       Assert checkout revision or supply export revision
  --driver <version>        Require this driver version from Chromium (default: FINISH_DRIVER)
  --adapter <name>          Require this substring of the active device name
  --playwright <spec>       Playwright package or entry file (default: PLAYWRIGHT_MODULE)
  --channel <name>          Playwright Chromium channel (e.g. chrome, msedge)
  --executable-path <path>  Explicit Chromium executable path
  --headed                  Launch Chromium with a visible window (default: headless)
  --coverage-input    Provide geometric alpha, keep post-coverage extraction as control
  --coverage-bloom    Provide geometric alpha and use production coverage extraction
  --geometry <mode>   Rasterize squares at nominal or dense scale (use nominal or dense)
  --eval                    Print numeric results and return 1 for a missed target
  --help, -h                Show this help`;

export function parseArgs(argv) {
  const options = {
    out: resolve(REPO_ROOT, 'out/finish-probe/finish-webgpu.json'),
    slangc: process.env.SLANGC || 'slangc',
    revision: process.env.FINISH_REVISION,
    driver: process.env.FINISH_DRIVER,
    adapter: process.env.FINISH_ADAPTER,
    playwright: process.env.PLAYWRIGHT_MODULE,
    channel: 'chromium',
    executablePath: undefined,
    headless: true,
    evaluate: false,
    help: false,
  };
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i];
    const next = () => {
      if (i + 1 >= argv.length || argv[i + 1].startsWith('--')) throw new RangeError(`Missing value for ${arg}`);
      return argv[++i];
    };
    if (arg === '--help' || arg === '-h') options.help = true;
    else if (arg === '--coverage-bloom') options.coverageBloom = true;
    else if (arg === '--coverage-input') options.coverageInput = true;
    else if (arg === '--geometry') {
      options.geometry = next();
      if (!['nominal', 'dense'].includes(options.geometry)) throw new RangeError('Expected nominal or dense');
    } else if (arg === '--out') options.out = resolve(next());
    else if (arg === '--slangc') options.slangc = next();
    else if (arg === '--revision') options.revision = next();
    else if (arg === '--driver') options.driver = next();
    else if (arg === '--adapter') options.adapter = next();
    else if (arg === '--playwright') options.playwright = next();
    else if (arg === '--channel') options.channel = next();
    else if (arg === '--executable-path') options.executablePath = resolve(next());
    else if (arg === '--headed') options.headless = false;
    else if (arg === '--headless') options.headless = true;
    else if (arg === '--eval') options.evaluate = true;
    else throw new RangeError(`Unknown option "${arg}"`);
  }
  if (options.geometry && (options.coverageBloom || options.coverageInput))
    throw new RangeError('--geometry records both bloom paths with hardware sample coverage');
  if (options.coverageBloom && options.coverageInput)
    throw new RangeError('Choose one of --coverage-bloom or --coverage-input');
  return options;
}

// In an export there is no commit database. Never imply that a supplied revision
// was verified. The independent shader and program digests remain in both cases.
function gitReader(repoRoot) {
  if (!existsSync(resolve(repoRoot, '.git'))) return null;
  return (...args) => execFileSync('git', args, { cwd: repoRoot, encoding: 'utf8', stdio: 'pipe' });
}
export function resolveRevision(explicit, repoRoot = REPO_ROOT, git = gitReader(repoRoot)) {
  const claimed = explicit?.trim().toLowerCase();
  if (claimed !== undefined && !/^[a-f0-9]{40}$/.test(claimed))
    throw new RangeError('Expected --revision to be a full 40-character SHA.');
  if (git) {
    try {
      const head = git('rev-parse', '--verify', 'HEAD').trim();
      if (!/^[a-f0-9]{40}$/.test(head) || (claimed && claimed !== head))
        throw new Error('Revision does not match HEAD: ' + head);
      for (const file of SHARED_SHADER_PATHS) {
        const original = git('show', 'HEAD:' + file).replaceAll('\r\n', '\n');
        const current = readFileSync(resolve(repoRoot, file), 'utf8').replaceAll('\r\n', '\n');
        if (original !== current) throw new Error('Shared shader differs from HEAD: ' + file);
      }
      if (git('rev-parse', '--verify', 'HEAD').trim() !== head) throw new Error('HEAD changed during verification');
      return { revision: head, revisionSource: 'verified-head-shaders' };
    } catch (error) {
      if (error.code !== 'ENOENT' || error.syscall !== 'spawnSync git') throw error;
    }
  }
  if (!claimed) throw new RangeError('Export or missing Git: provide --revision <40-hex> or set FINISH_REVISION.');
  return { revision: claimed, revisionSource: 'supplied-unverified' };
}

// Adapter.info is commonly masked in Chromium. Identify the active hardware
// through CDP, and treat CLI values only as optional assertions.
export function resolveHardware(info, active, options = {}) {
  const name = active?.deviceString?.trim(), driver = active?.driverVersion?.trim();
  const match = /\bRTX 4090\b/i;
  if (info?.vendor !== 'nvidia' || info.isFallbackAdapter !== false ||
      !match.test(name) || /software|warp|swiftshader|llvmpipe/i.test(name) ||
      (info.description?.trim() && !match.test(info.description)) || !driver)
    throw Error('Expected an active hardware RTX 4090 and driver string, got ' + JSON.stringify({info, active}));
  if (options.adapter && !name.includes(options.adapter)) throw Error('Adapter mismatch: ' + name);
  if (options.driver && driver !== options.driver) throw Error('Driver mismatch: ' + driver);
  return { adapter: name, driver };
}

export async function loadPlaywright(spec) {
  const candidates = spec ? [spec] : ['playwright', 'playwright-core'];
  const errors = [];
  for (const candidate of candidates) {
    try {
      const target = existsSync(candidate) ? pathToFileURL(resolve(candidate)).href : candidate;
      const mod = await import(target);
      const chromium = mod.chromium ?? mod.default?.chromium;
      if (!chromium) throw new Error(`Module "${candidate}" does not export chromium`);
      return chromium;
    } catch (error) {
      errors.push(`${candidate}: ${error.message}`);
    }
  }
  throw new Error(
    `Playwright is required for WebGPU capture. Install playwright or pass --playwright <path>.\n${errors.join('\n')}`,
  );
}

export async function createProbeServer() {
  const html = `<!doctype html>
<meta charset="utf-8">
<title>RaySynapse Finish Probe</title>
<script type="module">
import { runWebGpuProbe } from './webgpu-runner.mjs';
window.runFinishProbe = runWebGpuProbe;
</script>`;
  const routes = new Map([
    ['/', { type: 'text/html; charset=utf-8', body: Buffer.from(html, 'utf8') }],
    ['/webgpu-runner.mjs', { type: 'text/javascript; charset=utf-8', body: readFileSync(RUNNER_FILE) }],
    ['/harness.mjs', { type: 'text/javascript; charset=utf-8', body: readFileSync(HARNESS_FILE) }],
  ]);

  const server = createServer((req, res) => {
    const localPort = req.socket?.localPort;
    if (req.headers.host !== `${HOST}:${localPort}`) {
      res.writeHead(403, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('Forbidden\n');
      return;
    }
    if (req.method !== 'GET') {
      res.writeHead(405, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('Method Not Allowed\n');
      return;
    }
    const route = routes.get(req.url);
    if (!route) {
      res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('Not Found\n');
      return;
    }
    res.writeHead(200, {
      'Cache-Control': 'no-store',
      'Content-Type': route.type,
      'Content-Length': route.body.length,
      'X-Content-Type-Options': 'nosniff',
    });
    res.end(route.body);
  });

  server.listen(0, HOST);
  await once(server, 'listening');
  const address = server.address();
  const url = `http://${HOST}:${address.port}/`;
  const close = () => new Promise((resolveClose, rejectClose) => {
    server.close((error) => (error ? rejectClose(error) : resolveClose()));
    server.closeAllConnections?.();
  });
  return { url, close };
}

export async function captureWebGpuProbe(options) {
  const provenance = resolveRevision(options.revision);
  if (existsSync(options.out)) throw Error('Choose a fresh output path: ' + options.out);
  const compiled = compileProbeShader({ outPath: DEFAULT_WGSL_OUT, slangc: options.slangc });

  const reference = captureReference(buildReferenceSuite(), options.geometry);
  const colourCases = Object.values(reference.colour).flat().map(({ id, coord, inputLinear }) => ({
    id,
    coord,
    inputLinear,
  }));
  const bloomCases = makeBloomCases(reference);

  const chromium = await loadPlaywright(options.playwright);
  const server = await createProbeServer();
  let browser;
  try {
    const launchArgs = ['--force-high-performance-gpu'];
    const launchOptions = {
      headless: options.headless,
      args: launchArgs,
    };
    if (options.channel) launchOptions.channel = options.channel;
    if (options.executablePath) launchOptions.executablePath = options.executablePath;

    browser = await chromium.launch(launchOptions);
    const browserVersion = `Chromium ${browser.version()}`;
    const page = await browser.newPage();
    const pageErrors = [];
    page.on('pageerror', (error) => pageErrors.push(error.message));

    await page.goto(server.url, { waitUntil: 'domcontentloaded' });
    await page.waitForFunction(() => typeof window.runFinishProbe === 'function');

    const gpuResult = await page.evaluate(
      (payload) => window.runFinishProbe(payload),
      {
        wgsl: compiled.wgslSource, vertex: compiled.vertex, fragment: compiled.fragment,
        colourCases,
        bloomCases,
        dimensions: reference.dimensions,
        exposure: reference.exposure,
        finish: reference.finish,
        coverageBloom: options.coverageBloom, coverageInput: options.coverageInput,
      },
    );
    if (pageErrors.length) {
      throw new Error(`Browser page errors: ${pageErrors.join('; ')}`);
    }

    const cdp = await browser.newBrowserCDPSession();
    const { gpu } = await cdp.send('SystemInfo.getInfo');
    const { adapter, driver } = resolveHardware(gpuResult.adapterInfo, gpu.devices[0], options);
    if (compiled.shaderSha256 !== hashSharedShaders()) throw Error('Shader sources changed during capture');
    const after = resolveRevision(provenance.revision);
    if (after.revisionSource !== provenance.revisionSource) throw Error('Revision source changed during capture');
    const capture = assembleProbePayload({
      reference,
      device: {
        backend: 'webgpu',
        adapter,
        isFallbackAdapter: gpuResult.adapterInfo.isFallbackAdapter,
        samples: gpuResult.sampleCount,
        verifiedLanePixels: gpuResult.verifiedLanePixels,
        adapterInfo: gpuResult.adapterInfo,
        driver,
        browser: browserVersion,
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

    // Retain every numeric failure for inspection. Reject malformed or incomplete captures.
    const payload = options.geometry ? geometryCapture(capture, options.geometry) : capture;
    const report = options.geometry ? payload.report : evaluateProbe(payload);
    mkdirSync(dirname(options.out), { recursive: true });
    writeFileSync(options.out, `${JSON.stringify(payload, null, 2)}\n`, { flag: 'wx' });
    return { outPath: options.out, wgslPath: compiled.wgslPath, payload, report };
  } finally {
    try { if (browser) await browser.close(); } finally { await server.close(); }
  }
}

if (import.meta.main) {
  try {
    const options = parseArgs(process.argv.slice(2));
    if (options.help) {
      console.log(USAGE);
      process.exit(0);
    }
    const { outPath, wgslPath, payload, report } = await captureWebGpuProbe(options);
    if (options.evaluate) {
      console.log(JSON.stringify({ outPath, wgslPath, report }, null, 2));
      if (!report.numericPassed) process.exitCode = 1;
    } else {
      console.log(JSON.stringify({
        outPath,
        wgslPath,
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
