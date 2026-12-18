// Offline batch glTF 2.0 (.glb) metadata preflight CLI for the RaySynapse model viewer.
// Node 24 builtins only; no network access, no image decoding, no packing, no file writes.

import { pathToFileURL } from 'node:url';
import { createHash } from 'node:crypto';
import { closeSync, constants, fstatSync, lstatSync, openSync, readSync } from 'node:fs';
import { formatImportSummary, inspectGlb, REPORT_LIMITS, REPORT_SCHEMA_VERSION } from './web/import-report.mjs';

export const BATCH_LIMITS = Object.freeze({
  maxFiles: 128, maxFileBytes: REPORT_LIMITS.maxGlbBytes,
  maxTotalBytes: 128 * 1024 * 1024, maxResponseBytes: 2 * 1024 * 1024,
});
// Includes the escaped basename (120), summary fields (520), digest and envelope.
const COMPACT_RESERVE = 1536;
const USAGE = 'Usage: node examples/model-viewer/batch-report.mjs [--strict] [--] <file.glb> [...]\n\n'
  + 'Offline metadata preflight for explicit local .glb files (writes JSON to stdout).\n'
  + '  --strict  Exit 2 when any file has warnings and none are rejected\n  --help    Show this message\n\n'
  + 'Exit codes: 0 compatible/warnings, 1 usage error, 2 --strict warnings, 3 rejected.';

function validatePath(raw) {
  if (!raw || raw.includes('\0')) return 'Empty or invalid file path argument.';
  if (/^[a-zA-Z][a-zA-Z0-9+.-]+:|^[a-zA-Z]:(?:\/\/|[^\\/]|$)/.test(raw)) return 'URLs and protocol paths are not supported; pass explicit local file paths.';
  if (/^(?:[\\/]{2}|[\\/]\?\?[\\/])|(?:^|[\\/])(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)/i.test(raw)) return 'UNC and device paths are not supported; pass explicit local file paths.';
  if (raw.split(/[\\/]/).includes('..')) return 'Parent traversal (..) is not supported; pass explicit local file paths.';
  return null;
}

function clipJson(value, maxBytes) {
  if (typeof value !== 'string' || Buffer.byteLength(JSON.stringify(value)) <= maxBytes) return value ?? null;
  const chars = [...value];
  let lo = 0, hi = chars.length;
  while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (Buffer.byteLength(JSON.stringify(`${chars.slice(0, mid).join('')}…`)) <= maxBytes) lo = mid; else hi = mid - 1; }
  return lo > 0 ? `${chars.slice(0, lo).join('')}…` : '';
}
function safeBasename(raw) {
  const parts = (String(raw).replace(/[\\/]+$/, '') || String(raw)).split(/[\\/]/);
  return clipJson((parts[parts.length - 1] || '').replace(/[\x00-\x1f\x7f]+/g, ' ').trim() || 'unknown', 120);
}
function rejectedReport(fileName, byteLength, code, category, title, detail, fixAction) {
  const fixes = fixAction ? [{ id: code, severity: 'rejected', category, title, action: fixAction, codes: [code] }] : [];
  return {
    schemaVersion: REPORT_SCHEMA_VERSION, ok: false, status: 'rejected', truncated: false,
    file: { name: fileName, byteLength: byteLength ?? 0, isGlb: false, gltfVersion: null, minVersion: null, generator: null },
    stats: { scenes: 0, nodes: 0, meshes: 0, primitives: 0, materials: 0, textures: 0, images: 0, animations: 0, skins: 0, morphTargets: 0, uvSets: [], vertices: null, triangles: null },
    extensions: { used: [], required: [], supported: [], unsupportedOptional: [], unsupportedRequired: [] }, fixes, warnings: [], error: detail,
    features: { used: [code], supported: [], approximated: [], rejected: [{ code, category, status: 'rejected', title, detail, count: 1, examples: [], fixId: fixAction ? code : null }] },
    summary: { badge: 'Rejected', toastTone: 'error', headline: `Cannot import: ${title}.`, counts: { supported: 0, approximated: 0, rejected: 1, fixes: fixes.length } },
  };
}
function compactReport(report) {
  const ok = Boolean(report.ok && report.status !== 'rejected');
  const sum = formatImportSummary(report, { maxLines: 2, maxFixes: 1 });
  return {
    schemaVersion: report.schemaVersion ?? REPORT_SCHEMA_VERSION, ok, status: ok ? report.status : 'rejected',
    summary: { badge: sum.badge, toastTone: sum.toastTone, headline: clipJson(sum.headline, 160), counts: sum.counts, topFix: clipJson(sum.topFix, 200) },
    error: clipJson(report.error, 160), truncated: true,
  };
}

