// SPDX-License-Identifier: MIT
// Pure, zero-dependency logic for dlss-pc.mjs: preflight checks, NVIDIA SDK
// discovery, signed runtime lock staging, built-in PNG codec, D3D12 timing
// extraction, image/temporal comparison, combined 4x-crop sheet, PASS/FAIL
// evaluation and <=60-line report.txt formatting.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, lstatSync, mkdirSync, readdirSync, readFileSync, statfsSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, parse, resolve } from 'node:path';
import { crc32, deflateSync, inflateSync } from 'node:zlib';

export const ALL_MODES = ['native', 'quality', 'balanced', 'performance', 'ultraPerformance'];
export const NVIDIA_DLLS = ['sl.interposer.dll', 'sl.common.dll', 'sl.dlss.dll', 'nvngx_dlss.dll'];
export const NVIDIA_LICENCES = ['Streamline-LICENSE.txt', 'DLSS-LICENSE.txt'];
export const NVIDIA_SIGNER = 'NVIDIA Corporation';
export const REQUIRED_CONTROLS = ['wrong-jitter-sign', 'wrong-motion-scale', 'wrong-depth-direction'];
export const DEFAULT_TIMEOUT_SECONDS = 840; // Strictly under 15 minutes (900s) after the build.
export const MEMORY_LIMIT_BYTES = 1024 * 1024 * 1024;
export const MIN_FREE_DISK_BYTES = 4 * 1024 * 1024 * 1024;
export const MIN_DRIVER_VERSION = [535, 0];
export const MIN_STREAMLINE_VERSION = [2, 14, 0, 0];
export const MIN_DLSS_VERSION = [3, 1, 0, 0];
export const MAX_REPORT_LINES = 60;

// Exact Streamline 2.14.16 MIT interface pins mirrored from raysynapse/device/d3d12/upscale/streamline.cmake.
export const STREAMLINE_HEADER_PINS = [
  ['include/sl_appidentity.h', '1337385ac9867d66fa6beb34c750e79aaf25a74a156a47e83f24937299dade87'],
  ['include/sl_consts.h', '17de74afda2cb96204ff380464bed926f660d92015fe0304dff4e329509c88b9'],
  ['include/sl_core_api.h', '328dc3a2c1dee579c200ca97e2d5b1ec38c893be4ba2745ef5ad506af7172e81'],
  ['include/sl_core_types.h', 'f420cb052ce14489fc9fa0d933c3ed81a010deb01fa13b1aa8d45da1c5ba3234'],
  ['include/sl_device_wrappers.h', 'af7741305b1a468c3a83efaa2005ecd53d2ffd7aadb8ec6868c9dcb4a8a8e3a1'],
  ['include/sl_dlss.h', 'd2c8c61fa71794c8ba424cebce5b3079ebfab8e47ed98b4b00cf8b257ecfd6b5'],
  ['include/sl_dlss_d.h', '6e51cf9815301c597d0657970a668147e34a20db5a76d0af254ec11248f5c4fe'],
  ['include/sl_result.h', '2a0f6c12863bdc00b38910a5ec85d1f083c5671ee817a920afe626ac2a9100f7'],
  ['include/sl_struct.h', '28deda67ea1a74371dd4f33ff4842b7db03b2db007001da6db06f6982297928d'],
  ['include/sl_version.h', '2a43f565b45a07d4a4259dc61038ec93a7fb8ce7cb3509ea1fbeeb217f9a1ce8'],
  ['include/sl.h', 'e1e81a7428d15b30db37587e9469bd68a56d630d820a4accec0aee3b17e157dd'],
  ['license.txt', '7b6f23e7d6f3ad6292f9308d2b42cdc3d82ae4e9b2abb55f230279d83bedd43d'],
];

const EXCLUDED_DIRS = /^(?:development|dev|debug|x86|win32|arm64|aarch64|linux|macos|darwin|\.git|node_modules)$/i;
const UUID_RE = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const PNG_SIGNATURE = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
const SCENE_PASS_NAMES = new Set([
  'Shadow page', 'Reflective shadow map', 'Depth', 'Depth pyramid', 'Pick clusters', 'Pick clusters again',
  'Look for hidden objects', 'Contact shadows', 'Trees for shadow rays', 'Shadow rays', 'Light points',
  'Opaque', 'Scattering surfaces', 'Scattered light', 'Smoke over the scene', 'Transmission', 'Transparent',
  'Ambient occlusion', 'Field', 'Fog', 'Light on smoke', 'Mirrored view', 'Reflection surfaces', 'Trace reflections',
]);

export function sha256File(file) {
  return createHash('sha256').update(readFileSync(file)).digest('hex');
}

export function validFourPartVersion(value) {
  return typeof value === 'string' && /^\d+\.\d+\.\d+\.\d+$/.test(value) &&
    value.split('.').every(part => Number(part) <= 65535 && String(Number(part)) === part);
}

export function compareVersionTuples(actual, minimum) {
  const len = Math.max(actual.length, minimum.length);
  for (let i = 0; i < len; ++i) {
    const a = actual[i] ?? 0, b = minimum[i] ?? 0;
    if (a !== b) return a - b;
  }
  return 0;
}

export function parseVersionTuple(text) {
  if (typeof text !== 'string') return null;
  const match = text.trim().match(/^(\d+(?:\.\d+)*)/);
  if (!match) return null;
  const parts = match[1].split('.').map(Number);
  return parts.every(n => Number.isInteger(n) && n >= 0) ? parts : null;
}

// Convert Windows WDDM driver version (e.g. "32.0.15.6094") to NVIDIA marketing
// version ("560.94"), or parse direct "560.94" strings from nvidia-smi.
export function parseNvidiaDriverVersion(raw) {
  if (typeof raw !== 'string' || !raw.trim()) return null;
  const direct = raw.trim().match(/^(\d{3})\.(\d{1,3})$/);
  if (direct) return { text: `${direct[1]}.${direct[2].padStart(2, '0')}`, tuple: [Number(direct[1]), Number(direct[2])] };
  const wddm = raw.trim().match(/^\d+\.\d+\.(\d+)\.(\d{4})$/);
  if (wddm) {
    const major = Number(`${wddm[1].slice(-1)}${wddm[2].slice(0, 2)}`);
    const minor = Number(wddm[2].slice(2, 4));
    return { text: `${major}.${String(minor).padStart(2, '0')}`, tuple: [major, minor] };
  }
  return null;
}

// Zero-dependency lossless PNG encoder & decoder (8-bit RGB/RGBA, all 5 filters).
function pngChunk(type, payload) {
  const head = Buffer.alloc(8);
  head.writeUInt32BE(payload.length, 0);
  head.write(type, 4, 4, 'ascii');
  const body = Buffer.concat([head.subarray(4), payload]);
  const crcBuf = Buffer.alloc(4);
  crcBuf.writeUInt32BE(crc32(body) >>> 0, 0);
  return Buffer.concat([head, payload, crcBuf]);
}

export function encodePng({ width, height, data }) {
  assert.ok(Number.isInteger(width) && width > 0 && Number.isInteger(height) && height > 0, 'invalid PNG size');
  const stride = width * 4;
  assert.equal(data.length, stride * height, 'PNG RGBA byte length mismatch');
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0);
  ihdr.writeUInt32BE(height, 4);
  ihdr[8] = 8; // bit depth
  ihdr[9] = 6; // RGBA
  const raw = Buffer.alloc((stride + 1) * height);
  for (let y = 0; y < height; ++y) {
    raw[y * (stride + 1)] = 0; // filter None
    Buffer.prototype.copy.call(data, raw, y * (stride + 1) + 1, y * stride, (y + 1) * stride);
  }
  const compressed = deflateSync(raw, { level: 6 });
  return Buffer.concat([PNG_SIGNATURE, pngChunk('IHDR', ihdr), pngChunk('IDAT', compressed), pngChunk('IEND', Buffer.alloc(0))]);
}

