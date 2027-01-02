// What the shadows of lamps and virtual geometry cost in the browser of this computer, in one run and one file.
//   node examples/kit-check/laptop.mjs [--prepare]
// Builds the browser player and makes three scenes. After a quick look whether everything works it lets the computer cool
// down and then times both in Chromium without a window. The numbers go to out/laptop/times.txt. --prepare stops before
// the quick look, and a second run starts there.
// Takes the packages, Slang and Chromium that it needs from the network, into this checkout.
import { spawn, spawnSync } from 'node:child_process';
import { appendFileSync, existsSync, mkdirSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { cpus, homedir, totalmem } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { commandSpec, createHost, findExecutable, parseCommandLine, planRun } from '../../tools/dev.mjs';

const root = resolve(import.meta.dirname, '../..'), out = 'out/laptop', file = `${out}/times.txt`, player = 'out/kit-check-web/player';
const PLAYWRIGHT = 'playwright-core@1.66.0'; // The version of .github/workflows/ci.yml.

// Paths can contain the name of a user, and the report is meant to be shared. Shortens these folders to `.` and `~`.
export const withoutPaths = (text, folders = [root, homedir()]) => folders.reduce((all, folder, i) =>
  [folder, folder.replaceAll('\\', '/')].reduce((t, f) => t.replaceAll(f, i ? '~' : '.'), all), text);

async function main(prepareOnly) {
  const host = createHost(), began = Date.now();
  await host.prepare({ download: true });
  const run = async (command) => {
    const { code } = await host.run(commandSpec(command, host));
    if (code !== 0) throw Error(`${command.slice(1, 3).join(' ')} failed with code ${code}. The first error above says why.`);
  };
  const tool = (name) => findExecutable(name, host) ?? (() => { throw Error(`${name} is not on PATH`); })();

  if (!existsSync(join(root, 'node_modules/meshoptimizer'))) await run([tool('pnpm'), 'install', '--frozen-lockfile']);
  try {
    createRequire(import.meta.url).resolve(host.env.PLAYWRIGHT_PATH || 'playwright');
  } catch {
    const folder = join(root, out, 'browser');
    host.env.PLAYWRIGHT_PATH = join(folder, 'node_modules/playwright-core');
    host.env.PLAYWRIGHT_BROWSERS_PATH = '0'; // Beside the package, so it goes when out/ does.
    if (!existsSync(join(folder, 'ready'))) {
      mkdirSync(folder, { recursive: true });
      await run([tool('npm'), '--prefix', folder, 'install', '--no-save', PLAYWRIGHT]);
      await run([host.execPath, join(host.env.PLAYWRIGHT_PATH, 'cli.js'), 'install', 'chromium']);
      writeFileSync(join(folder, 'ready'), '');
    }
  }
  const plan = planRun(parseCommandLine(['lamps', '--web']), host);
  for (const step of plan.steps) if (step.status === 'build') await run(step.command);
  for (const scene of ['town', 'scan', 'open']) {
    if (existsSync(join(root, out, scene, 'ready'))) continue;
    rmSync(join(root, out, scene), { recursive: true, force: true });
    await run([host.execPath, 'examples/kit-check/reference/dense-scene.mjs', `${out}/${scene}`, scene]);
    writeFileSync(join(root, out, scene, 'ready'), '');
  }
  if (prepareOnly) return;

  const mac = process.platform === 'darwin', ask = (...command) => spawnSync(command[0], command.slice(1), { cwd: root, encoding: 'utf8' }).stdout?.trim() ?? '';
  if (mac) spawn('caffeinate', ['-dims', '-w', String(process.pid)], { stdio: 'ignore' }).on('error', () => {}); // Keeps the computer awake until this process ends.
  const write = (text) => { process.stdout.write(text); appendFileSync(join(root, file), withoutPaths(text)); };
  writeFileSync(join(root, file), '');
  write(`RaySynapse ${ask('git', 'rev-parse', '--short=8', 'HEAD')}, ${new Date().toISOString().slice(0, 16)}Z\n` +
    `${mac ? `${ask('sysctl', '-n', 'hw.model')}, macOS ${ask('sw_vers', '-productVersion')}, ${ask('pmset', '-g', 'batt').split('\n')[0]}, ` : `${process.platform}, `}` +
    `${cpus()[0].model.trim()}, ${Math.round(totalmem() / 2 ** 30)} GB\n`);
  // The lines of a quick look only go to the file when it fails.
  const time = (title, args, kept = true) => new Promise((done, failed) => {
    let said = '';
    const say = kept ? write : (text) => { process.stdout.write(text); said += text; };
    say(`\n## ${title}\n`);
    const child = spawn(host.execPath, args, { cwd: root, env: host.env, windowsHide: true });
    let rest = ''; // Whole lines, so that no path is cut in two.
    for (const stream of [child.stdout, child.stderr]) stream.setEncoding('utf8').on('data', (text) => {
      const end = (rest += text).lastIndexOf('\n') + 1;
      say(rest.slice(0, end));
      rest = rest.slice(end);
    });
    child.on('error', failed).on('close', (code) => {
      say(rest);
      if (code === 0) return done();
      write(`${said}\n${title} failed with code ${code}.\n`);
      failed(Error(title));
    });
  });
  const lampTimes = ['examples/kit-check/check.mjs', '--lamps', '--cost', player];
  const town = (scene, ...more) => {
    const folder = `${out}/times-${[scene, ...more].join('')}`;
    rmSync(join(root, folder), { recursive: true, force: true });
    return ['examples/kit-check/reference/dense-web.mjs', player, `${out}/${scene}`, folder, '--time', '--flow', '--medium', ...more];
  };
  const built = Date.now() - began, minutes = (ms) => (ms / 60000).toFixed(1);
  try {
    // Report a broken setup first, before the long runs.
    await time('A quick look at the lamps', [...lampTimes, '--quick'], false);
    await time('A quick look at virtual geometry', town('open', '--quick'), false);
    if (built > 60000) {
      console.log('\nEverything works. Now five minutes of rest, so that the build does not count. Close other programs and leave the computer alone.');
      await new Promise((done) => setTimeout(done, 300000));
    }
    const start = Date.now();
    // A computer without a fan gets slower while it works, so the lamps come first and last, and each scene in both orders.
    const steps = [['Shadows of lamps, at the start', lampTimes],
      ...['town', 'scan', 'open'].flatMap((scene) => [[`Virtual geometry, ${scene}`, town(scene)], [`Virtual geometry, ${scene}, the other order`, town(scene, '--reverse')]]),
      ['Shadows of lamps, at the end', lampTimes]];
    for (const [title, args] of steps) await time(title, args).catch(() => { process.exitCode = 1; }); // The others still count.
    write(`\nPrepared in ${minutes(built)} minutes, measured in ${minutes(Date.now() - start)}.\n`);
  } catch {
    process.exitCode = 1;
  }
  console.log(`\nThe numbers are in ${file}. Please send that file back${process.exitCode ? ', it says what failed' : ''}.`);
}

if (process.argv[1] && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url))) {
  const [flag, ...more] = process.argv.slice(2);
  if (more.length || (flag && flag !== '--prepare')) throw Error('Usage: node examples/kit-check/laptop.mjs [--prepare]');
  await main(flag === '--prepare').catch((error) => { console.error(`\n${error.message}\n${[error.hint].flat().filter(Boolean).join('\n')}`); process.exitCode = 1; });
}