function mapFsError(err) {
  const c = err?.code;
  if (c === 'ENOENT' || c === 'ENOTDIR') return ['io.not_found', 'File not found', 'Verify the file path exists before retrying.'];
  if (c === 'ELOOP') return ['io.symlink', 'Symbolic links are not supported', 'Pass the regular target .glb file path directly.'];
  if (c === 'EISDIR') return ['io.directory', 'Directories are not supported', 'Pass explicit .glb file paths instead of directories.'];
  if (c === 'EACCES' || c === 'EPERM') return ['io.permission', 'File cannot be read', 'Check read permissions on the target file.'];
  return ['io.read_error', 'Unable to read input file', 'Confirm the path points to a readable regular .glb file.'];
}

function hasParentSymlink(trimmed) {
  const drive = /^[a-zA-Z]:[\\/]/.exec(trimmed);
  let cur = drive ? drive[0] : /^[\\/]/.test(trimmed) ? trimmed[0] : '';
  const segs = trimmed.slice(cur.length).split(/[\\/]+/).filter(Boolean);
  for (let i = 0; i < segs.length - 1; i++) {
    if (segs[i] === '.') continue;
    cur = cur ? (/[\\/]$/.test(cur) ? `${cur}${segs[i]}` : `${cur}/${segs[i]}`) : segs[i];
    if (lstatSync(cur).isSymbolicLink()) return true;
  }
  return false;
}