function paethPredictor(a, b, c) {
  const p = a + b - c;
  const pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
  return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

export function decodePng(buffer) {
  const buf = Buffer.isBuffer(buffer) ? buffer : Buffer.from(buffer);
  if (buf.length < 33 || !buf.subarray(0, 8).equals(PNG_SIGNATURE))
    throw Error('Invalid PNG signature');
  let width = 0, height = 0, bitDepth = 0, colorType = 0, interlace = 0;
  const idatParts = [];
  for (let offset = 8; offset + 12 <= buf.length;) {
    const length = buf.readUInt32BE(offset);
    const type = buf.toString('ascii', offset + 4, offset + 8);
    const start = offset + 8, end = start + length;
    if (end + 4 > buf.length) throw Error(`Truncated PNG chunk ${type}`);
    const payload = buf.subarray(start, end);
    if (type === 'IHDR') {
      width = payload.readUInt32BE(0);
      height = payload.readUInt32BE(4);
      bitDepth = payload[8];
      colorType = payload[9];
      interlace = payload[12];
    } else if (type === 'IDAT') {
      idatParts.push(payload);
    } else if (type === 'IEND') {
      break;
    }
    offset = end + 4;
  }
  if (!width || !height || bitDepth !== 8 || (colorType !== 6 && colorType !== 2) || interlace !== 0)
    throw Error(`Unsupported PNG format (${width}x${height} depth=${bitDepth} color=${colorType} interlace=${interlace})`);
  const bpp = colorType === 6 ? 4 : 3;
  const rowBytes = width * bpp;
  const inflated = inflateSync(Buffer.concat(idatParts));
  if (inflated.length < (rowBytes + 1) * height) throw Error('Truncated PNG image data');
  const unpacked = Buffer.alloc(rowBytes * height);
  for (let y = 0; y < height; ++y) {
    const filter = inflated[y * (rowBytes + 1)];
    const srcOff = y * (rowBytes + 1) + 1;
    const dstOff = y * rowBytes;
    const prevOff = (y - 1) * rowBytes;
    for (let x = 0; x < rowBytes; ++x) {
      const rawByte = inflated[srcOff + x];
      const left = x >= bpp ? unpacked[dstOff + x - bpp] : 0;
      const up = y > 0 ? unpacked[prevOff + x] : 0;
      const upLeft = (y > 0 && x >= bpp) ? unpacked[prevOff + x - bpp] : 0;
      let val;
      if (filter === 0) val = rawByte;
      else if (filter === 1) val = (rawByte + left) & 0xff;
      else if (filter === 2) val = (rawByte + up) & 0xff;
      else if (filter === 3) val = (rawByte + ((left + up) >> 1)) & 0xff;
      else if (filter === 4) val = (rawByte + paethPredictor(left, up, upLeft)) & 0xff;
      else throw Error(`Unsupported PNG filter ${filter}`);
      unpacked[dstOff + x] = val;
    }
  }
  if (colorType === 6) return { width, height, data: unpacked };
  const rgba = Buffer.alloc(width * height * 4);
  for (let i = 0, j = 0; i < unpacked.length; i += 3, j += 4) {
    rgba[j] = unpacked[i];
    rgba[j + 1] = unpacked[i + 1];
    rgba[j + 2] = unpacked[i + 2];
    rgba[j + 3] = 255;
  }
  return { width, height, data: rgba };
}

export function parseDlssPcArgs(argv) {
  const options = {
    sdk: null,
    out: null,
    build: 'out/dlss-pc-build',
    width: 1920,
    height: 1080,
    frames: 40,
    otherFrames: 16,
    modes: [...ALL_MODES],
    scenes: 'proof',
    noBuild: false,
    launcher: null,
    fetchSlang: false,
    projectId: null,
    appId: 0,
    engineVersion: '1.0',
    timeoutSeconds: DEFAULT_TIMEOUT_SECONDS,
    help: false,
  };
  for (let i = 0; i < argv.length; ++i) {
    const arg = argv[i];
    if (arg === '--help' || arg === '-h') { options.help = true; continue; }
    if (arg === '--no-build') { options.noBuild = true; continue; }
    if (arg === '--no-effects') { options.scenes = 'starter'; continue; }
    if (arg === '--fetch-slang') { options.fetchSlang = true; continue; }
    const next = () => {
      if (i + 1 >= argv.length || argv[i + 1].startsWith('--')) throw Error(`Missing value for ${arg}`);
      return argv[++i];
    };
    if (arg === '--sdk') options.sdk = next();
    else if (arg === '--out') options.out = next();
    else if (arg === '--build') options.build = next();
    else if (arg === '--launcher') options.launcher = next();
    else if (arg === '--scenes') options.scenes = next();
    else if (arg === '--project-id') options.projectId = next();
    else if (arg === '--engine-version') options.engineVersion = next();
    else if (arg === '--app-id') {
      const value = Number(next());
      if (!Number.isInteger(value) || value < 1 || value > 0xffffffff) throw Error('--app-id must be a positive 32-bit integer');
      options.appId = value;
    } else if (arg === '--size') {
      const match = next().match(/^(\d+)x(\d+)$/i);
      if (!match) throw Error('--size must be WxH (for example 1920x1080)');
      options.width = Number(match[1]);
      options.height = Number(match[2]);
      if (options.width < 192 || options.width > 3840 || options.height < 192 || options.height > 2160)
        throw Error('--size must be between 192x192 and 3840x2160');
    } else if (arg === '--frames') {
      const value = Number(next());
      if (!Number.isInteger(value) || value < 8 || value > 1000) throw Error('--frames must be an integer in 8..1000');
      options.frames = value;
    } else if (arg === '--other-frames') {
      const value = Number(next());
      if (!Number.isInteger(value) || value < 8 || value > 1000) throw Error('--other-frames must be an integer in 8..1000');
      options.otherFrames = value;
    } else if (arg === '--modes') {
      const parsed = next().split(',').filter(Boolean);
      if (!parsed.length || new Set(parsed).size !== parsed.length || parsed.some(m => !ALL_MODES.includes(m)))
        throw Error(`--modes must be unique values from: ${ALL_MODES.join(',')}`);
      options.modes = parsed;
    } else if (arg === '--timeout') {
      const value = Number(next());
      if (!Number.isInteger(value) || value < 30 || value > 900) throw Error('--timeout must be an integer in 30..900 seconds (post-build budget is under 15 minutes)');
      options.timeoutSeconds = value;
    } else {
      throw Error(`Unknown option: ${arg}`);
    }
  }
  if (options.projectId && (!UUID_RE.test(options.projectId) || /^0+(?:-0+)*$/.test(options.projectId)))
    throw Error('--project-id must be a nonzero UUID');
  if (!options.help && !options.sdk)
    throw Error('--sdk <folder> is required (point to a local folder containing NVIDIA Streamline/DLSS files)');
  return options;
}

function checkLocalNoLinks(target, expectDir) {
  let at = resolve(target);
  for (;;) {
    const info = lstatSync(at, { throwIfNoEntry: false });
    if (!info || info.isSymbolicLink() || (at === resolve(target) ? !(expectDir ? info.isDirectory() : info.isFile()) : !info.isDirectory()))
      throw Error(`${target}: expected an existing local ${expectDir ? 'folder' : 'file'} without symbolic links`);
    const parent = dirname(at);
    if (parent === at) break;
    at = parent;
  }
}

function walkSdk(rootDir, maxDepth = 5) {
  const files = [];
  const dirs = [rootDir];
  function visit(dir, depth) {
    if (depth > maxDepth) return;
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
      const full = join(dir, entry.name);
      const info = lstatSync(full, { throwIfNoEntry: false });
      if (!info || info.isSymbolicLink()) continue;
      if (info.isDirectory()) {
        if (EXCLUDED_DIRS.test(entry.name)) continue;
        dirs.push(full);
        visit(full, depth + 1);
      } else if (info.isFile()) {
        files.push(full);
      }
    }
  }
  visit(rootDir, 0);
  return { files, dirs };
}

function rankDllPath(fullPath, sdkRoot) {
  const rel = fullPath.slice(sdkRoot.length).replaceAll('\\', '/').toLowerCase();
  if (rel.includes('/bin/x64/')) return 0;
  if (rel.includes('/nvidia/')) return 1;
  if (rel.includes('/rel/')) return 2;
  if (rel.includes('/x64/')) return 3;
  return 4 + rel.split('/').length;
}

export function discoverNvidiaSdk(sdkPath, platform = process.platform) {
  if (/^(?:\\\\|\/\/)/.test(sdkPath))
    throw Error(`${sdkPath}: SDK folder must be on a local fixed drive, not a network share`);
  const sdkRoot = resolve(sdkPath);
  if (platform === 'win32' && !/^[a-z]:\\$/i.test(parse(sdkRoot).root))
    throw Error(`${sdkPath}: SDK folder must be on a local fixed drive`);
  checkLocalNoLinks(sdkRoot, true);

  const { files, dirs } = walkSdk(sdkRoot, 5);
  const dlls = {};
  const missingDlls = [];
  for (const name of NVIDIA_DLLS) {
    const matches = files.filter(file => basename(file).toLowerCase() === name.toLowerCase())
      .sort((a, b) => rankDllPath(a, sdkRoot) - rankDllPath(b, sdkRoot));
    if (!matches.length) {
      missingDlls.push(name);
    } else {
      checkLocalNoLinks(matches[0], false);
      dlls[name] = matches[0];
    }
  }
  if (missingDlls.length) {
    throw Error(`Missing required signed release DLL(s) in ${sdkRoot} (development/debug folders are excluded): ${missingDlls.join(', ')}`);
  }

  // The SDK also contains notices for unrelated dependencies under external/.
  // Support the SDK layout and the two named notices of a staged runtime.
  const notice = (dir, name) => files.find(file => dirname(file) === dir &&
    basename(file).toLowerCase() === name.toLowerCase() && lstatSync(file).size > 0);
  const slDir = dirname(dlls['sl.interposer.dll']);
  const dlssDir = dirname(dlls['nvngx_dlss.dll']);
  const streamlineLicence = notice(slDir, 'Streamline-LICENSE.txt') ??
    notice(sdkRoot, 'Streamline-LICENSE.txt') ?? notice(sdkRoot, 'license.txt');
  const dlssLicence = notice(dlssDir, 'nvngx_dlss.license.txt') ??
    notice(dlssDir, 'DLSS-LICENSE.txt') ?? notice(sdkRoot, 'DLSS-LICENSE.txt');
  if (!streamlineLicence || !dlssLicence) {
    throw Error(`Missing notice in ${sdkRoot}: supply Streamline-LICENSE.txt and DLSS-LICENSE.txt`);
  }

  let interfaceDir = null;
  for (const dir of dirs) {
    let allMatch = true;
    for (const [rel, expected] of STREAMLINE_HEADER_PINS) {
      const file = join(dir, rel);
      if (!existsSync(file) || !lstatSync(file).isFile() || sha256File(file) !== expected) {
        allMatch = false;
        break;
      }
    }
    if (allMatch) {
      interfaceDir = dir;
      break;
    }
  }

  return {
    sdkRoot,
    dlls,
    licences: {
      'Streamline-LICENSE.txt': streamlineLicence,
      'DLSS-LICENSE.txt': dlssLicence,
    },
    sharedNotice: streamlineLicence === dlssLicence,
    interfaceDir,
  };
}

