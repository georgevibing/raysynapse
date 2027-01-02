// SPDX-License-Identifier: MIT
// Bundle the model importer of the engine for a browser. The engine files stay as they are: this
// puts node.js and its neighbours in place of the Node modules they import.
import { build } from 'esbuild';
import { copyFileSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join, resolve, sep } from 'node:path';
import { defaultBasisCacheDir, ensureBasisTranscoder } from '../../../raysynapse/assets/basis.mjs';

const here = import.meta.dirname, root = resolve(here, '../../..');
const replaced = {
  pngjs: 'png.js', mikktspace: 'mikktspace.js', draco3dgltf: 'draco.js',
  meshoptimizer: 'meshoptimizer.js', '@gltf-transform/core': 'gltf-core.js', '@gltf-transform/functions': 'gltf-functions.js',
  ...Object.fromEntries(['ndarray', 'ndarray-ops', 'ndarray-pixels', 'ndarray-lanczos'].map((name) => [name, 'unused.js'])),
  ...Object.fromEntries(['fs', 'path', 'os', 'url', 'util', 'crypto', 'module', 'vm', 'assert', 'assert/strict', 'zlib', 'stream'].flatMap((name) => [[name, 'node.js'], ['node:' + name, 'node.js']])),
};

const standIns = new Set(Object.values(replaced));

/** Dynamic imports hide a missing name until a model needs it, so compare what the engine asks a library for with what its stand-in gives. */
function checkNames(files) {
  for (const name of ['@gltf-transform/functions', 'meshoptimizer']) {
    const given = readFileSync(join(here, replaced[name]), 'utf8').matchAll(/export (?:async )?(?:function (\w+)|\{([^}]*)\})/g);
    const has = new Set([...given].flatMap(([, one, list]) => one ?? list.split(',').map((part) => part.trim())));
    const at = name.replace('/', '\\/');
    for (const file of files) {
      const text = readFileSync(resolve(file), 'utf8');
      const asked = [...text.matchAll(RegExp(`\\{([^{}]*)\\}\\s*(?:from|=\\s*(?:\\(\\s*)?await import\\()\\s*['"]${at}['"]`, 'g'))];
      for (const word of asked.flatMap(([, list]) => list.split(',').map((part) => part.trim().split(/\s*(?::| as )\s*/)[0])).filter(Boolean))
        if (!has.has(word)) throw Error(`${file} uses ${word} of ${name}. Add it to packages/raysynapse/importer/${replaced[name]}`);
    }
  }
}

const library = (file) => file.startsWith(join(root, 'raysynapse') + sep);

