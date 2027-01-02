import assert from 'node:assert/strict';
import { cpSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { turnOn } from './turn-on.mjs';

const template = join(import.meta.dirname, '..', 'examples', 'starter', 'template');
const text = (file, ending) => readFileSync(file, 'utf8').replaceAll('\r\n', '\n').replaceAll('\n', ending);
const added = (folder, file, ending) => {
  const before = text(join(template, file), ending).split(ending), out = [];
  for (const line of readFileSync(join(folder, file), 'utf8').split(ending)) if (line === before[0]) before.shift(); else out.push(line);
  assert.deepEqual(before, [], `${file} keeps all of its lines`);
  return out;
};

for (const [system, ending] of [['a Mac and Linux', '\n'], ['Windows', '\r\n']])
  test(`What the guides on sky and weather say fits the starter with the line endings of ${system}`, () => {
    const folder = mkdtempSync(join(tmpdir(), 'raysynapse-turn-on-'));
    try {
      cpSync(template, folder, { recursive: true });
      for (const file of ['CMakeLists.txt', 'raster.hpp']) writeFileSync(join(folder, file), text(join(template, file), ending));
      turnOn(folder, ['open-sky', 'rain-and-snow']);
      assert.deepEqual(added(folder, 'CMakeLists.txt', ending), ['raysynapse_stage_open_sky(game)', 'raysynapse_stage_weather(game)']);
      assert.deepEqual(added(folder, 'raster.hpp', ending).map((line) => line.trim()), ['#include <raysynapse/render/weather-sky.hpp>', 'q.weather = true;',
        'q.openSky = true;', 'fx.openSky.tier = raysynapse::render::SkyTier::low;', 'fx.weather.precipitation = 10;', 'fx.groundWater.wetness = 1;',
        'fx.openSky = raysynapse::render::weatherSky(fx.openSky, fx.weather, fx.groundWater);']);
      assert.doesNotMatch(readFileSync(join(folder, 'raster.hpp'), 'utf8').replaceAll(ending, ''), /[\r\n]/, 'every line ends the same way');
    } finally {
      rmSync(folder, { recursive: true, force: true });
    }
  });