export function runPreflight({
  platform = process.platform,
  arch = process.arch,
  root,
  sdk,
  outDir,
  noBuild = false,
  fetchSlangAllowed = false,
  env = process.env,
  findVisualStudio,
  which,
  bundledTools,
  findSlang,
  discoverSdk = discoverNvidiaSdk,
  inspectSignature,
  queryGpuDriver,
  queryFreeSpace = (targetPath) => {
    let probe = resolve(targetPath);
    while (!existsSync(probe) && dirname(probe) !== probe) probe = dirname(probe);
    const fsStats = statfsSync(probe);
    return Number(fsStats.bavail) * Number(fsStats.bsize);
  },
}) {
  const missing = [];
  const info = {
    compiler: null,
    cmake: null,
    ninja: null,
    slang: null,
    gpuName: null,
    driverVersion: null,
    streamlineVersion: null,
    dlssVersion: null,
    freeGiB: null,
    discovered: null,
  };

  if (platform !== 'win32' || arch !== 'x64') {
    missing.push(`Windows x64 required (found ${platform}/${arch})`);
  }

  if (!noBuild) {
    const studio = findVisualStudio ? findVisualStudio(env) : null;
    const bundled = studio && bundledTools ? bundledTools(studio) : { cmake: null, ninja: null };
    const cl = which ? which('cl', env) : null;
    const cmake = (which && which('cmake', env)) || (bundled.cmake && existsSync(bundled.cmake) ? bundled.cmake : null);
    const ninja = (which && which('ninja', env)) || (bundled.ninja && existsSync(bundled.ninja) ? bundled.ninja : null);
    if (!studio && !cl) {
      missing.push('Missing MSVC C++ x64 compiler: install Visual Studio 2022 Desktop development with C++');
    } else {
      info.compiler = studio || cl;
    }
    if (!cmake) missing.push('Missing CMake 3.28+: install CMake or the Visual Studio CMake component');
    else info.cmake = cmake;
    if (!ninja) missing.push('Missing Ninja: install Ninja or the Visual Studio CMake/Ninja component');
    else info.ninja = ninja;

    const requiredPkgs = ['@gltf-transform/core', 'meshoptimizer', 'mikktspace', 'pngjs'];
    const absentPkgs = requiredPkgs.filter(pkg => !existsSync(join(root, 'node_modules', pkg, 'package.json')));
    if (absentPkgs.length) {
      missing.push(`Missing Node packages for starter asset import (${absentPkgs.join(', ')}): run "pnpm install" in the checkout`);
    }

    let slang = null;
    try { slang = findSlang ? findSlang(env) : null; }
    catch (error) { missing.push(`Invalid Slang setting: ${error.message}`); }
    if (slang) info.slang = slang;
    else if (!fetchSlangAllowed) {
      missing.push('Missing Slang 2026.24 compiler: install slangc 2026.24 on PATH, set SLANGC, or pass --fetch-slang');
    }
  }

  if (!sdk) {
    missing.push('Missing NVIDIA SDK folder: pass --sdk <folder> containing signed release DLLs and licences');
  } else {
    try {
      const discovered = discoverSdk(sdk, platform);
      info.discovered = discovered;
      if (platform === 'win32' && inspectSignature) {
        for (const name of NVIDIA_DLLS) {
          let sig;
          try { sig = inspectSignature(discovered.dlls[name]); }
          catch (error) {
            missing.push(`SDK signature check failed for ${name}: ${error.message}`);
            continue;
          }
          if (sig?.trusted !== true || sig.signer !== NVIDIA_SIGNER) {
            missing.push(`SDK ${name}: expected trusted Authenticode signature from ${NVIDIA_SIGNER}`);
            continue;
          }
          if (!validFourPartVersion(sig.version)) {
            missing.push(`SDK ${name}: invalid four-part file version (${sig.version ?? 'none'})`);
            continue;
          }
          const tuple = parseVersionTuple(sig.version);
          if (name === 'sl.interposer.dll') {
            info.streamlineVersion = sig.version;
            if (compareVersionTuples(tuple, MIN_STREAMLINE_VERSION) < 0)
              missing.push(`SDK Streamline version ${sig.version} is below minimum ${MIN_STREAMLINE_VERSION.join('.')}`);
          }
          if (name === 'nvngx_dlss.dll') {
            info.dlssVersion = sig.version;
            if (compareVersionTuples(tuple, MIN_DLSS_VERSION) < 0)
              missing.push(`SDK DLSS version ${sig.version} is below minimum ${MIN_DLSS_VERSION.join('.')}`);
          }
        }
      }
    } catch (error) {
      missing.push(`SDK folder invalid: ${error.message}`);
    }
  }

  if (queryGpuDriver) {
    const gpu = queryGpuDriver();
    if (!gpu || !gpu.gpuName) {
      missing.push('Missing NVIDIA RTX GPU: no NVIDIA display adapter found');
    } else if (!/nvidia/i.test(gpu.gpuName)) {
      missing.push(`NVIDIA RTX GPU required (found "${gpu.gpuName}")`);
    } else {
      info.gpuName = gpu.gpuName;
      const parsed = parseNvidiaDriverVersion(gpu.driverVersion);
      if (!parsed) {
        missing.push(`Missing NVIDIA driver version for "${gpu.gpuName}"`);
      } else {
        info.driverVersion = parsed.text;
        if (compareVersionTuples(parsed.tuple, MIN_DRIVER_VERSION) < 0) {
          missing.push(`NVIDIA driver ${parsed.text} is below minimum ${MIN_DRIVER_VERSION.join('.')}`);
        }
      }
    }
  }

  try {
    const freeBytes = queryFreeSpace(outDir || root);
    if (Number.isFinite(freeBytes)) {
      info.freeGiB = Number((freeBytes / (1024 * 1024 * 1024)).toFixed(2));
      if (freeBytes < MIN_FREE_DISK_BYTES) {
        missing.push(`Insufficient free disk space: ${info.freeGiB} GiB available, need at least ${(MIN_FREE_DISK_BYTES / (1024 ** 3)).toFixed(0)} GiB`);
      }
    }
  } catch (error) {
    missing.push(`Cannot determine free disk space: ${error.message}`);
  }

  return { ok: missing.length === 0, missing, info };
}

export function prepareTempRuntime(discovered, runtimeDest, { inspect }) {
  const dest = resolve(runtimeDest);
  mkdirSync(dest, { recursive: true });
  const fileEntries = [];
  let dlssVersion = '';
  let streamlineVersion = '';
  for (const name of NVIDIA_DLLS) {
    const src = discovered.dlls[name];
    const dst = join(dest, name);
    copyFileSync(src, dst);
    const firstHash = sha256File(dst);
    let actual;
    try { actual = inspect(dst); }
    catch (error) { throw Error(`${name}: signature check failed (${error.message})`); }
    if (actual?.trusted !== true || actual.signer !== NVIDIA_SIGNER)
      throw Error(`${name}: expected trusted Authenticode signature from ${NVIDIA_SIGNER} (unsigned development DLLs are refused)`);
    if (!validFourPartVersion(actual.version))
      throw Error(`${name}: invalid four-part Windows file version (${actual.version ?? 'none'})`);
    if (sha256File(dst) !== firstHash)
      throw Error(`${name}: file changed during signature verification`);
    fileEntries.push({ name, version: actual.version, sha256: firstHash });
    if (name === 'nvngx_dlss.dll') dlssVersion = actual.version;
    if (name === 'sl.interposer.dll') streamlineVersion = actual.version;
  }
  const licenceEntries = [];
  for (const name of NVIDIA_LICENCES) {
    const src = discovered.licences[name];
    const dst = join(dest, name);
    copyFileSync(src, dst);
    const bytes = readFileSync(dst);
    if (!bytes.length) throw Error(`${name}: licence notice is empty`);
    licenceEntries.push({ name, sha256: createHash('sha256').update(bytes).digest('hex') });
  }
  const manifest = {
    schema: 1,
    provider: 'nvidia',
    signer: NVIDIA_SIGNER,
    files: fileEntries,
    licences: licenceEntries,
  };
  writeFileSync(join(dest, 'upscale-runtime.json'), JSON.stringify(manifest, null, 2) + '\n');
  return { runtimeDir: dest, manifest, dlssVersion, streamlineVersion };
}

// Create synthetic broken runtime folders for the RTX PC missing-file and wrong-file fallback checks.
export function stageFaultyRuntime(kind, destDir) {
  const dest = resolve(destDir);
  mkdirSync(dest, { recursive: true });
  const files = [];
  for (const name of NVIDIA_DLLS) {
    if (kind === 'missing-file' && name === 'nvngx_dlss.dll') {
      files.push({ name, version: '3.7.20.0', sha256: '0'.repeat(64) });
      continue;
    }
    const content = `unsigned-fallback-check-${kind}-${name}\n`;
    writeFileSync(join(dest, name), content);
    files.push({ name, version: '3.7.20.0', sha256: createHash('sha256').update(content).digest('hex') });
  }
  const licences = [];
  for (const name of NVIDIA_LICENCES) {
    const text = `Synthetic fallback check notice (${kind})\n`;
    writeFileSync(join(dest, name), text);
    licences.push({ name, sha256: createHash('sha256').update(text).digest('hex') });
  }
  writeFileSync(join(dest, 'upscale-runtime.json'), JSON.stringify({
    schema: 1,
    provider: 'nvidia',
    signer: NVIDIA_SIGNER,
    files,
    licences,
  }, null, 2) + '\n');
  return dest;
}

export function percentile(values, p) {
  if (!values.length) return null;
  const sorted = [...values].sort((a, b) => a - b);
  const index = (sorted.length - 1) * p;
  const lo = Math.floor(index), hi = Math.ceil(index);
  return lo === hi ? sorted[lo] : sorted[lo] + (sorted[hi] - sorted[lo]) * (index - lo);
}

