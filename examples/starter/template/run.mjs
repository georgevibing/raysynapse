// Build and start this game.
//   node run.mjs          Windows
//   node run.mjs --web    Browser, on any system
//   node run.mjs --help   All options
import { existsSync, readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const folder = import.meta.dirname;
const { root } = JSON.parse(readFileSync(resolve(folder, 'raysynapse.json'), 'utf8'));
const tool = resolve(folder, root, 'examples/starter/run.mjs');
if (existsSync(tool)) {
  const { main } = await import(pathToFileURL(tool));
  process.exitCode = await main(folder, process.argv.slice(2));
} else {
  console.error(`No RaySynapse checkout at ${resolve(folder, root)}. Correct "root" in raysynapse.json.`);
  process.exitCode = 1;
}
