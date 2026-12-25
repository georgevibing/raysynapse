// Build this example against the package of this checkout. `make typescript-web` runs it.
//   node examples/typescript/build.mjs [--package out/npm/package] [--out out/typescript/player]
import { cpSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { parseArgs } from 'node:util';
import { build } from 'esbuild';

const here = import.meta.dirname, root = resolve(here, '../..');
const { values } = parseArgs({ options: { package: { type: 'string', default: 'out/npm/package' }, out: { type: 'string', default: 'out/typescript/player' } } });
const library = resolve(values.package), out = resolve(values.out);
if (!existsSync(join(library, 'dist/index.js'))) {
  console.error(`${library} has no package. Run make npm first`);
  process.exit(1);
}
// The package is served as it is. A bundler such as Vite does this step in a project of your own.
const files = join(out, 'raysynapse');
rmSync(files, { recursive: true, force: true });
mkdirSync(out, { recursive: true });
cpSync(join(library, 'dist'), files, { recursive: true });
await build({
  entryPoints: [join(here, 'main.ts')], outfile: join(out, 'main.js'), bundle: true, format: 'esm', target: 'es2023', sourcemap: true, logLevel: 'warning',
  plugins: [{ name: 'raysynapse', setup: ({ onResolve }) => onResolve({ filter: /^raysynapse(\/sound)?$/ }, ({ path }) => ({ path: path === 'raysynapse' ? './raysynapse/index.js' : './raysynapse/sound.js', external: true })) }],
});
writeFileSync(join(out, 'index.html'), readFileSync(join(here, 'index.html'), 'utf8').replace('./main.ts', './main.js'));
cpSync(join(root, 'examples/starter/template/models/robot.glb'), join(out, 'robot.glb'));
cpSync(join(root, 'examples/starter/template/sounds'), join(out, 'sounds'), { recursive: true });
console.log(join(out, 'index.html'));