// Compute union duration of potentially overlapping [start, end] microsecond spans.
function unionDurationUs(intervals) {
  if (!intervals.length) return 0;
  const sorted = [...intervals].sort((a, b) => a[0] - b[0]);
  let total = 0, curStart = sorted[0][0], curEnd = sorted[0][1];
  for (let i = 1; i < sorted.length; ++i) {
    const [s, e] = sorted[i];
    if (s <= curEnd) curEnd = Math.max(curEnd, e);
    else { total += curEnd - curStart; curStart = s; curEnd = e; }
  }
  return total + (curEnd - curStart);
}

// Real D3D12 pass timing extraction. Groups tid=0 GPU passes per frame using
// the guaranteed trailing "Last pass" marker (falling back to tid=100000 Frame
// intervals if absent) and sums real D3D12 scene/upscale passes.
export function extractTimings(traceJson, framesJson, profileJson = null, provider = null) {
  const cpu = (framesJson ?? []).map(row => row.cpuMs).filter(v => Number.isFinite(v) && v >= 0);
  const allEvents = Array.isArray(traceJson?.traceEvents) ? traceJson.traceEvents : [];
  const frameEvents = allEvents
    .filter(e => e.ph === 'X' && e.tid === 100000 && (e.name === 'Frame' || e.name === 'Hitch') && Number.isFinite(e.ts) && Number.isFinite(e.dur))
    .sort((a, b) => a.ts - b.ts);
  // The final capture waits for its GPU fence before the measured frame ends.
  // Profiler::skip omits flush frames from the CPU track but still emits their GPU passes.
  const last = frameEvents.at(-1);
  const endUs = last ? last.ts + last.dur : Infinity;
  const gpuEvents = allEvents
    .filter(e => e.ph === 'X' && e.tid === 0 && Number.isFinite(e.ts) && e.ts < endUs && Number.isFinite(e.dur) && e.dur >= 0)
    .sort((a, b) => a.ts - b.ts);

  // Split GPU events into individual frames.
  const buckets = [];
  const hasLastPass = gpuEvents.some(e => e.name === 'Last pass');
  if (hasLastPass) {
    let current = [];
    for (const e of gpuEvents) {
      current.push(e);
      if (e.name === 'Last pass') {
        buckets.push(current);
        current = [];
      }
    }
    if (current.length) buckets.push(current);
  } else {
    if (frameEvents.length) {
      for (const f of frameEvents) {
        const start = f.ts, end = f.ts + f.dur;
        const inside = gpuEvents.filter(e => e.ts >= start && e.ts < end);
        if (inside.length) buckets.push(inside);
      }
    } else if (gpuEvents.length) {
      buckets.push(gpuEvents);
    }
  }

  const sceneMs = [];
  const upscaleMs = [];
  const frameGpuMs = [];
  let explicitDlssSeen = false;

  for (const bucket of buckets) {
    let sceneUs = 0;
    let upscaleUs = 0;
    let bucketHasExplicitDlss = false;
    const intervals = [];
    for (const e of bucket) {
      intervals.push([e.ts, e.ts + e.dur]);
      if (SCENE_PASS_NAMES.has(e.name)) sceneUs += e.dur;
      if (/^fsr31-|^vendor\b|\bdlss\b|^upscale\b/i.test(e.name ?? '')) upscaleUs += e.dur;
      if (/\bdlss\b|^vendor\s+dlss/i.test(e.name ?? '')) bucketHasExplicitDlss = true;
    }
    if (bucketHasExplicitDlss) explicitDlssSeen = true;

    let dlssGapUs = 0;
    if (provider === 'dlss' && !bucketHasExplicitDlss) {
      const finishIdx = bucket.findIndex(e => e.name === 'Upscale spatial finish');
      if (finishIdx > 0) {
        const prevEnd = Math.max(...bucket.slice(0, finishIdx).map(e => e.ts + e.dur));
        if (bucket[finishIdx].ts > prevEnd) dlssGapUs = bucket[finishIdx].ts - prevEnd;
      }
    }

    const busyUs = unionDurationUs(intervals) + dlssGapUs;
    if (sceneUs > 0) sceneMs.push(sceneUs / 1000);
    if (upscaleUs + dlssGapUs > 0) upscaleMs.push((upscaleUs + dlssGapUs) / 1000);
    if (busyUs > 0) frameGpuMs.push(busyUs / 1000);
  }

  // Fallback to Profiler::json() graphics rows if trace had no tid=0 events.
  let fallbackFrameMs = null;
  let fallbackSceneMs = null;
  let fallbackUpscaleMs = null;
  if (!frameGpuMs.length && profileJson) {
    if (Number.isFinite(profileJson.gpuMs) && profileJson.gpuMs > 0) fallbackFrameMs = profileJson.gpuMs;
    if (Array.isArray(profileJson.graphics)) {
      const sSum = profileJson.graphics.filter(r => SCENE_PASS_NAMES.has(r.name)).reduce((a, r) => a + (r.ms || 0), 0);
      const uSum = profileJson.graphics.filter(r => /^fsr31-|^vendor\b|\bdlss\b|^upscale\b/i.test(r.name ?? '')).reduce((a, r) => a + (r.ms || 0), 0);
      if (sSum > 0) fallbackSceneMs = sSum;
      if (uSum > 0) fallbackUpscaleMs = uSum;
    }
  }

  const round = v => (v === null || v === undefined || !Number.isFinite(v)) ? null : Number(v.toFixed(3));
  return {
    samples: framesJson?.length ?? 0,
    gpuFrames: frameGpuMs.length,
    cpuMedianMs: round(percentile(cpu, 0.5)),
    cpuP95Ms: round(percentile(cpu, 0.95)),
    sceneGpuMedianMs: round(sceneMs.length ? percentile(sceneMs, 0.5) : fallbackSceneMs),
    sceneGpuP95Ms: round(percentile(sceneMs, 0.95)),
    upscaleGpuMedianMs: round(upscaleMs.length ? percentile(upscaleMs, 0.5) : fallbackUpscaleMs),
    frameGpuMedianMs: round(frameGpuMs.length ? percentile(frameGpuMs, 0.5) : fallbackFrameMs),
    frameGpuP95Ms: round(percentile(frameGpuMs, 0.95)),
    dlssPassExplicit: explicitDlssSeen,
  };
}

// The host adds 64 RGBA8 pictures in little-endian uint16 channels.
export function decodeReference64(bytes, width, height) {
  assert.equal(bytes.length, width * height * 8, 'wrong fixed-time reference size');
  const data = new Float32Array(width * height * 4);
  for (let i = 0; i < data.length; ++i) {
    const sum = bytes.readUInt16LE(i * 2);
    if (sum > 64 * 255) throw Error('invalid fixed-time reference sum');
    data[i] = sum / 64;
  }
  return { width, height, data };
}

export function compareRgbaPictures(candidate, reference) {
  assert.equal(candidate.width, reference.width, 'comparison picture widths must match');
  assert.equal(candidate.height, reference.height, 'comparison picture heights must match');
  assert.equal(candidate.data.length, reference.data.length, 'comparison picture sizes must match');
  const pixels = candidate.width * candidate.height;
  let sumSq = 0, sumAbs = 0, maxDiff = 0;
  // Keep fractional errors when comparing with the fixed-time mean.
  const pixelErrors = new Float32Array(pixels);
  for (let p = 0, i = 0; p < pixels; ++p, i += 4) {
    const dr = Math.abs(candidate.data[i] - reference.data[i]);
    const dg = Math.abs(candidate.data[i + 1] - reference.data[i + 1]);
    const db = Math.abs(candidate.data[i + 2] - reference.data[i + 2]);
    const sq = dr * dr + dg * dg + db * db;
    pixelErrors[p] = sq;
    sumSq += sq;
    sumAbs += dr + dg + db;
    const localMax = dr > dg ? (dr > db ? dr : db) : (dg > db ? dg : db);
    if (localMax > maxDiff) maxDiff = localMax;
  }
  pixelErrors.sort();
  const topCount = Math.max(1, Math.ceil(pixels * 0.01));
  let topSq = 0;
  for (let p = pixels - topCount; p < pixels; ++p) topSq += pixelErrors[p];
  const channels = pixels * 3;
  const rms = Math.sqrt(sumSq / channels);
  const worst1PctRms = Math.sqrt(topSq / (topCount * 3));
  const meanAbs = sumAbs / channels;
  const psnrDb = rms > 0 ? 20 * Math.log10(255 / rms) : null;
  return {
    rmsCode: Number(rms.toFixed(3)),
    worst1PctRmsCode: Number(worst1PctRms.toFixed(3)),
    meanAbsCode: Number(meanAbs.toFixed(3)),
    maxCode: maxDiff,
    psnrDb: psnrDb === null ? null : Number(psnrDb.toFixed(2)),
  };
}

export function compareTemporalRgba(candPrev, candCurr, refPrev, refCurr) {
  assert.equal(candPrev.width, candCurr.width);
  assert.equal(candCurr.width, refPrev.width);
  assert.equal(refPrev.width, refCurr.width);
  assert.equal(candPrev.height, candCurr.height);
  assert.equal(candCurr.height, refPrev.height);
  assert.equal(refPrev.height, refCurr.height);
  let sumSq = 0;
  const len = candCurr.data.length;
  for (let i = 0; i < len; i += 4) {
    for (let c = 0; c < 3; ++c) {
      const dc = candCurr.data[i + c] - candPrev.data[i + c];
      const dr = refCurr.data[i + c] - refPrev.data[i + c];
      const diff = dc - dr;
      sumSq += diff * diff;
    }
  }
  const channels = (len / 4) * 3;
  return Number(Math.sqrt(sumSq / channels).toFixed(3));
}

