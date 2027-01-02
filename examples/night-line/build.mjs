// Build Night Line under out/ and optionally install it into a web player.
// Limits: output stays inside out/ with no symlinks/junctions; never overwrites
// editable night-line.blend or stale/unknown files (pick a new --out folder).
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { constants, copyFileSync, existsSync, lstatSync, mkdirSync, readdirSync, readFileSync, realpathSync, writeFileSync } from 'node:fs';
import { isAbsolute, join, parse, relative, resolve, sep } from 'node:path';
import { parseArgs } from 'node:util';

export const REPO_ROOT = resolve(import.meta.dirname, '..', '..');
export const USAGE = `Usage: node examples/night-line/build.mjs [--out out/my-folder] [--player out/viewer-web/player]
  --out, -o <dir>   Output folder inside out/ (default: out/night-line)
  --player <dir>    Built web player folder (e.g. out/viewer-web/player)
  --help, -h        Show this message
Uses BLENDER env, Windows Program Files, or PATH. Reuses matching pack + hash;
never overwrites night-line.blend or stale outputs (choose a new --out).`;

const norm = (p) => (process.platform === 'win32' ? resolve(p).toLowerCase() : resolve(p));
const isInside = (parent, child) => { const r = relative(norm(parent), norm(child)); return r !== '' && !r.startsWith('..') && !isAbsolute(r); };
const quote = (s) => (/^[A-Za-z0-9_./:\\@+-]+$/.test(s) ? s : `"${s.replace(/"/g, '\\"')}"`);
const relDisplay = (p, root) => (isInside(root, p) ? relative(root, p).split(sep).join('/') : p);
const lstatOrNull = (p) => { try { return lstatSync(p); } catch (e) { if (e.code === 'ENOENT') return null; throw e; } };
const assertFileOrMissing = (file) => {
  const st = lstatOrNull(file);
  if (st && (st.isSymbolicLink() || !st.isFile())) throw new Error(`Refusing symlink or non-file: ${file}`);
  return st;
};

export function findBlender(env = process.env, platform = process.platform) {
  if (env.BLENDER?.trim()) return env.BLENDER.trim();
  if (platform === 'win32') {
    const roots = [env.ProgramFiles, env['ProgramFiles(x86)']].filter(Boolean);
    for (const pf of roots.length ? roots : ['C:\\Program Files']) {
      const bf = join(pf, 'Blender Foundation');
      if (!existsSync(bf)) continue;
      for (const d of readdirSync(bf).sort((a, b) => b.localeCompare(a, undefined, { numeric: true }))) {
        const exe = join(bf, d, 'blender.exe');
        if (existsSync(exe)) return exe;
      }
    }
  }
  return 'blender';
}

function assertNoLinks(target, base) {
  let cur = isInside(base, target) ? base : parse(target).root;
  for (const seg of relative(cur, target).split(sep).filter(Boolean)) {
    cur = join(cur, seg);
    const st = lstatOrNull(cur);
    if (!st) break;
    if (st.isSymbolicLink() || !st.isDirectory()) throw new Error(`Refusing symlink/junction or non-directory: ${cur}`);
  }
}

function installPlayerFile(src, dst) {
  if (assertFileOrMissing(dst)) {
    if (readFileSync(dst).equals(readFileSync(src))) return;
    throw new Error(`Refusing to clobber existing player file: ${dst}. Remove it or use a clean --player folder.`);
  }
  copyFileSync(src, dst, constants.COPYFILE_EXCL);
}