export async function bundleImporter(dist) {
  await ensureBasisTranscoder(); // Downloads and checks the pinned files once.
  const basis = defaultBasisCacheDir();
  // The importer, the sky reader, and the decoders that only some files need. Each is one file,
  // because bundlers cannot split a worker.
  const make = (entryPoints, inject, swaps) => build({
    entryPoints, inject, outdir: dist, bundle: true, format: 'esm', platform: 'browser', target: 'es2023', minify: true, metafile: true,
    legalComments: 'none', logLevel: 'silent', nodePaths: [join(root, 'node_modules')],
    define: { 'globalThis.process': 'undefined', __filename: 'undefined', __dirname: 'undefined' }, // The decoders look for Node.
    // Bundlers put a worker into one plain script by default, which cannot wait at its top level.
    supported: { 'top-level-await': false },
    plugins: [{
      name: 'browser',
      setup(bundle) {
        bundle.onResolve({ filter: /.*/ }, ({ path, importer }) => {
          if (path === './mikktspace_module_bg.wasm' && importer.endsWith('mikktspace_module_bg.js')) return { path: join(here, 'mikktspace-wasm.js') };
          if (path === 'basis_transcoder') return { path: join(basis, 'basis_transcoder.js') };
          if (path === './sync-inflate' && importer.includes('pngjs')) return { path: join(here, 'sync-inflate.cjs') };
          if (path === './wasm.mjs' && /[\\/]readers[\\/]index\.mjs$/.test(importer)) return { path: join(here, 'readers.js') };
          if (path === './usd.mjs' && /[\\/]readers[\\/]index\.mjs$/.test(importer)) return { path: join(here, 'usd.js') };
          if (path === './clusters.mjs' && importer.startsWith(join(root, 'raysynapse'))) return { path: join(here, 'clusters.js') };
          if (path === './basis.mjs' && importer.startsWith(join(root, 'raysynapse'))) return { path: join(here, 'basis.js') };
          // esbuild marks a file as a module only when it finds the path itself, and the first import decides.
          // So a replacement comes from here for its neighbours too, and two builds give the same bytes.
          if (path.startsWith('./') && importer.startsWith(here) && standIns.has(path.slice(2))) return { path: join(here, path) };
          const file = Object.hasOwn(swaps, path) ? swaps[path] : null;
          // A replacement imports the package that it stands for.
          if (!file || (importer === join(here, file) && !path.startsWith('node:'))) return undefined;
          return { path: join(here, file) };
        });
        // The command line at the end of a tool.
        bundle.onLoad({ filter: /\.mjs$/ }, ({ path }) => library(path) ? { contents: readFileSync(path, 'utf8').replace('if (process.argv[1] &&', 'if (false &&') } : undefined);
        // Bundlers warn about the way this asks old versions of Node for TextDecoder.
        bundle.onLoad({ filter: /mikktspace_module_bg\.js$/ }, ({ path }) => ({ contents: readFileSync(path, 'utf8').replace(/typeof TextDecoder === 'undefined' \? .* : TextDecoder/, 'TextDecoder') }));
        bundle.onLoad({ filter: /basis_transcoder\.js$/ }, ({ path }) => ({ contents: readFileSync(path, 'utf8') + '\nexport default BASIS;\n' }));
      },
    }],
  });
  const parts = [
    await make({ gltf: join(here, 'gltf.js'), pictures: join(here, 'pictures.js'), 'codecs/usd': join(root, 'packages/readers/usd.mjs') }, [join(here, 'globals.js')], replaced),
    await make({ 'codecs/draco_decoder': 'draco3dgltf/draco_decoder_gltf_nodejs.js', 'codecs/basis_transcoder': 'basis_transcoder' }, [], { fs: 'unused.js', path: 'unused.js', 'node:fs': 'unused.js' }),
  ];
  const result = { metafile: { inputs: Object.assign({}, ...parts.map((part) => part.metafile.inputs)), outputs: Object.assign({}, ...parts.map((part) => part.metafile.outputs)) } };
  const left = Object.keys(result.metafile.inputs).filter((file) => /node_modules\/(sharp|@img)\//.test(file));
  if (left.length) throw Error('The importer bundle holds Node code: ' + left);
  checkNames(Object.keys(result.metafile.inputs).filter((file) => file.endsWith('.mjs') && library(resolve(file))));
  const built = ['gltf.js', 'pictures.js', 'codecs/usd.js', 'codecs/draco_decoder.js'].map((name) => readFileSync(join(dist, name), 'utf8').match(/new Function\b|\beval\(/)).find(Boolean);
  if (built) throw Error(`The importer bundle builds code from text (${built[0]}), which a strict content security policy blocks`);
  // Minifying drops the comments that keep other bundlers from resolving an address at build time.
  const importer = join(dist, 'gltf.js'), text = readFileSync(importer, 'utf8'), dynamic = text.match(/\bimport\([\w$]+\)/g) ?? [];
  if (dynamic.length !== 1) throw Error(`The importer bundle has ${dynamic.length} imports of an address, not the one of codec.js`);
  writeFileSync(importer, text.replace(dynamic[0], () => dynamic[0].replace('(', '(/* @vite-ignore *//* webpackIgnore: true *//* turbopackIgnore: true */')));
  copyFileSync(join(here, 'gltf-worker.js'), join(dist, 'gltf-worker.js'));

  const codecs = join(dist, 'codecs');
  mkdirSync(codecs, { recursive: true });
  copyFileSync(join(basis, 'basis_transcoder.wasm'), join(codecs, 'basis_transcoder.wasm'));
  copyFileSync(join(root, 'node_modules/draco3dgltf/draco_decoder_gltf.wasm'), join(codecs, 'draco_decoder.wasm'));
  copyFileSync(createRequire(join(root, 'package.json')).resolve('mikktspace/dist/module/mikktspace_module_bg.wasm'), join(codecs, 'tangents.wasm'));
  for (const name of ['scene.wasm', 'sky.wasm']) copyFileSync(join(root, 'packages/readers', name), join(codecs, name));
  return result.metafile;
}