// Same quality bar for both real sequences and negative controls:
// DLSS passes when it is at least as close as built-in FSR to the native reference.
export function compareSequenceQuality(dlssMetric, fsrMetric, label) {
  const failures = [];
  if (!dlssMetric || !fsrMetric) {
    return { ok: false, failures: [`${label}: missing image comparison metric`] };
  }
  if (dlssMetric.rmsCode > fsrMetric.rmsCode) {
    failures.push(`${label}: DLSS rms ${dlssMetric.rmsCode} > FSR ${fsrMetric.rmsCode} vs native`);
  }
  if (Number.isFinite(dlssMetric.worst1PctRmsCode) && Number.isFinite(fsrMetric.worst1PctRmsCode) &&
      dlssMetric.worst1PctRmsCode > fsrMetric.worst1PctRmsCode) {
    failures.push(`${label}: DLSS edge-1% rms ${dlssMetric.worst1PctRmsCode} > FSR ${fsrMetric.worst1PctRmsCode} vs native`);
  }
  if (Number.isFinite(dlssMetric.temporalRmsCode) && Number.isFinite(fsrMetric.temporalRmsCode) &&
      dlssMetric.temporalRmsCode > fsrMetric.temporalRmsCode) {
    failures.push(`${label}: DLSS temporal rms ${dlssMetric.temporalRmsCode} > FSR ${fsrMetric.temporalRmsCode} vs native`);
  }
  return { ok: failures.length === 0, failures };
}

export function makeSideBySide(images) {
  assert.ok(Array.isArray(images) && images.length >= 2, 'side-by-side needs at least two images');
  const { width, height } = images[0];
  const stride = width * 4;
  const out = Buffer.alloc(width * images.length * height * 4);
  for (const [col, image] of images.entries()) {
    assert.equal(image.width, width, 'side-by-side width mismatch');
    assert.equal(image.height, height, 'side-by-side height mismatch');
    assert.equal(image.data.length, stride * height, 'side-by-side byte length mismatch');
    for (let y = 0; y < height; ++y)
      out.set(image.data.subarray(y * stride, (y + 1) * stride), y * stride * images.length + col * stride);
  }
  return { width: width * images.length, height, data: out };
}

function resizeBilinear(image, dstW, dstH) {
  const out = Buffer.alloc(dstW * dstH * 4);
  const sx = image.width / dstW, sy = image.height / dstH;
  for (let y = 0; y < dstH; ++y) {
    const fy = (y + 0.5) * sy - 0.5;
    const y0 = Math.max(0, Math.min(image.height - 1, Math.floor(fy)));
    const y1 = Math.min(image.height - 1, y0 + 1);
    const wy = Math.max(0, Math.min(1, fy - y0));
    for (let x = 0; x < dstW; ++x) {
      const fx = (x + 0.5) * sx - 0.5;
      const x0 = Math.max(0, Math.min(image.width - 1, Math.floor(fx)));
      const x1 = Math.min(image.width - 1, x0 + 1);
      const wx = Math.max(0, Math.min(1, fx - x0));
      const i00 = (y0 * image.width + x0) * 4, i10 = (y0 * image.width + x1) * 4;
      const i01 = (y1 * image.width + x0) * 4, i11 = (y1 * image.width + x1) * 4;
      const dst = (y * dstW + x) * 4;
      for (let c = 0; c < 3; ++c) {
        const top = image.data[i00 + c] * (1 - wx) + image.data[i10 + c] * wx;
        const bot = image.data[i01 + c] * (1 - wx) + image.data[i11 + c] * wx;
        out[dst + c] = Math.round(top * (1 - wy) + bot * wy);
      }
      out[dst + 3] = 255;
    }
  }
  return { width: dstW, height: dstH, data: out };
}

function findHighDetailCrop(image, cropW, cropH) {
  const cw = Math.min(cropW, image.width);
  const ch = Math.min(cropH, image.height);
  const minX = Math.floor(image.width * 0.15);
  const maxX = Math.max(minX, Math.floor(image.width * 0.85) - cw);
  const minY = Math.floor(image.height * 0.15);
  const maxY = Math.max(minY, Math.floor(image.height * 0.85) - ch);
  const stepX = Math.max(4, Math.floor(cw / 4));
  const stepY = Math.max(4, Math.floor(ch / 4));
  let bestX = Math.floor((image.width - cw) / 2);
  let bestY = Math.floor((image.height - ch) / 2);
  let bestScore = -1;
  for (let y = minY; y <= maxY; y += stepY) {
    for (let x = minX; x <= maxX; x += stepX) {
      let score = 0;
      for (let py = y; py + 2 < y + ch; py += 2) {
        for (let px = x; px + 2 < x + cw; px += 2) {
          const i = (py * image.width + px) * 4;
          const r = i + 4;
          const d = i + image.width * 4;
          score += Math.abs(image.data[i] - image.data[r]) + Math.abs(image.data[i + 1] - image.data[r + 1]) +
                   Math.abs(image.data[i] - image.data[d]) + Math.abs(image.data[i + 1] - image.data[d + 1]);
        }
      }
      if (score > bestScore) { bestScore = score; bestX = x; bestY = y; }
    }
  }
  return { x: bestX, y: bestY, width: cw, height: ch };
}

function makeNearestCrop(image, rect, zoom = 4) {
  const dstW = rect.width * zoom, dstH = rect.height * zoom;
  const out = Buffer.alloc(dstW * dstH * 4);
  for (let y = 0; y < dstH; ++y) {
    const sy = Math.min(image.height - 1, rect.y + Math.floor(y / zoom));
    for (let x = 0; x < dstW; ++x) {
      const sx = Math.min(image.width - 1, rect.x + Math.floor(x / zoom));
      const src = (sy * image.width + sx) * 4;
      const dst = (y * dstW + x) * 4;
      out[dst] = image.data[src];
      out[dst + 1] = image.data[src + 1];
      out[dst + 2] = image.data[src + 2];
      out[dst + 3] = 255;
    }
  }
  return { width: dstW, height: dstH, data: out };
}

// One combined sheet: each row shows [Native | FSR | DLSS | Native 4x crop | FSR 4x crop | DLSS 4x crop].
export function makeComparisonSheet(rows, { panelWidth = 320, panelHeight = 180, zoom = 4, gap = 2 } = {}) {
  assert.ok(Array.isArray(rows) && rows.length > 0, 'comparison sheet requires at least one row');
  const cols = 6;
  const totalW = cols * panelWidth + (cols - 1) * gap;
  const totalH = rows.length * panelHeight + (rows.length - 1) * gap;
  const out = Buffer.alloc(totalW * totalH * 4);
  // Dark neutral grey background for dividers.
  for (let i = 0; i < out.length; i += 4) { out[i] = 24; out[i + 1] = 24; out[i + 2] = 28; out[i + 3] = 255; }

  const cropW = Math.max(1, Math.floor(panelWidth / zoom));
  const cropH = Math.max(1, Math.floor(panelHeight / zoom));
  for (const [r, row] of rows.entries()) {
    const rect = row.crop ?? findHighDetailCrop(row.native, cropW, cropH);
    const panels = [
      resizeBilinear(row.native, panelWidth, panelHeight),
      resizeBilinear(row.fsr, panelWidth, panelHeight),
      resizeBilinear(row.dlss, panelWidth, panelHeight),
      makeNearestCrop(row.native, rect, zoom),
      makeNearestCrop(row.fsr, rect, zoom),
      makeNearestCrop(row.dlss, rect, zoom),
    ];
    const baseY = r * (panelHeight + gap);
    for (const [c, panel] of panels.entries()) {
      const baseX = c * (panelWidth + gap);
      const copyW = Math.min(panelWidth, panel.width);
      const copyH = Math.min(panelHeight, panel.height);
      for (let y = 0; y < copyH; ++y) {
        const srcOff = y * panel.width * 4;
        const dstOff = ((baseY + y) * totalW + baseX) * 4;
        panel.data.copy(out, dstOff, srcOff, srcOff + copyW * 4);
      }
    }
  }
  return { width: totalW, height: totalH, data: out };
}

export const PROOF_SCENES = [
  { id: 'starter-moving', scene: 'starter', motion: 'moving', modes: ALL_MODES, frames: 40, hdrOff: true, checkAutomatic: true, checkOneSample: true },
  { id: 'starter-still', scene: 'starter', motion: 'still', modes: ['quality'], frames: 24, hdrOff: true },
  { id: 'starter-cut', scene: 'starter', motion: 'cut', cutFrame: 16, modes: ['quality'], frames: 32, hdrOff: true, expectCut: true },
  { id: 'starter-resize', scene: 'starter', motion: 'moving', modes: ['quality'], frames: 32, resizeMid: '1280x720', hdrOff: true, expectResize: true },
  { id: 'starter-reversed-depth', scene: 'starter', motion: 'moving', modes: ['quality'], frames: 24, reversedDepth: true, hdrOff: true },
  { id: 'hud-feed', scene: 'hud-feed', motion: 'moving', modes: ['quality'], frames: 24, hdrOff: true, expectTarget: true },
  { id: 'blended-glass', scene: 'blended-glass', motion: 'moving', modes: ['quality'], frames: 24, hdrOff: true },
  { id: 'particles', scene: 'particles', motion: 'moving', modes: ['quality'], frames: 24, hdrOff: true },
];