export function buildNightLine({
  repoRoot = REPO_ROOT, outDir, playerDir, blender, nodePath = process.execPath,
  env = process.env, platform = process.platform, log = console.log,
  run = (cmd, args, opts) => spawnSync(cmd, args, { encoding: 'utf8', windowsHide: true, ...opts }),
} = {}) {
  const root = realpathSync(resolve(repoRoot));
  const [station, stage, compiler] = ['examples/night-line/station.py', 'examples/night-line/night-line.stage', 'raysynapse/assets/compile.mjs'].map((f) => join(root, ...f.split('/')));
  for (const f of [station, stage, compiler]) if (!assertFileOrMissing(f)) throw new Error(`Missing required file: ${f}`);

  const targetOut = resolve(root, outDir ?? join('out', 'night-line'));
  if (!isInside(join(root, 'out'), targetOut)) throw new Error(`--out must be inside out/: ${targetOut}`);
  assertNoLinks(targetOut, root);

  const art = join(root, 'examples', 'night-line', 'art');
  const pictures = existsSync(art) ? readdirSync(art).filter((f) => f.endsWith('.png')).sort().map((f) => join(art, f)) : [];
  const [blend, glb, pack, hashFile] = ['night-line.blend', 'night-line.glb', 'night-line.pack', 'night-line.sha256'].map((f) => join(targetOut, f));
  const [stBlend, stGlb, stPack, stHash] = [blend, glb, pack, hashFile].map(assertFileOrMissing);
  // The compiler and source both affect the generated pack. Do not silently
  // reuse a truncated pack or disguise local edits by rebuilding over them.
  const sourceHash = [station, ...pictures, compiler].reduce((h, f) => h.update(readFileSync(f)), createHash('sha256')).digest('hex');
  const signature = () => sourceHash + ' ' + createHash('sha256').update(readFileSync(pack)).digest('hex');
  const reused = Boolean(stPack?.size && stHash && readFileSync(hashFile, 'utf8').trim() === signature());
  if (!reused && (stBlend || stGlb || stPack || stHash)) {
    throw new Error(`${stBlend ? 'Editable night-line.blend is never overwritten.' : 'Existing or stale pack found.'} Choose a new --out folder (e.g. --out out/night-line-2).`);
  }

  const resolvedPlayer = playerDir !== undefined ? resolve(root, playerDir) : null;
  if (resolvedPlayer) {
    if (!isInside(join(root, 'out'), resolvedPlayer)) throw new Error('--player must be inside out/');
    assertNoLinks(resolvedPlayer, root);
    if (!lstatOrNull(resolvedPlayer)?.isDirectory() || !assertFileOrMissing(join(resolvedPlayer, 'index.html'))) throw new Error(`Invalid web player folder: ${resolvedPlayer}. Run "make viewer-web" first.`);
    if (norm(resolvedPlayer) === norm(targetOut)) throw new Error('--player and --out must be different folders.');
    for (const f of ['demo.pack', 'demo.stage']) assertFileOrMissing(join(resolvedPlayer, f));
  }

  if (!reused) {
    mkdirSync(targetOut, { recursive: true });
    const bin = blender || findBlender(env, platform);
    const bRes = run(bin, ['-b', '-t', '5', '--factory-startup', '--python-exit-code', '1', '--python', station, '--', targetOut], { cwd: root, stdio: 'inherit' });
    if (bRes.error?.code === 'ENOENT') throw new Error(`Blender not found ("${bin}"). Set BLENDER or add Blender to PATH.`);
    if (bRes.error || bRes.status !== 0) throw new Error(`Blender failed (${bRes.error?.message ?? `exit ${bRes.status}`}).`);
    if (!assertFileOrMissing(glb)?.size) throw new Error(`Blender did not write a valid GLB: ${glb}`);
    const cRes = run(nodePath, [compiler, glb, pack], { cwd: root, stdio: 'inherit' });
    if (cRes.error || cRes.status !== 0) throw new Error(`Asset compiler failed (${cRes.error?.message ?? `exit ${cRes.status}`}).`);
    if (!assertFileOrMissing(pack)?.size) throw new Error(`Asset compiler did not write a valid pack: ${pack}`);
    writeFileSync(hashFile, `${signature()}\n`, { flag: 'wx' });
  }

  const nativeCommand = ['out/viewer/player/model-viewer.exe', relDisplay(pack, root), '--stage', 'examples/night-line/night-line.stage', '--studio'].map(quote).join(' ');
  const webUrl = 'http://127.0.0.1:8080/?stage';
  log(`${reused ? 'Reused' : 'Built'} ${relDisplay(pack, root)}\nNative: ${nativeCommand}`);
  if (resolvedPlayer) {
    installPlayerFile(pack, join(resolvedPlayer, 'demo.pack'));
    installPlayerFile(stage, join(resolvedPlayer, 'demo.stage'));
    log(`Web:    node examples/model-viewer/serve.mjs ${quote(relDisplay(resolvedPlayer, root))}\nOpen:   ${webUrl}`);
  } else log(`Web:    pass --player out/viewer-web/player, then serve and open ${webUrl}`);
  return { outDir: targetOut, packPath: pack, reused, nativeCommand, webUrl };
}

export function runCli(argv = process.argv.slice(2)) {
  const { values } = parseArgs({ args: argv, allowPositionals: false, strict: true, options: { out: { type: 'string', short: 'o' }, player: { type: 'string' }, help: { type: 'boolean', short: 'h', default: false } } });
  if (values.help) return (console.log(USAGE), { help: true });
  if ((values.out !== undefined && !values.out.trim()) || (values.player !== undefined && !values.player.trim())) throw new Error(`Missing option value.\n\n${USAGE}`);
  return buildNightLine({ outDir: values.out, playerDir: values.player });
}
if (import.meta.main) { try { runCli(); } catch (e) { console.error(e.message); process.exitCode = 1; } }
