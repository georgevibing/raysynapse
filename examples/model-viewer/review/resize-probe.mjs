// Prepare an isolated copy of the viewer host for a manual recovery test.
// The ordinary viewer, engine and WebAssembly interface have no fault switch.
import { cpSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';

const host = resolve(import.meta.dirname, '..');
const destination = process.argv[2];
if (!destination || destination === '--help') {
  console.log('node examples/model-viewer/review/resize-probe.mjs NEW_HOST_DIRECTORY');
  if (!destination) process.exitCode = 1;
} else {
  const marker = 'pipeline->resize(next.extent.width, next.extent.height);';
  const failure = 'if (next.extent.width == 1184) throw std::runtime_error("Resize probe 1184");';
  const source = readFileSync(join(host, 'viewer.hpp'), 'utf8');
  if (source.split(marker).length !== 2) throw Error('Review the resize site before preparing this probe');
  mkdirSync(dirname(destination), { recursive: true });
  mkdirSync(destination);
  cpSync(host, destination, { recursive: true, errorOnExist: true, force: false });
  writeFileSync(join(destination, 'viewer.hpp'), source.replace(marker, failure + '\n                ' + marker));
  console.log('Probe copy only. Configure with -DRAYSYNAPSE_ROOT=' + resolve(host, '../..'));
}