export function resolveScenePlan(scenesSpec, catalogEffects) {
  if (scenesSpec === 'proof') return PROOF_SCENES.map(s => s.id);
  if (scenesSpec === 'all') return ['starter', ...catalogEffects];
  const requested = scenesSpec.split(',').filter(Boolean);
  if (!requested.length || new Set(requested).size !== requested.length)
    throw Error('--scenes must list unique scene names (or "proof" or "all")');
  const proofIds = new Set(PROOF_SCENES.map(s => s.id));
  for (const name of requested) {
    if (name !== 'starter' && !proofIds.has(name) && !catalogEffects.includes(name))
      throw Error(`Unknown scene "${name}"; use proof, all, starter, or an effect from effects.hpp`);
  }
  return requested;
}

export function evaluateDlssPcResults({
  adapter,
  driverVersion = null,
  streamlineVersion = null,
  dlssVersion,
  width,
  height,
  modes,
  scenes,
  pictureMetrics = {},
  controls = [],
  fallbacks = [],
  memorySoak = null,
  resolutionTimings = {},
  shutdownFailures = [],
  outDir,
}) {
  const reasons = shutdownFailures.map(name => `${name}: RUN FAIL: dlss-pc pipeline shutdown timed out`);
  const completePair = (dlss, fsr) => [dlss, fsr].every(m =>
    Number.isFinite(m?.rmsCode) && Number.isFinite(m?.worst1PctRmsCode) && Number.isFinite(m?.temporalRmsCode));
  const times = {};
  const memory = {};
  const sequenceChecks = [];
  const controlResults = [];
  let totalDebugMessages = 0;
  let peakBytes = 0;
  let peakUsed = 0;
  let hasUsed = false;

  if (!adapter || /microsoft basic render driver|warp/i.test(adapter))
    reasons.push(`expected NVIDIA RTX hardware adapter, got "${adapter || 'none'}"`);

  const checkMemoryRow = (row, label, expectDlssHistory, allowLargeDxgi = false) => {
    const m = row.memory;
    if (!m || m.tracked !== true) {
      reasons.push(`${label}: memory tracking unavailable`);
      return;
    }
    if (!Number.isSafeInteger(m.bytes) || m.bytes < 0 || (!allowLargeDxgi && m.bytes > MEMORY_LIMIT_BYTES))
      reasons.push(`${label}: memory.bytes exceeds 1 GiB or is invalid`);
    if (!Number.isSafeInteger(m.peak) || m.peak < 0 || (!allowLargeDxgi && m.peak > MEMORY_LIMIT_BYTES))
      reasons.push(`${label}: memory.peak exceeds 1 GiB or is invalid`);
    if (m.used !== null && m.used !== undefined) {
      hasUsed = true;
      if (!Number.isSafeInteger(m.used) || m.used < 0 || (!allowLargeDxgi && m.used > MEMORY_LIMIT_BYTES))
        reasons.push(`${label}: DXGI memory.used exceeds 1 GiB or is invalid`);
      else if (m.used > peakUsed) peakUsed = m.used;
    }
    if (m.peak > peakBytes) peakBytes = m.peak;
    if (expectDlssHistory && !m.uses?.some(u => u.name === 'DLSS vendor history'))
      reasons.push(`${label}: Pipeline::memory() omitted "DLSS vendor history"`);
  };

  const requireTimings = (entry, label, expectUpscale) => {
    const t = entry.timings;
    if (!t || !Number.isFinite(t.frameGpuMedianMs) || t.frameGpuMedianMs <= 0)
      reasons.push(`${label}: missing GPU frame timing`);
    if (!t || !Number.isFinite(t.sceneGpuMedianMs) || t.sceneGpuMedianMs <= 0)
      reasons.push(`${label}: missing GPU scene timing`);
    if (expectUpscale && (!t || !Number.isFinite(t.upscaleGpuMedianMs) || t.upscaleGpuMedianMs <= 0))
      reasons.push(`${label}: missing GPU upscale timing`);
  };

  // The summary describes only the last picture. A provider can fall back for
  // one draw and recover before that picture, including on an offscreen view.
  const checkFrames = (entry, active, { target = false, resize = false, reason = 'none' } = {}) => {
    if (!entry?.frames?.length) {
      reasons.push(`${entry?.label ?? active}: missing measured frames`);
      return false;
    }
    const matches = state => state?.active === active && state.reason === reason &&
      !state.preparing && !state.heldLastPicture;
    for (const [i, row] of entry.frames.entries()) {
      // During a resize the window may retain its previous picture between draws.
      if (resize && row.views === 0 && row.state?.heldLastPicture &&
          !entry.pictures?.includes(`${entry.label}-${String(row.frame).padStart(2, '0')}.png`)) continue;
      const label = `${entry.label} frame ${i + 1}`;
      if (row.frame !== i + 1 || row.views !== 1 || !matches(row.state)) {
        reasons.push(`${label}: expected a completed ${active}/${reason} draw, got ${row.state?.active}/${row.state?.reason}`);
        return false;
      }
      if (target && !matches(row.targetState)) {
        reasons.push(`${label}: render-target active=${row.targetState?.active}, expected ${active}/${reason}`);
        return false;
      }
    }
    return true;
  };

  for (const scene of scenes) {
    const sceneModes = scene.modes ?? modes;
    const sceneW = scene.width ?? width;
    const sceneH = scene.height ?? height;
    const allowLargeDxgi = scene.allowLargeDxgi ?? (sceneW * sceneH > 2560 * 1440);
    times[scene.name] = {};
    memory[scene.name] = {};
    for (const run of scene.runs) {
      totalDebugMessages += run.debugMessages ?? 0;
      if (run.debugMessages > 0)
        reasons.push(`${scene.name} (${run.provider}): ${run.debugMessages} D3D12 debug layer message(s)`);
      if (scene.hdrOff && run.outputHdr === true)
        reasons.push(`${scene.name} (${run.provider}): HDR output was active despite HDR-off check`);
      if (scene.reversedDepth && run.reversedDepth !== true)
        reasons.push(`${scene.name} (${run.provider}): reversedDepth was not active`);
    }

    const byLabel = new Map();
    for (const run of scene.runs)
      for (const entry of run.entries)
        byLabel.set(entry.label, entry);

    const native4x = byLabel.get(`${scene.name}-native-4x`);
    if (!native4x) {
      reasons.push(`${scene.name}: missing native-4x reference`);
    } else {
      times[scene.name]['native-4x'] = native4x.timings;
      memory[scene.name]['native-4x'] = { bytes: native4x.memory?.bytes ?? null, peak: native4x.memory?.peak ?? null, used: native4x.memory?.used ?? null };
      checkMemoryRow(native4x, `${scene.name} native-4x`, false, allowLargeDxgi);
      requireTimings(native4x, `${scene.name} native-4x`, false);
      checkFrames(native4x, 'off', { resize: scene.expectResize });
      if (native4x.state?.active !== 'off') reasons.push(`${scene.name} native-4x: active=${native4x.state?.active}, expected off`);
      if (!scene.expectResize && native4x.frames?.some((f, i) => i >= 7 && (f.allocations > 0 || f.compilations > 0 || f.rootSignatures > 0)))
        reasons.push(`${scene.name} native-4x: steady-frame allocation or shader compilation`);
    }

    const native1x = byLabel.get(`${scene.name}-native-1x`);
    if (native1x) {
      times[scene.name]['native-1x'] = native1x.timings;
      memory[scene.name]['native-1x'] = { bytes: native1x.memory?.bytes ?? null, peak: native1x.memory?.peak ?? null, used: native1x.memory?.used ?? null };
      checkMemoryRow(native1x, `${scene.name} native-1x`, false, allowLargeDxgi);
      requireTimings(native1x, `${scene.name} native-1x`, false);
      checkFrames(native1x, 'off');
    }

    for (const provider of ['fsr', 'dlss']) {
      const expectedActive = provider === 'dlss' ? 'dlss' : 'fsr31';
      let prevPixels = Infinity;
      for (const mode of sceneModes) {
        const key = `${scene.name}-${provider}-${mode}`;
        const entry = byLabel.get(key);
        if (!entry) {
          reasons.push(`${key}: missing run`);
          continue;
        }
        times[scene.name][`${provider}-${mode}`] = entry.timings;
        memory[scene.name][`${provider}-${mode}`] = {
          bytes: entry.memory?.bytes ?? null,
          peak: entry.memory?.peak ?? null,
          used: entry.memory?.used ?? null,
          dlssHistoryBytes: entry.memory?.uses?.find(u => u.name === 'DLSS vendor history')?.bytes ?? null,
        };
        if (!entry.settled) reasons.push(`${key}: did not finish preparation within warmup bound`);
        if (!scene.expectResize && entry.held > 0) reasons.push(`${key}: ${entry.held} held frame(s) during measurement`);
        const s = entry.state;
        if (scene.fallback) {
          if (s?.active === expectedActive) reasons.push(`${key}: unexpectedly drew ${expectedActive} despite declared fallback ${scene.fallback}`);
          if (s?.reason !== scene.fallback) reasons.push(`${key}: fallback reason=${s?.reason}, expected ${scene.fallback}`);
        } else {
          checkFrames(entry, expectedActive, { target: scene.expectTarget || scene.name === 'hud-feed', resize: scene.expectResize });
          if (s?.active !== expectedActive)
            reasons.push(`${key}: active=${s?.active} (reason=${s?.reason}, detail=${s?.detail || 'none'}), expected ${expectedActive}`);
          if (provider === 'dlss' && s?.reason !== 'none')
            reasons.push(`${key}: unexpected fallback reason=${s?.reason}`);
          if (s?.sceneSamples !== 1) reasons.push(`${key}: sceneSamples=${s?.sceneSamples}, expected 1`);
          if (s?.outputWidth !== sceneW || s?.outputHeight !== sceneH)
            reasons.push(`${key}: output ${s?.outputWidth}x${s?.outputHeight}, expected ${sceneW}x${sceneH}`);
          if (mode === 'native' && (s?.width !== sceneW || s?.height !== sceneH))
            reasons.push(`${key}: native render size ${s?.width}x${s?.height}, expected ${sceneW}x${sceneH}`);
          if (mode !== 'native' && (!(s?.width > 0 && s?.width < sceneW) || !(s?.height > 0 && s?.height < sceneH)))
            reasons.push(`${key}: reduced render size ${s?.width}x${s?.height} is invalid for ${sceneW}x${sceneH}`);
          const pixels = (s?.width ?? 0) * (s?.height ?? 0);
          if (pixels > prevPixels)
            reasons.push(`${key}: render size ${s?.width}x${s?.height} grew above previous higher-quality mode`);
          prevPixels = pixels;
          if (scene.expectTarget || scene.name === 'hud-feed') {
            const ts = entry.targetState;
            if (!ts) reasons.push(`${key}: missing render-target upscaleState(0)`);
            else {
              if (ts.active !== expectedActive)
                reasons.push(`${key}: render-target active=${ts.active}, expected ${expectedActive}`);
              if (ts.reason !== 'none')
                reasons.push(`${key}: render-target reason=${ts.reason}, expected none`);
            }
          }
        }
        if (scene.expectCut && entry.cutObserved !== true)
          reasons.push(`${key}: mid-sequence cut was not observed`);
        if (scene.expectResize && (entry.resizeMidObserved !== true || entry.resizeBackObserved !== true))
          reasons.push(`${key}: live resize mid/back transition was not observed`);
        checkMemoryRow(entry, key, provider === 'dlss' && !scene.fallback, allowLargeDxgi);
        requireTimings(entry, key, !scene.fallback);
        if (!scene.expectResize) {
          const steady = (entry.frames ?? []).slice(7);
          if (steady.some(f => f.allocations > 0 || f.compilations > 0 || f.rootSignatures > 0))
            reasons.push(`${key}: steady-frame GPU allocation or shader compilation`);
          if (steady.some(f => f.views !== 1 || f.cloudsComing))
            reasons.push(`${key}: incomplete steady frame or pending clouds`);
          if (steady.length >= 2) {
            const baseBytes = steady[0].memory?.bytes;
            if (Number.isSafeInteger(baseBytes) && steady.some(f => f.memory?.bytes !== baseBytes))
              reasons.push(`${key}: steady-frame GPU memory grew (${baseBytes} -> ${steady.at(-1).memory?.bytes})`);
          }
        }
        if (!entry.pictures?.length) reasons.push(`${key}: no picture saved`);
      }
    }

    // Both measurements are required. Only native 4x decides image quality.
    for (const mode of sceneModes) {
      const m = pictureMetrics[scene.name]?.[mode];
      const sequence = `${scene.name}/${mode}`;
      const check = (dlss, fsr, label) => {
        const measured = completePair(dlss, fsr);
        const result = measured ? compareSequenceQuality(dlss, fsr, label)
          : { ok: false, failures: [`${label}: missing image comparison metric`] };
        return {
          ...result, measured,
          dlssRms: dlss?.rmsCode ?? null, fsrRms: fsr?.rmsCode ?? null,
          dlssEdge: dlss?.worst1PctRmsCode ?? null, fsrEdge: fsr?.worst1PctRmsCode ?? null,
          dlssTemporal: dlss?.temporalRmsCode ?? null, fsrTemporal: fsr?.temporalRmsCode ?? null,
        };
      };
      const native = check(m?.dlssVsNative4x, m?.fsrVsNative4x, sequence);
      const fixed64 = check(m?.dlssVsFixed64, m?.fsrVsFixed64, `${sequence} fixed 64`);
      sequenceChecks.push({ sequence, frame: m?.frame, fallback: scene.fallback, ...native, fixed64 });
      if (!scene.fallback || !native.measured) reasons.push(...native.failures);
      if (!fixed64.measured) reasons.push(...fixed64.failures);
    }

    // Check automatic, Off, and recovery back to DLSS.
    const autoRun = byLabel.get(`${scene.name}-dlss-automatic-quality`);
    if (autoRun) checkFrames(autoRun, 'dlss');
    if (autoRun && autoRun.state?.active !== 'dlss')
      reasons.push(`${scene.name} automatic-quality: active=${autoRun.state?.active}, expected dlss`);
    const offRun = byLabel.get(`${scene.name}-dlss-off`);
    if (offRun) {
      checkFrames(offRun, 'off');
      if (offRun.state?.active !== 'off') reasons.push(`${scene.name} dlss-off: active=${offRun.state?.active}, expected off`);
      if (offRun.frames?.some(f => f.rasterSamples !== 4))
        reasons.push(`${scene.name} dlss-off: did not restore four scene samples`);
      if (native4x?.memory?.bytes && offRun.memory?.bytes > native4x.memory.bytes + 1024 * 1024)
        reasons.push(`${scene.name} dlss-off: memory ${offRun.memory.bytes} exceeds native-4x + 1 MiB (${native4x.memory.bytes})`);
    }
    const backRun = byLabel.get(`${scene.name}-dlss-back`);
    if (backRun) {
      checkFrames(backRun, 'dlss');
      if (backRun.state?.active !== 'dlss' || backRun.state?.reason !== 'none')
        reasons.push(`${scene.name} dlss-back: Off->DLSS recovery failed (active=${backRun.state?.active}, reason=${backRun.state?.reason})`);
      if (backRun.held > 0) reasons.push(`${scene.name} dlss-back: ${backRun.held} held frame(s) after recovery`);
      checkMemoryRow(backRun, `${scene.name} dlss-back`, true, allowLargeDxgi);
    }
  }

  // Evaluate the 3 negative controls (each must fail the image-quality gate).
  for (const ctrl of controls) {
    totalDebugMessages += ctrl.debugMessages ?? 0;
    if (ctrl.debugMessages > 0)
      reasons.push(`control ${ctrl.control}: ${ctrl.debugMessages} D3D12 debug layer message(s)`);
    const entry = ctrl.entry;
    const minIntercepts = entry?.frames?.length ?? 1;
    const active = checkFrames(entry, 'dlss');
    const measured = completePair(ctrl.dlssVsNative4x, ctrl.fsrVsNative4x);
    const cmp = compareSequenceQuality(ctrl.dlssVsNative4x, ctrl.fsrVsNative4x, `control/${ctrl.control}`);
    const caught = measured && active && !cmp.ok && (ctrl.controlIntercepts ?? 0) >= minIntercepts && entry?.state?.active === 'dlss';
    controlResults.push({
      control: ctrl.control,
      caught,
      intercepts: ctrl.controlIntercepts ?? 0,
      dlssRms: ctrl.dlssVsNative4x?.rmsCode ?? null,
      fsrRms: ctrl.fsrVsNative4x?.rmsCode ?? null,
      dlssEdge: ctrl.dlssVsNative4x?.worst1PctRmsCode ?? null,
      fsrEdge: ctrl.fsrVsNative4x?.worst1PctRmsCode ?? null,
      dlssTemporal: ctrl.dlssVsNative4x?.temporalRmsCode ?? null,
      fsrTemporal: ctrl.fsrVsNative4x?.temporalRmsCode ?? null,
    });
    if ((ctrl.controlIntercepts ?? 0) < minIntercepts)
      reasons.push(`control ${ctrl.control}: intercepted only ${ctrl.controlIntercepts ?? 0}/${minIntercepts} slSetConstants calls`);
    if (entry?.state?.active !== 'dlss')
      reasons.push(`control ${ctrl.control}: active=${entry?.state?.active}, expected dlss`);
    if (!measured)
      reasons.push(`control ${ctrl.control}: missing image comparison metric`);
    else if (cmp.ok)
      reasons.push(`control ${ctrl.control}: deliberately wrong input unexpectedly passed image comparison (dlss rms=${ctrl.dlssVsNative4x?.rmsCode}, fsr rms=${ctrl.fsrVsNative4x?.rmsCode})`);
  }

  // Evaluate missing-file & wrong-file fallback checks on the RTX PC.
  for (const fb of fallbacks) {
    totalDebugMessages += fb.debugMessages ?? 0;
    if (fb.debugMessages > 0)
      reasons.push(`fallback ${fb.name}: ${fb.debugMessages} D3D12 debug layer message(s)`);
    const s = fb.entry?.state;
    if (fb.entry?.frames) checkFrames(fb.entry, 'fsr31', { reason: fb.expectedReason });
    if (s?.active !== 'fsr31')
      reasons.push(`fallback ${fb.name}: active=${s?.active}, expected fsr31`);
    if (s?.reason !== fb.expectedReason || s?.support?.dlss?.reason !== fb.expectedReason)
      reasons.push(`fallback ${fb.name}: reason=${s?.reason}/${s?.support?.dlss?.reason}, expected ${fb.expectedReason}`);
    if (!fb.entry?.pictures?.length)
      reasons.push(`fallback ${fb.name}: no picture saved`);
  }

  // Evaluate 500-frame memory soak.
  let memoryDelta500Bytes = null;
  if (memorySoak) {
    totalDebugMessages += memorySoak.debugMessages ?? 0;
    if (memorySoak.debugMessages > 0)
      reasons.push(`memory-500: ${memorySoak.debugMessages} D3D12 debug layer message(s)`);
    const entry = memorySoak.entry;
    if (!entry || (entry.frames?.length ?? 0) < 500)
      reasons.push(`memory-500: drew ${entry?.frames?.length ?? 0} frames, expected >= 500`);
    else {
      checkFrames(entry, 'dlss');
      if (entry.state?.active !== 'dlss' || entry.state?.reason !== 'none')
        reasons.push(`memory-500: active=${entry.state?.active}, expected dlss`);
      const steady = entry.frames.slice(15);
      const startBytes = steady[0]?.memory?.bytes;
      const endBytes = steady.at(-1)?.memory?.bytes;
      if (Number.isSafeInteger(startBytes) && Number.isSafeInteger(endBytes)) {
        memoryDelta500Bytes = endBytes - startBytes;
        if (memoryDelta500Bytes > 0)
          reasons.push(`memory-500: tracked GPU memory grew by ${memoryDelta500Bytes} bytes over 500 frames (${startBytes} -> ${endBytes})`);
      } else {
        reasons.push('memory-500: missing tracked GPU memory readings');
      }
      if (steady.some(f => f.allocations > 0 || f.compilations > 0 || f.rootSignatures > 0))
        reasons.push('memory-500: steady-frame GPU allocation or shader compilation during 500-frame run');
    }
  }

  // Evaluate 1440p and 4K GPU timing passes.
  for (const [resName, resData] of Object.entries(resolutionTimings)) {
    const allowLargeDxgi = resName === '4k';
    times[`timing-${resName}`] = {};
    memory[`timing-${resName}`] = {};
    for (const run of resData.runs ?? []) {
      totalDebugMessages += run.debugMessages ?? 0;
      if (run.debugMessages > 0)
        reasons.push(`timing-${resName} (${run.provider}): ${run.debugMessages} D3D12 debug layer message(s)`);
      for (const entry of run.entries ?? []) {
        const suffix = entry.label.replace(new RegExp(`^timing-${resName}-`), '');
        times[`timing-${resName}`][suffix] = entry.timings;
        memory[`timing-${resName}`][suffix] = {
          bytes: entry.memory?.bytes ?? null,
          peak: entry.memory?.peak ?? null,
          used: entry.memory?.used ?? null,
        };
        checkMemoryRow(entry, entry.label, run.provider === 'dlss', allowLargeDxgi);
        requireTimings(entry, entry.label, run.provider !== 'native');
        checkFrames(entry, run.provider === 'native' ? 'off' : run.provider === 'fsr' ? 'fsr31' : 'dlss');
        if (run.provider === 'dlss' && entry.state?.active !== 'dlss')
          reasons.push(`${entry.label}: active=${entry.state?.active}, expected dlss`);
        if (run.provider === 'fsr' && entry.state?.active !== 'fsr31')
          reasons.push(`${entry.label}: active=${entry.state?.active}, expected fsr31`);
        const steady = (entry.frames ?? []).slice(7);
        if (steady.length >= 2) {
          const baseBytes = steady[0].memory?.bytes;
          if (Number.isSafeInteger(baseBytes) && steady.some(f => f.memory?.bytes !== baseBytes))
            reasons.push(`${entry.label}: steady-frame GPU memory grew (${baseBytes} -> ${steady.at(-1).memory?.bytes})`);
        }
      }
    }
    for (const reqKey of ['native-4x', 'native-1x', 'fsr-quality', 'dlss-quality']) {
      if (!times[`timing-${resName}`][reqKey])
        reasons.push(`timing-${resName}: missing ${reqKey} timing measurement`);
    }
  }

  const ok = reasons.length === 0;
  const peakMiB = (peakBytes / (1024 * 1024)).toFixed(1);
  const fmt = v => (v === null || v === undefined) ? 'n/a' : `${v}ms`;
  const t1440 = times['timing-1440p'] ?? {};
  const t4k = times['timing-4k'] ?? {};
  const timingTag = (t1440['dlss-quality'] || t4k['dlss-quality'])
    ? `, 1440p=dlss:${fmt(t1440['dlss-quality']?.frameGpuMedianMs)}/fsr:${fmt(t1440['fsr-quality']?.frameGpuMedianMs)}/native4x:${fmt(t1440['native-4x']?.frameGpuMedianMs)}, 4K=dlss:${fmt(t4k['dlss-quality']?.frameGpuMedianMs)}/fsr:${fmt(t4k['fsr-quality']?.frameGpuMedianMs)}/native4x:${fmt(t4k['native-4x']?.frameGpuMedianMs)}`
    : '';
  const summaryLine = ok
    ? `PASS: ${scenes.length} scene(s), ${modes.length} mode(s) (DLSS ${dlssVersion || 'unknown'} on ${adapter}, debugMessages=${totalDebugMessages}, peakMiB=${peakMiB}${hasUsed ? `, dxgiUsedMiB=${(peakUsed / (1024 * 1024)).toFixed(1)}` : ''}${timingTag}, out=${outDir})`
    : `FAIL: ${reasons.join('; ')} (out=${outDir})`;

  return {
    ok,
    reasons,
    summaryLine,
    totalDebugMessages,
    peakBytes,
    peakUsed: hasUsed ? peakUsed : null,
    memoryDelta500Bytes,
    referencePolicy: 'Native 4x decides. The first run failed 10 of 12 comparisons (moving Quality frame 40 RMS 1.284 vs FSR 0.928). ' +
      'After that failure we added a fixed-time mean of 64 jittered native pictures because four samples can misjudge subpixel edges.',
    sequenceChecks,
    controlResults,
    times,
    memory,
    provenance: { adapter, driverVersion, streamlineVersion, dlssVersion },
  };
}