function readBoundedFile(filePath, remainingBytes, maxFileBytes) {
  const fail = (size, code, category, title, detail, fix) => ({ ok: false, size, code, category, title, detail, fix });
  const pathErr = validatePath(filePath);
  if (pathErr) return fail(null, 'io.invalid_path', 'io', 'Unsupported file path', pathErr, 'Pass an explicit local file path without URLs, UNC/device prefixes, or "..".');
  const trimmed = /^[a-zA-Z]:[\\/]+$/.test(filePath) ? filePath.slice(0, 3) : /^[\\/]+$/.test(filePath) ? filePath[0] : filePath.replace(/[\\/]+$/, '');
  const checkStat = (st) => {
    if (st.isSymbolicLink()) return fail(null, 'io.symlink', 'io', 'Symbolic links are not supported', 'Symbolic links and junctions are rejected before reading.', 'Pass the regular target .glb file path directly.');
    if (st.isDirectory()) return fail(null, 'io.directory', 'io', 'Directories are not supported', 'Directories are rejected; recursive walks are disabled.', 'Pass explicit .glb file paths instead of directories.');
    if (!st.isFile()) return fail(null, 'io.non_regular', 'io', 'Non-regular file rejected', 'Only regular files are accepted.', 'Pass a regular local .glb file.');
    if (st.size > maxFileBytes) return fail(st.size, 'budget.file_size', 'budget', 'File exceeds 32 MiB limit', `File size (${st.size} bytes) exceeds the ${maxFileBytes}-byte limit.`, 'Reduce .glb size to 32 MiB or less before retrying.');
    if (st.size > remainingBytes) return fail(st.size, 'budget.batch_bytes', 'budget', 'Batch byte limit exceeded', 'Inspecting this file would exceed the batch byte budget.', 'Split inputs into smaller batches.');
    return null;
  };
  let lst, fd;
  try {
    if (hasParentSymlink(trimmed)) return fail(null, 'io.symlink', 'io', 'Symbolic links are not supported', 'Parent symbolic links and junctions are rejected before reading.', 'Pass the regular target .glb file path directly.');
    lst = lstatSync(trimmed);
  } catch (err) { const [code, title, fix] = mapFsError(err); return fail(null, code, 'io', title, `${title}.`, fix); }
  const preErr = checkStat(lst);
  if (preErr) return preErr;
  if (/[\\/]$/.test(filePath)) return fail(null, 'io.not_found', 'io', 'File not found', 'Trailing slash on non-directory path.', 'Pass the regular target .glb file path without a trailing slash.');
  try {
    fd = openSync(trimmed, constants.O_RDONLY | (constants.O_NOFOLLOW ?? 0));
    const fst = fstatSync(fd), fdErr = checkStat(fst);
    if (fdErr) return fdErr;
    const changed = () => fail(fst.size, 'io.file_changed', 'io', 'File changed during read',
      'The input did not remain stable.', 'Retry once the file is stable.');
    if (lst.dev !== fst.dev || lst.ino !== fst.ino || lst.size !== fst.size || lst.mtimeMs !== fst.mtimeMs)
      return changed();
    const buf = Buffer.allocUnsafe(fst.size);
    let offset = 0;
    while (offset < fst.size) {
      const n = readSync(fd, buf, offset, fst.size - offset, null);
      if (n === 0) return changed();
      offset += n;
    }
    const after = fstatSync(fd);
    if (after.size !== fst.size || after.mtimeMs !== fst.mtimeMs) return changed();
    return { ok: true, bytes: buf, size: offset };
  } catch (err) { const [code, title, fix] = mapFsError(err); return fail(null, code, 'io', title, `${title}.`, fix); }
  finally { if (fd !== undefined) try { closeSync(fd); } catch {} }
}
export function parseArgs(argv, limits = BATCH_LIMITS) {
  let strict = false, endFlags = false;
  const files = [];
  for (const arg of argv) {
    if (!endFlags && (arg === '--help' || arg === '-h')) return { help: true };
    if (!endFlags && arg === '--') { endFlags = true; continue; }
    if (!endFlags && arg === '--strict') { strict = true; continue; }
    if (!endFlags && arg.startsWith('-')) return { error: 'Unknown option. Use --help for usage.' };
    const pathErr = validatePath(arg);
    if (pathErr) return { error: pathErr };
    files.push(arg);
  }
  if (files.length === 0) return { error: 'Expected at least one local .glb file path.' };
  if (files.length > limits.maxFiles) return { error: `Too many input files (${files.length}); maximum is ${limits.maxFiles}.` };
  return { help: false, strict, files };
}
export function runBatch(paths, options = {}) {
  const limits = { ...BATCH_LIMITS, ...options.limits }, strict = Boolean(options.strict), entries = [];
  const totals = { files: paths.length, compatible: 0, warnings: 0, rejected: 0, bytesInspected: 0 };
  let truncated = false, usedBytes = Buffer.byteLength(JSON.stringify({
    schemaVersion: REPORT_SCHEMA_VERSION, mode: 'metadata-preflight', strict, limits,
    totals: { files: paths.length, compatible: paths.length, warnings: paths.length, rejected: paths.length, bytesInspected: limits.maxTotalBytes },
    truncated: false, files: [],
  })) + 1;
  for (let i = 0; i < paths.length; i++) {
    const base = safeBasename(paths[i]), sep = i > 0 ? 1 : 0;
    const read = readBoundedFile(paths[i], limits.maxTotalBytes - totals.bytesInspected, limits.maxFileBytes);
    const sha256 = read.ok ? createHash('sha256').update(read.bytes).digest('hex') : null;
    if (read.ok) totals.bytesInspected += read.size;
    const report = read.ok ? inspectGlb(read.bytes, { fileName: base, fileBytes: read.size }) : rejectedReport(base, read.size, read.code, read.category, read.title, read.detail, read.fix);
    const status = report.ok && report.status !== 'rejected' ? (report.status === 'compatible_with_warnings' ? 'compatible_with_warnings' : 'compatible') : 'rejected';
    totals[status === 'rejected' ? 'rejected' : status === 'compatible_with_warnings' ? 'warnings' : 'compatible']++;
    let entry = { ordinal: i + 1, file: base, size: read.size, sha256, ok: status !== 'rejected', status, reportTruncated: false, report };
    let entryBytes = Buffer.byteLength(JSON.stringify(entry));
    if (usedBytes + sep + entryBytes + (paths.length - i - 1) * COMPACT_RESERVE > limits.maxResponseBytes) {
      truncated = true;
      entry = { ...entry, reportTruncated: true, report: compactReport(report) };
      entryBytes = Buffer.byteLength(JSON.stringify(entry));
      if (entryBytes > COMPACT_RESERVE) throw new RangeError('Compact entry exceeded the report reserve');
    }
    usedBytes += sep + entryBytes;
    entries.push(entry);
  }
  if (usedBytes > limits.maxResponseBytes) throw new RangeError('Response budget too small for these inputs');
  const exitCode = totals.rejected > 0 ? 3 : strict && totals.warnings > 0 ? 2 : 0;
  return { exitCode, output: { schemaVersion: REPORT_SCHEMA_VERSION, mode: 'metadata-preflight', strict, limits, totals, truncated, files: entries } };
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const parsed = parseArgs(process.argv.slice(2));
  if (parsed.help) process.stdout.write(`${USAGE}\n`);
  else if (parsed.error) { process.stderr.write(`${parsed.error}\n\n${USAGE}\n`); process.exitCode = 1; }
  else {
    const { exitCode, output } = runBatch(parsed.files, { strict: parsed.strict });
    const compact = `${JSON.stringify(output)}\n`;
    const pretty = Buffer.byteLength(compact) * 2 <= output.limits.maxResponseBytes ? `${JSON.stringify(output, null, 2)}\n` : null;
    process.stdout.write(pretty && Buffer.byteLength(pretty) <= output.limits.maxResponseBytes ? pretty : compact);
    process.exitCode = exitCode;
  }
}
