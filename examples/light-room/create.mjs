// SPDX-License-Identifier: MIT
// The same starter host and importer as ./dev new, with a different game and level.
import { copyFileSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { createProject } from '../starter/create.mjs';

const [destination, ...extra] = process.argv.slice(2);
if (!destination || extra.length)
  throw Error('Use node examples/light-room/create.mjs <empty directory outside the checkout>');
const { folder } = createProject(destination);
// The starter already defers the grid until all materials and occlusion variants are registered.
const build = join(folder, 'CMakeLists.txt');
writeFileSync(build, readFileSync(build, 'utf8').replace(/^(raysynapse_stage_material\(game [^)]*)\)/gm, '$1 OCCLUSION)') +
  '\nraysynapse_stage_ambient_occlusion(game)\n');
const settings = join(folder, 'game.json');
const game = JSON.parse(readFileSync(settings, 'utf8'));
game.level = 'room.glb';
game.scene.sky = game.scene.sun.light = [0, 0, 0];
game.player.size = 1;
game.text = [];
writeFileSync(settings, JSON.stringify(game, null, 2) + '\n');
copyFileSync(join(import.meta.dirname, game.level), join(folder, 'levels', game.level));
for (const file of ['main.cpp', 'shots.json', 'probes.json'])
  copyFileSync(join(import.meta.dirname, file), join(folder, file));
console.log('Created the light room in', folder);