export function formatSequenceLines(verdict) {
  const score = row => row.measured
    ? `${row.ok ? 'PASS' : 'FAIL'} ${row.dlssRms}/${row.fsrRms} ${row.dlssEdge}/${row.fsrEdge} ${row.dlssTemporal}/${row.fsrTemporal}`
    : 'MISSING';
  return [
    verdict.referencePolicy,
    'DLSS/FSR errors in order of RMS, worst 1%, temporal. Each must be <= FSR. Fallback rows are informational.',
    ...verdict.sequenceChecks.map(row =>
      `${row.sequence} f${row.frame ?? '?'}${row.fallback ? ` (fallback ${row.fallback})` : ''} | native 4x ${score(row)} | fixed 64 ${score(row.fixed64)}`),
  ];
}

// Formats report.txt strictly <= 60 lines: PASS or FAIL on line 1, then key numbers.
export function formatReportTxt({ verdict, elapsedSeconds = null, sheetFile = 'comparison-sheet.png' }) {
  const fmt = v => (v === null || v === undefined) ? 'n/a' : `${v}`;
  const fmtMs = v => (v === null || v === undefined) ? 'n/a' : `${v}ms`;
  const lines = [];
  lines.push(verdict.ok ? 'PASS' : `FAIL: ${verdict.reasons[0] ?? 'verification failed'}`);
  lines.push(`Adapter: ${verdict.provenance?.adapter || 'unknown'} | Driver: ${verdict.provenance?.driverVersion || 'unknown'}`);
  lines.push(`Versions: Streamline ${verdict.provenance?.streamlineVersion || 'unknown'} | DLSS ${verdict.provenance?.dlssVersion || 'unknown'} | Debug messages: ${verdict.totalDebugMessages}`);
  lines.push(`Peak tracked GPU memory: ${(verdict.peakBytes / (1024 * 1024)).toFixed(1)} MiB${verdict.peakUsed != null ? ` | DXGI peak: ${(verdict.peakUsed / (1024 * 1024)).toFixed(1)} MiB` : ''}${elapsedSeconds != null ? ` | Post-build: ${elapsedSeconds}s` : ''}`);
  if (verdict.memoryDelta500Bytes !== null) {
    lines.push(`500-frame memory delta: ${verdict.memoryDelta500Bytes} bytes`);
  }

  for (const res of ['1440p', '4k']) {
    const t = verdict.times[`timing-${res}`];
    if (!t) continue;
    lines.push(`GPU ${res.toUpperCase()} median frame: native4x=${fmtMs(t['native-4x']?.frameGpuMedianMs)} native1x=${fmtMs(t['native-1x']?.frameGpuMedianMs)} fsr=${fmtMs(t['fsr-quality']?.frameGpuMedianMs)} (up ${fmtMs(t['fsr-quality']?.upscaleGpuMedianMs)}) dlss=${fmtMs(t['dlss-quality']?.frameGpuMedianMs)} (up ${fmtMs(t['dlss-quality']?.upscaleGpuMedianMs)})`);
  }

  if (verdict.controlResults?.length) {
    lines.push('Negative controls (must fail image gate):');
    for (const c of verdict.controlResults) {
      lines.push(`  ${c.control}: ${c.caught ? 'CAUGHT' : 'MISSED'} intercepts=${c.intercepts} rms(dlss=${fmt(c.dlssRms)},fsr=${fmt(c.fsrRms)}) edge(dlss=${fmt(c.dlssEdge)},fsr=${fmt(c.fsrEdge)}) temp(dlss=${fmt(c.dlssTemporal)},fsr=${fmt(c.fsrTemporal)})`);
    }
  }

  if (verdict.sequenceChecks?.length) {
    const sequences = formatSequenceLines(verdict);
    const reservedTail = (verdict.ok ? 0 : Math.min(8, verdict.reasons.length) + 1) + 2;
    const room = Math.max(1, MAX_REPORT_LINES - lines.length - reservedTail);
    lines.push(...sequences.slice(0, room));
    if (sequences.length > room)
      lines.push(`  See sequences.txt for all ${verdict.sequenceChecks.length} comparisons.`);
  }

  if (!verdict.ok && verdict.reasons.length) {
    lines.push('Failure reasons:');
    const remaining = Math.max(1, MAX_REPORT_LINES - lines.length - 1);
    for (const r of verdict.reasons.slice(0, remaining)) lines.push(`  - ${r}`);
  }

  lines.push(`Files: ${sheetFile}, sequences.txt, report.json, times.json, memory.json, metrics.json`);
  const clamped = lines.slice(0, MAX_REPORT_LINES);
  return clamped.join('\n') + '\n';
}
