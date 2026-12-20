// Bounded Node test runner with --test-force-exit, an overall timeout, active-file reporting,
// and process-tree cleanup on timeout. Also serves as a minimal --test-reporter when imported.
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, globSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

// Reporter entry point used via --test-reporter=<this file> --test-reporter-destination=<trackFile>.
export default async function* trackFiles(source) {
  for await (const event of source) {
    const file = event.data?.file;
    if (!file) continue;
    if (event.type === 'test:start' && event.data.nesting === 0) yield `START\t${file}\n`;
    else if ((event.type === 'test:pass' || event.type === 'test:fail') && event.data.nesting === 0) yield `END\t${file}\n`;
  }
}

function killTree(pid) {
  if (!pid) return;
  try {
    if (process.platform === 'win32') {
      spawnSync('taskkill.exe', ['/pid', String(pid), '/T', '/F'], { windowsHide: true, stdio: 'ignore', timeout: 5000 });
    } else {
      process.kill(-pid, 'SIGKILL');
    }
  } catch {
    try { process.kill(pid, 'SIGKILL'); } catch { /* already gone */ }
  }
}

function stillRunningFiles(trackPath, fallbackFiles) {
  const counts = new Map();
  let lastStarted = null;
  if (existsSync(trackPath)) {
    for (const line of readFileSync(trackPath, 'utf8').split(/\r?\n/)) {
      const [kind, file] = line.split('\t');
      if (!file) continue;
      const rel = relative(process.cwd(), file).replaceAll('\\', '/') || file;
      if (kind === 'START') {
        counts.set(rel, (counts.get(rel) ?? 0) + 1);
        lastStarted = rel;
      } else if (kind === 'END') {
        counts.set(rel, Math.max(0, (counts.get(rel) ?? 1) - 1));
      }
    }
  }
  const active = [...counts.entries()].filter(([, n]) => n > 0).map(([f]) => f);
  if (active.length) return active;
  if (lastStarted) return [lastStarted];
  return fallbackFiles;
}

export function runNodeTests(patterns, { timeoutMs = 600_000, cwd = process.cwd() } = {}) {
  const files = [];
  for (const pat of patterns) {
    const matched = /[*?[\]{}]/.test(pat) ? globSync(pat, { cwd }).sort() : [pat];
    for (const f of matched) if (!files.includes(f)) files.push(f);
  }
  if (!files.length) return Promise.resolve(0);
  const trackPath = join(tmpdir(), `raysynapse-test-track-${process.pid}-${Date.now()}.log`);
  const selfUrl = pathToFileURL(fileURLToPath(import.meta.url)).href;
  const args = [
    '--test',
    '--test-force-exit',
    '--test-reporter=spec',
    '--test-reporter-destination=stdout',
    `--test-reporter=${selfUrl}`,
    `--test-reporter-destination=${trackPath}`,
    ...files,
  ];
  return new Promise((done) => {
    const child = spawn(process.execPath, args, {
      cwd,
      stdio: 'inherit',
      detached: process.platform !== 'win32',
    });
    let timedOut = false;
    const timer = setTimeout(() => {
      timedOut = true;
      const active = stillRunningFiles(trackPath, files);
      console.error(`\nnode --test timed out after ${timeoutMs} ms; still running: ${active.join(', ')}`);
      killTree(child.pid);
    }, timeoutMs);
    const finish = (code) => {
      clearTimeout(timer);
      try { rmSync(trackPath, { force: true }); } catch { /* ignore */ }
      done(timedOut ? 1 : (code ?? 1));
    };
    child.once('error', (err) => {
      console.error(err);
      finish(1);
    });
    child.once('close', (code) => finish(code));
  });
}

const isMain = process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const argv = process.argv.slice(2);
  let timeoutMs = 600_000;
  const patterns = [];
  for (let i = 0; i < argv.length; ++i) {
    if (argv[i] === '--timeout' && argv[i + 1]) {
      timeoutMs = Number(argv[++i]);
    } else {
      patterns.push(argv[i]);
    }
  }
  process.exitCode = await runNodeTests(patterns, { timeoutMs });
}
