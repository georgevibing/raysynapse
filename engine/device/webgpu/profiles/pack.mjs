// SPDX-License-Identifier: MIT
// node pack.mjs <inputs.txt> <folder> writes shaders.json, the programs staged by one profile. As in the
// preloaded folder of a player, the last file of a name wins. The upscaling group stays a separate download.
import {copyFileSync, mkdirSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {basename, join} from 'node:path';

const [list, folder, extra] = process.argv.slice(2);
if (!list || !folder || extra) throw Error('Use node pack.mjs <inputs.txt> <folder>');
const inputs = readFileSync(list, 'utf8').split(/\r?\n/).filter(Boolean);
const files = {};
// Marker files beside a host material tell the renderer what its shader does, such as
// material-<name>-behind.txt.
for (const file of inputs.filter(name => /\.wgsl$|^material-.+\.txt$/.test(basename(name)))) files[basename(file)] = readFileSync(file, 'utf8');
if (!Object.keys(files).length) throw Error('No programs staged in ' + list);
const group = inputs.find(name => basename(name) === 'shaders.json');
rmSync(join(folder, 'upscaling'), {recursive: true, force: true});
if (group) {
  mkdirSync(join(folder, 'upscaling'), {recursive: true});
  copyFileSync(group, join(folder, 'upscaling', 'shaders.json'));
}
writeFileSync(join(folder, 'shaders.json'), JSON.stringify(files) + '\n');
