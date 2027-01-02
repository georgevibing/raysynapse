// low, medium and high look the same from TypeScript as in the C++ starter.
//   node --test packages/raysynapse/presets.test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { build } from 'esbuild';
import { autoSteps } from '../../examples/starter/template/host/web/support.js';

const root = resolve(import.meta.dirname, '../..');
const raster = readFileSync(join(root, 'examples/starter/template/raster.hpp'), 'utf8').replace(/\/\/.*/g, '');
const resolution = readFileSync(join(root, 'examples/starter/template/host/resolution.hpp'), 'utf8').replace(/\/\/.*/g, '');
const load = async (file) => {
  const { outputFiles } = await build({ entryPoints: [join(import.meta.dirname, file)], bundle: true, write: false, format: 'esm', logLevel: 'error' });
  return import('data:text/javascript;base64,' + Buffer.from(outputFiles[0].contents).toString('base64'));
};
const presets = await load('src/presets.ts');

const value = (text) => {
  const clean = text.trim().replace(/^.*::/, '');
  if (/^(true|false)$/.test(clean)) return clean === 'true';
  const number = Number(clean.replace(/f$/, ''));
  return Number.isNaN(number) ? clean : number;
};
/** A number or name that raster.hpp gives, such as fx.extent = 12. */
const given = (pattern) => {
  const match = raster.match(pattern);
  assert.ok(match, `raster.hpp no longer has ${pattern}. Compare it with packages/raysynapse/src/presets.ts and update this test`);
  return value(match[1]);
};

test('the levels have the numbers of raster.hpp', () => {
  const members = raster.match(/struct Level \{([\s\S]*?)\n\};/)[1].split(';').map((text) => text.trim()).filter(Boolean);
  const fields = members.flatMap((member) => member.replace(/^[\w:]+\s+/, '').split(/,(?![^{]*\})/).map((part) => {
    const [, name, preset] = part.trim().match(/^(\w+)\s*(?:=\s*([\s\S]+))?/);
    return { name, preset: preset === undefined ? undefined : value(preset) };
  }));
  const rows = [...raster.match(/Level levels\[\]\{([\s\S]*?)\};/)[1].matchAll(/\{((?:[^{}]|\{\})*)\}/g)].map(([, row]) => {
    const cells = row.split(',');
    return Object.fromEntries(fields.map(({ name, preset }, i) => [name, i < cells.length ? value(cells[i]) : preset]));
  });
  assert.equal(rows.length, 3);
  ['low', 'medium', 'high'].forEach((level, i) => {
    const { shadowMap, bloom, cascades, pageSize, sunDistance, sunReach, contactShadows, reflections, history, fogTile } = rows[i];
    assert.deepEqual(presets.levels[level], { shadowMap, bloom, cascades, pageSize, sunDistance, sunReach, contactShadows, reflections, bounceLight: given(/bool bounceLight = (\w+);/) && level !== 'low', history }, level);
    assert.equal(Object.fromEntries(presets.effectsOf(level, 2))['finish.bloom'], bloom, level);
    assert.equal(fogTile, 0, 'The starter now has fog. Give presets.ts the same');
  });
});

test('automatic quality has the steps of resolution.hpp', () => {
  const table = resolution.match(/Step steps\[\]\s*\{([\s\S]*?)\};/);
  assert.ok(table, 'resolution.hpp no longer has Step steps[]. Compare it with packages/raysynapse/src/presets.ts and update this test');
  const rows = [...table[1].matchAll(/\{([^{}]*)\}/g)].map(([, row]) => {
    const [level, scale, share, rate, work, ...rest] = row.split(',').map(value);
    assert.deepEqual(rest, [], row);
    return { level, scale, share, rate, work };
  });
  assert.deepEqual(presets.steps, rows);
  for (const level of ['high', 'medium', 'low']) assert.deepEqual(presets.steps[presets.firstStep(level)], rows.find((row) => row.level === level), level);
  assert.deepEqual(rows.map((_, at) => presets.topOf(at)), [0, 0, 2, 2, 4, 4], 'No level goes up during play');
  const memory = resolution.match(/value_or\(0\), (\d+) \* MiB\) - (\d+) \* MiB\) \/ (\d+)/);
  assert.ok(memory, 'mostPixels of resolution.hpp has changed. Compare it with packages/raysynapse/src/presets.ts and update this test');
  const [, all, kept, bytes] = memory.map(Number);
  assert.equal(presets.mostPixels, (all - kept) * 2 ** 20 / bytes);
  assert.deepEqual(rows.map((row) => presets.canvasShare(row, true)), rows.map((row) => row.share));
  assert.deepEqual(rows.slice(0, 4).map((row) => presets.canvasShare(row, false)), [1, 0.67, 0.67, 0.5]);
});

