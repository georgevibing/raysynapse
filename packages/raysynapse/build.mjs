// SPDX-License-Identifier: MIT
// Assemble the npm package from the compiled module and the TypeScript source.
//   node packages/raysynapse/build.mjs [--native out/npm/native] [--out out/npm] [--no-pack]
//   node packages/raysynapse/build.mjs --api      Write api.d.ts, which shows every change of the API in review, and docs/typescript-api.md
// `make npm` compiles the module first. The result is out/npm/package, the folder that npm would
// install, and out/npm/raysynapse-<version>-npm.tgz, the file that a release publishes unchanged.
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { chmodSync, cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, relative, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';
import { defaultBasisCacheDir } from '../../raysynapse/assets/basis.mjs';
import { names } from '../../packaging/names.mjs';
import { licences } from '../../packaging/release.mjs';
import { writeGuides } from './docs.mjs';
import { generate } from './generate.mjs';
import { bundleImporter } from './importer/bundle.mjs';

const here = import.meta.dirname, root = resolve(here, '../..');
export const version = JSON.parse(readFileSync(join(root, 'package.json'), 'utf8')).version;

export function manifest() {
  const { private: _, devDependencies: __, scripts: ___, ...own } = JSON.parse(readFileSync(join(here, 'package.json'), 'utf8'));
  return { ...own, version };
}

const run = (command, args, options = {}) => {
  const done = spawnSync(command, args, { cwd: root, encoding: 'utf8', ...options });
  if (done.error || done.status !== 0) throw Error(`${command} ${args[0] ?? ''} failed\n${done.error?.message ?? done.stdout + done.stderr}`);
  return done.stdout;
};

export const compile = (dist) => run(process.execPath, [join(root, 'node_modules/typescript/lib/tsc.js'), '-p', here, '--outDir', dist]);

/** The type files that index.d.ts, sound.d.ts, input.d.ts, save.d.ts, navigation.d.ts, physics.d.ts, animation.d.ts and particles.d.ts lead to. */
export function publicTypes(dist) {
  const reached = [], reach = (file) => {
    if (reached.includes(file)) return;
    reached.push(file);
    const text = readFileSync(join(dist, file), 'utf8');
    // Device in types.d.ts asks for the type and does without it.
    const code = text.replace(/\/\*[\s\S]*?\*\/|\/\/.*/g, '').replace(/export type Device =[\s\S]*?: unknown;/, '');
    if (/\bGPU[A-Z]\w+\b/.test(code)) throw Error(`${file} names a WebGPU type. TypeScript before version 6 does not know those`);
    for (const [, other] of text.matchAll(/(?:from|import\()\s*['"]\.\/([\w.-]+)\.js['"]/g)) reach(other + '.d.ts');
  };
  reach('index.d.ts');
  reach('sound.d.ts'); // raysynapse/sound
  reach('input.d.ts'); // raysynapse/input
  reach('save.d.ts'); // raysynapse/save
  reach('navigation.d.ts'); // raysynapse/navigation
  reach('physics.d.ts'); // raysynapse/physics
  reach('animation.d.ts'); // raysynapse/animation
  reach('particles.d.ts'); // raysynapse/particles
  return reached;
}

/** Every public type in one text, for api.d.ts. The options are in the generated files already. */
export const api = (dist) => ['// Every public type of the package except the options, which are in src/options.gen.ts, src/sound.gen.ts, src/input.gen.ts, src/navigation.gen.ts, src/physics.gen.ts, src/animation.gen.ts and src/particles.gen.ts.\n// Update it with: node packages/raysynapse/build.mjs --api\n',
  ...publicTypes(dist).filter((file) => !file.endsWith('.gen.d.ts')).sort().map((file) => `// ${file}\n` + readFileSync(join(dist, file), 'utf8').replaceAll('\r\n', '\n'))].join('\n');

/** CMake downloads Jolt Physics, or has a copy of it from FETCHCONTENT_SOURCE_DIR_JOLT. */
function physicsLicence(native) {
  const own = readFileSync(join(native, 'CMakeCache.txt'), 'utf8').match(/^FETCHCONTENT_SOURCE_DIR_JOLT:\w+=(.+)$/m)?.[1]?.trim();
  return readFileSync(join(own || join(native, '_deps/jolt-src'), 'LICENSE'));
}

/** The licence of everything in the package: the WebAssembly module, and the npm packages that the importer bundle holds. */
function writeLicences(folder, native, { outputs }) {
  const files = new Map(licences(native, (file) => readFileSync(join(root, file))).map(({ name, data }) => [name, data]));
  const apache = readFileSync(join(defaultBasisCacheDir(), 'LICENSE'));
  files.set('basis-universal-license.txt', apache);
  const readers = join(root, 'packages/readers/licenses');
  for (const file of readdirSync(readers)) files.set(file, readFileSync(join(readers, file)));
  files.set('sound-readers-license.txt', readFileSync(join(root, 'raysynapse/sound/third-party/LICENSE.txt')));
  files.set('speech-credits.txt', readFileSync(join(root, 'raysynapse/sound/third-party/speech.txt')));
  files.set('navigation-license.txt', readFileSync(join(root, 'raysynapse/navigation/recast/License.txt')));
  files.set('physics-license.txt', physicsLicence(native));
  files.set('contact-shadows-license.txt', readFileSync(join(root, 'raysynapse/device/third-party/LICENSE.txt')));
  files.set('upscaling-license.txt', readFileSync(join(root, 'raysynapse/device/upscaling/NOTICE.txt')));
  const used = Object.values(outputs).flatMap((output) => Object.entries(output.inputs)).filter(([, { bytesInOutput }]) => bytesInOutput).map(([file]) => file);
  for (const file of new Set(used)) {
    const [, at, name] = file.match(/^(.*node_modules\/((?:@[^/]+\/)?[^/]+))\//) ?? [];
    const target = name && name.replace('@', '').replace('/', '-') + '-license.txt';
    if (!name || files.has(target)) continue;
    const own = readdirSync(resolve(root, at)).find((entry) => /^licen[cs]e/i.test(entry)), { license } = JSON.parse(readFileSync(resolve(root, at, 'package.json'), 'utf8'));
    if (own) files.set(target, readFileSync(resolve(root, at, own)));
    else if (license === 'Apache-2.0') files.set(target, Buffer.concat([Buffer.from(`${name} is under the Apache License 2.0.\n\n`), apache]));
    else throw Error(`${name} has no licence file. Add its licence text before it can be in the package`);
  }
  mkdirSync(folder, { recursive: true });
  for (const [name, data] of files) writeFileSync(join(folder, name), data);
}

/** The same types as a page for the site. */
export function apiPage(dist) {
  const text = (file) => readFileSync(join(dist, file), 'utf8').replaceAll('\r\n', '\n').replace(/^import .*;\n/gm, '').replace(/^export (?:type )?[{*][^;]*;\n/gm, '').replace(/^ +#private;\n/gm, '').replace(/^ +private constructor\(\);\n/gm, '').trim();
  const parts = [
    ['Renderer', 'renderer.d.ts'], ['Check for WebGPU', 'support.d.ts'], ['Models, copies and lamps', 'objects.d.ts'], ['Faces, speech and swinging parts', 'living.d.ts'], ['Fire, terrain and levels', 'scenery.d.ts'], ['Camera', 'camera.d.ts'], ['Follow, blend, cut and film', 'cameras.d.ts'], ['Sky', 'sky.d.ts'], ['Pictures', 'images.d.ts'], ['Shapes over the scene', 'debug.d.ts'], ['What the other parts draw there', 'sheet.d.ts'], ['Where the time of a frame goes', 'profiler.d.ts'],
    ['Vectors and rotations', 'math.d.ts'], ['Errors', 'errors.d.ts'], ['Places', 'pose.d.ts'], ['Pictures for your own surface shaders', 'surfaces.d.ts'], ['Shared types', 'types.d.ts'], ['Reset options', 'options.d.ts'], ['Options and state', 'options.gen.d.ts'],
    ['Sound, from raysynapse/sound', 'sound.d.ts'], ['Sound options and state', 'sound.gen.d.ts'],
    ['Input, from raysynapse/input', 'input.d.ts'], ['Input settings, controls and devices', 'input.gen.d.ts'],
    ['Saves and settings, from raysynapse/save', 'save.d.ts'],
    ['Pathfinding, from raysynapse/navigation', 'navigation.d.ts'], ['Air, water and flocks', 'volume.d.ts'], ['Pathfinding options and state', 'navigation.gen.d.ts'],
    ['Physics, from raysynapse/physics', 'physics.d.ts'], ['Physics options and state', 'physics.gen.d.ts'],
    ['Animation, from raysynapse/animation', 'animation.d.ts'], ['The parts of an animation graph', 'animation.gen.d.ts'],
    ['Particles, from raysynapse/particles', 'particles.d.ts'], ['Particle settings', 'particles.gen.d.ts'],
  ];
  const missing = publicTypes(dist).filter((file) => file !== 'index.d.ts' && !parts.some(([, name]) => name === file));
  if (missing.length) throw Error(`Give ${missing} a title in apiPage, packages/raysynapse/build.mjs`);
  return ['# TypeScript API', '<!-- Generated by node packages/raysynapse/build.mjs --api. Do not edit. -->',
    'Every type of the [`raysynapse` package](typescript.md), as your editor shows it. The options come from the C++ headers with their comments, so a name like `Quality::lobes` in a comment is `lobes` of `Quality` here.',
    ...parts.map(([title, file]) => `## ${title}\n\n\`\`\`ts\n${text(file)}\n\`\`\``)].join('\n\n') + '\n';
}

/** What `npx raysynapse shaders` needs: the shaders of the engine that a surface is compiled into, how, and the scripts for it. */
function writeCompiler(folder, built, base) {
  const recipes = readFileSync(join(built, 'shader-recipes.txt'), 'utf8').replaceAll('\r\n', '\n'), names = readFileSync(join(built, 'shader-names.json'));
  // Every source that a program starts from, and what it includes. Only the game has host-material.slang.
  const sources = new Set(), sum = createHash('sha256'), add = (file) => {
    if (sources.has(file)) return;
    sources.add(file);
    const text = readFileSync(join(root, file), 'utf8').replaceAll('\r\n', '\n');
    for (const [, name] of text.matchAll(/^[ \t]*#[ \t]*include[ \t]*"([^"]+)"/gm)) {
      const near = [join(root, dirname(file), name), join(root, name)].find((path) => existsSync(path));
      if (near) add(relative(root, near).replaceAll('\\', '/'));
      else if (name !== 'host-material.slang') throw Error(`${file} includes ${name}, which is not there`);
    }
    sum.update(file + '\n' + text);
    mkdirSync(dirname(join(folder, file)), { recursive: true });
    writeFileSync(join(folder, file), text);
  };
  for (const line of recipes.split('\n').filter(Boolean)) { const [, , source, entry] = line.split('|'); if (entry) add(source); }
  // A compiled surface shares its lines with base.json, so both have to come from the same build.
  const text = readFileSync(base, 'utf8'), id = sum.update(recipes).update(names).update(text).digest('hex').slice(0, 16);
  writeFileSync(base, JSON.stringify({ ...JSON.parse(text), id }));
  writeFileSync(join(folder, 'recipes.txt'), recipes);
  writeFileSync(join(folder, 'names.json'), names);
  writeFileSync(join(folder, 'about.json'), JSON.stringify({ version, id }) + '\n');
  for (const file of ['tools/toolchain.mjs', 'raysynapse/device/plain-loops.mjs', 'packages/raysynapse/pack-shaders.mjs']) cpSync(join(root, file), join(folder, file.split('/').at(-1)));
}

const modules = ['raysynapse', 'raysynapse-sound', 'raysynapse-input', 'raysynapse-save', 'raysynapse-navigation', 'raysynapse-physics', 'raysynapse-animation', 'raysynapse-particles'].flatMap((name) => [name + '.js', name + '.wasm']);

export async function assemble({ native = join(root, 'out/npm/native'), out = join(root, 'out/npm'), pack = true } = {}) {
  const built = join(native, 'package'), folder = join(out, 'package'), dist = join(folder, 'dist');
  for (const file of [...modules, 'shaders/base.json', 'shader-recipes.txt', 'shader-names.json'])
    if (!existsSync(join(built, file))) throw Error(`${join(built, file)} is missing. Run make npm, which compiles it first`);
  for (const [file, text] of Object.entries(generate()))
    if (readFileSync(join(root, file), 'utf8').replaceAll('\r\n', '\n') !== text) throw Error(`${file} is old. Run node packages/raysynapse/generate.mjs, review the change and compile again`);

  rmSync(folder, { recursive: true, force: true });
  mkdirSync(dist, { recursive: true });
  compile(dist);
  const bundled = await bundleImporter(dist);
  for (const file of ['raysynapse.d.ts', 'device-support.d.ts', 'gltf.d.ts', 'pictures.d.ts']) cpSync(join(here, 'src', file), join(dist, file));
  cpSync(join(root, 'examples/starter/template/host/web/support.js'), join(dist, 'device-support.js'));
  if (!readFileSync(join(built, 'raysynapse.wasm')).includes('N10raysynapse5stage4FullE\0'))
    throw Error('raysynapse::stage::Full has a new name. Change it in src/native.ts too, or a full scene no longer reports the code "budget"');
  for (const file of [...modules, 'shaders']) cpSync(join(built, file), join(dist, file), { recursive: true });
  for (const file of ['README.md', 'NOTICES.md', 'AGENTS.md', 'cli', 'template']) cpSync(join(here, file), join(folder, file), { recursive: true });
  writeCompiler(join(folder, 'cli/slang'), built, join(dist, 'shaders/base.json'));
  mkdirSync(join(folder, 'template/public'));
  cpSync(join(root, 'examples/starter/template/models/robot.glb'), join(folder, 'template/public/robot.glb'));
  cpSync(join(root, 'LICENSE'), join(folder, 'LICENSE'));
  writeLicences(join(folder, 'licenses'), native, bundled);
  writeFileSync(join(folder, 'package.json'), JSON.stringify(manifest(), null, 2) + '\n');

  writeGuides(dist, join(folder, 'docs'));

  // Ship the types that a caller can reach, and no others.
  const reached = publicTypes(dist);
  for (const file of readdirSync(dist)) if (file.endsWith('.d.ts') && !reached.includes(file)) rmSync(join(dist, file));

  // Every shader group that the script can ask for is there, and no other.
  const asked = [...readFileSync(join(dist, 'shaders.js'), 'utf8').matchAll(/'\.\/shaders\/([\w-]+\.json)'/g)].map((m) => m[1]).sort();
  const shipped = readdirSync(join(dist, 'shaders')).sort();
  if (String(asked) !== String(shipped)) throw Error(`src/shaders.ts asks for ${asked}\nbut native/CMakeLists.txt makes ${shipped}`);
  // The same bytes on every computer. Emscripten ends the lines of its scripts with two bytes on Windows, and
  // on Linux its modules are marked as programs.
  for (const entry of readdirSync(folder, { recursive: true, withFileTypes: true })) {
    if (!entry.isFile()) continue;
    const file = join(entry.parentPath, entry.name);
    if (/^raysynapse.*\.js$/.test(entry.name)) writeFileSync(file, readFileSync(file, 'utf8').replaceAll('\r\n', '\n'));
    chmodSync(file, 0o644);
  }
  if (!pack) return { folder };
  // npm is a script on Windows, so it runs through the shell. The command has no outside text.
  const [made] = JSON.parse(run('npm pack --json --ignore-scripts --pack-destination ..', [], { cwd: folder, shell: true }));
  const archive = join(out, names(version).npm);
  rmSync(archive, { force: true });
  renameSync(join(out, made.filename), archive);
  return { folder, archive, size: made.size, unpacked: made.unpackedSize, files: made.files.map((file) => file.path) };
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    const { values } = parseArgs({ options: { native: { type: 'string' }, out: { type: 'string' }, 'no-pack': { type: 'boolean' }, api: { type: 'boolean' } } });
    if (values.api) {
      const dist = mkdtempSync(join(tmpdir(), 'raysynapse-api-'));
      try {
        compile(dist);
        writeFileSync(join(here, 'api.d.ts'), api(dist));
        writeFileSync(join(root, 'docs/typescript-api.md'), apiPage(dist));
      } finally {
        rmSync(dist, { recursive: true, force: true });
      }
      console.log('Wrote packages/raysynapse/api.d.ts and docs/typescript-api.md');
      process.exit();
    }
    const made = await assemble({ ...(values.native && { native: resolve(values.native) }), ...(values.out && { out: resolve(values.out) }), pack: !values['no-pack'] });
    console.log(made.archive ? `${made.archive}\n${made.files.length} files, ${(made.size / 1e6).toFixed(2)} MB packed, ${(made.unpacked / 1e6).toFixed(1)} MB unpacked` : made.folder);
  } catch (error) {
    console.error(error.message);
    process.exit(1);
  }
}
