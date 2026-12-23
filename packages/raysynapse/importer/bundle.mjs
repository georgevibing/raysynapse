// SPDX-License-Identifier: MIT
// Bundle the model importer of the engine for a browser. The engine files stay as they are: this
// puts node.js and its neighbours in place of the Node modules they import.
import { build } from 'esbuild';
import { copyFileSync, mkdirSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { defaultBasisCacheDir, ensureBasisTranscoder } from '../../../engine/assets/basis.mjs';

const here = import.meta.dirname, root = resolve(here, '../../..');
const swaps = {
  pngjs: 'png.js', mikktspace: 'mikktspace.js', draco3dgltf: 'draco.js',
  '@gltf-transform/core': 'gltf-core.js', '@gltf-transform/functions': 'gltf-functions.js',
  ...Object.fromEntries(['ndarray', 'ndarray-ops', 'ndarray-pixels', 'ndarray-lanczos'].map((name) => [name, 'unused.js'])),
  ...Object.fromEntries(['fs', 'path', 'os', 'url', 'util', 'crypto', 'module', 'vm', 'assert', 'assert/strict', 'zlib', 'stream'].flatMap((name) => [[name, 'node.js'], ['node:' + name, 'node.js']])),
};

export async function bundleImporter(dist) {
  await ensureBasisTranscoder(); // Downloads and checks the pinned files once.
  const basis = defaultBasisCacheDir();
  const result = await build({
    entryPoints: [join(here, 'gltf.js'), join(here, 'pictures.js')],
    outdir: dist, bundle: true, format: 'esm', platform: 'browser', target: 'es2023', minify: true, metafile: true,
    legalComments: 'none', logLevel: 'silent', nodePaths: [join(root, 'node_modules')],
    loader: { '.wasm': 'binary' },
    define: { 'globalThis.process': 'undefined', __filename: 'undefined', __dirname: 'undefined' }, // The decoders look for Node.
    inject: [join(here, 'globals.js')],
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
          if (path === './basis.mjs' && importer.startsWith(join(root, 'engine'))) return { path: join(here, 'basis.js') };
          const file = Object.hasOwn(swaps, path) ? swaps[path] : null;
          // A replacement imports the package that it stands for.
          if (!file || (importer === join(here, file) && !path.startsWith('node:'))) return undefined;
          return { path: join(here, file) };
        });
        // The command line at the end of a tool.
        bundle.onLoad({ filter: /[\\/]engine[\\/].*\.mjs$/ }, ({ path }) => ({ contents: readFileSync(path, 'utf8').replace('if (process.argv[1] &&', 'if (false &&') }));
        // Bundlers warn about the way this asks old versions of Node for TextDecoder.
        bundle.onLoad({ filter: /mikktspace_module_bg\.js$/ }, ({ path }) => ({ contents: readFileSync(path, 'utf8').replace(/typeof TextDecoder === 'undefined' \? .* : TextDecoder/, 'TextDecoder') }));
        bundle.onLoad({ filter: /basis_transcoder\.js$/ }, ({ path }) => ({ contents: readFileSync(path, 'utf8') + '\nexport default BASIS;\n' }));
      },
    }],
  });
  const left = Object.keys(result.metafile.inputs).filter((file) => /node_modules\/(sharp|@img)\//.test(file));
  if (left.length) throw Error('The importer bundle holds Node code: ' + left);
  const built = ['gltf.js', 'pictures.js'].map((name) => readFileSync(join(dist, name), 'utf8').match(/new Function\b|\beval\(/)).find(Boolean);
  if (built) throw Error(`The importer bundle builds code from text (${built[0]}), which a strict content security policy blocks`);
  copyFileSync(join(here, 'gltf-worker.js'), join(dist, 'gltf-worker.js'));

  const codecs = join(dist, 'codecs');
  mkdirSync(codecs, { recursive: true });
  copyFileSync(join(basis, 'basis_transcoder.wasm'), join(codecs, 'basis_transcoder.wasm'));
  copyFileSync(join(root, 'node_modules/draco3dgltf/draco_decoder_gltf.wasm'), join(codecs, 'draco_decoder.wasm'));
  for (const name of ['scene.wasm', 'sky.wasm']) copyFileSync(join(root, 'packages/readers', name), join(codecs, name));
  return result.metafile;
}