test('while an upscaler draws, automatic quality changes only the level', () => {
  const levels = (scales, upscaling) => autoSteps(presets.stepTable(scales), upscaling).map(({ at }) => at);
  assert.deepEqual(levels(true, false), [0, 1, 2, 3, 4, 5]);
  assert.deepEqual(levels(true, true), [0, 2, 4, 5]);
  assert.deepEqual(levels(false, true), [0, 1, 2, 3, 4, 5], 'Without a temporal scale each step has a smaller canvas');
  // The renderer makes the controller again when an upscaler begins or ends.
  const renderer = readFileSync(join(import.meta.dirname, 'src/renderer.ts'), 'utf8');
  assert.match(renderer, /if \(this\.#pace && this\.#upscaling !== this\.#upscales\) this\.#keepPace\(\);\s*const change = /);
  assert.match(renderer, /autoSteps\(stepTable\(this\.#quality\.temporalScale !== 'off'\), this\.#upscaling\)/);
});

test('the effects of every level are the same', () => {
  const { look } = presets;
  assert.deepEqual(
    { extent: look.extent, bias: look.bias, samples: look.samples, environmentScale: look.environmentScale, bounceRadius: look.bounceRadius },
    {
      extent: given(/fx\.extent = ([\w.]+);/), bias: given(/fx\.bias = ([\w.]+);/), samples: given(/fx\.samples = ([\w.]+);/), environmentScale: given(/fx\.environmentScale = ([\w.]+);/),
      bounceRadius: given(/fx\.indirect = fx\.bounceRadius = ([\w.]+);/),
    });
  assert.deepEqual(look.finish, {
    filmic: given(/\.filmic = (\w+)/), contrast: given(/\.contrast = ([\w.]+)/), saturation: given(/\.saturation = ([\w.]+)/),
    bloomFilter: given(/finish\.bloomFilter = ([\w:]+);/),
  });
  assert.equal(look.exposure.mode, 'automatic');
  assert.equal(look.exposure.compensation, given(/output\.exposure\(level\(\)\.autoExposure, ([\w.]+)\)/));
  assert.match(raster, /bool bounces\(\) \{ return bounceLight && !switchQuality && host::preset != host::Preset::low; \}/);
  const effects = (level, bounce) => { const { indirect, diffuseLight } = Object.fromEntries(presets.effectsOf(level, 2, bounce)); return { indirect, diffuseLight }; };
  const bounced = { indirect: given(/if \(bounces\(\)\) \{\s*fx\.indirect = ([\w.]+);/), diffuseLight: given(/fx\.diffuseLight = ([\w:]+);/) };
  for (const level of ['medium', 'high']) assert.deepEqual(effects(level), bounced, level);
  assert.deepEqual(effects('low'), { indirect: given(/fx\.indirect = fx\.bounceRadius = ([\w.]+);/), diffuseLight: 'off' });
  assert.deepEqual(effects('high', false), { indirect: 0, diffuseLight: 'off' });
});

test('the sun is as wide in the shadow pages', () => {
  assert.match(raster, /fx\.penumbra \*= float\(pipeline\.rasterProfile\(\)\.shadowResolution\) \/ float\(levels\[2\]\.shadowMap\);/);
  const width = (level) => Object.fromEntries(presets.effectsOf(level, 2)).penumbra;
  assert.equal(width('low'), 2);
  for (const level of ['medium', 'high']) assert.equal(width(level), 2 * presets.sunMap / presets.levels.high.shadowMap);
});

test('the day is the same', () => {
  const world = readFileSync(join(root, 'examples/starter/template/host/world.hpp'), 'utf8');
  const [, sky, direction, radiance] = world.match(/sky\{([^}]*)\}, sunToward\{([^}]*)\}, sunLight\{([^}]*)\};/).map((text) => text.split(',').map(value));
  assert.deepEqual(presets.daylight, { clear: [...sky, 1], direction, radiance });
  const colours = readFileSync(join(import.meta.dirname, 'src/sky.ts'), 'utf8').match(/const clear = (\{.*\}) as const/)[1];
  const mix = world.match(/glm::mix\(glm::vec3\(([^)]*)\), glm::vec3\(([^)]*)\), std::sqrt/), ground = world.match(/glm::mix\(glm::vec3\(([^)]*)\), sky, glm::smoothstep\(-\.08f, \.06f, up\)/);
  const numbers = (text) => text.split(',').map(value);
  assert.deepEqual(JSON.parse(colours.replace(/(\w+):/g, '"$1":').replaceAll(/(?<=[\[ ])\./g, '0.')), { top: numbers(mix[2]), horizon: numbers(mix[1]), ground: numbers(ground[1]) });
});
