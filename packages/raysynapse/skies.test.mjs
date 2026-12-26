// The skies of a TypeScript game have the numbers of the C++ starter.
//   node --test packages/raysynapse/skies.test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const { show, skies, toward } = await import('./template/src/skies.ts');
const source = readFileSync(join(resolve(import.meta.dirname, '../..'), 'examples/starter/template/skies.hpp'), 'utf8').replaceAll('\r\n', '\n').replace(/\/\/.*/g, '');

/** The lines of one C++ function as JavaScript. They only set fields. */
const script = (text) => text.replace(/(\d|\.)f\b/g, '$1').replace(/\{(-?[\d.]+(?:, -?[\d.]+)*)\}/g, '[$1]').replace(/\.(\w+) = /g, (all, name, at, whole) => (/[{,] ?$/.test(whole.slice(0, at)) ? `${name}: ` : all))
  .replace('State s;', '').replace('return finished(s);', '').replaceAll('render::weather::', '');
const run = (name) => {
  const [, defaults, body] = source.match(new RegExp(`State ${name}\\(([^)]*)\\) \\{\\n([\\s\\S]*?)\\n\\}`)) ?? assert.fail(`skies.hpp has no ${name}`);
  const s = { sky: { air: {}, clouds: { storms: [] }, highClouds: {} }, weather: {}, ground: {} };
  const look = script(source.match(/SkyLook blueNight\(\) \{\s*return ([\s\S]*?);/)[1]);
  new Function('s', 'toward', 'snowExposure', 'blueNight', `${defaults.replace('float', 'let')};${script(body)}`)(s, toward, ({ snowWater }) => 1.3 * (1 - Math.exp(-snowWater / 4)), () => new Function(`return ${look}`)());
  if (!s.sky.clouds.storms.length) delete s.sky.clouds.storms;
  for (const [part, of] of [...Object.entries(s.sky).map(([key]) => [key, s.sky]), ['weather', s], ['ground', s]]) if (typeof of[part] === 'object' && !Object.keys(of[part]).length) delete of[part];
  return s;
};

test('every sky has the numbers of skies.hpp', () => {
  const names = [...source.matchAll(/inline State (\w+)\([^)]*\) \{\n\s*State s;\n\s*s\.sky\.sun/g)].map((match) => match[1]);
  assert.equal(names.length, 15);
  assert.deepEqual(Object.keys(skies), names);
  for (const name of names) assert.deepEqual(skies[name], run(name), name);
});

test('a sky replaces the one before it, and only a night is lifted', () => {
  const renderer = { effects: { exposure: {} }, skyFollowsWeather: false };
  let sky = { time: 7, moonlight: 1, stars: 1, look: { nightLight: 1 } };
  Object.defineProperty(renderer.effects, 'openSky', { get: () => sky, set: (given) => { sky = { moonlight: 1, stars: 1, ...given, look: { nightLight: 1, ...given.look } }; } });
  renderer.effects.weather = { seconds: 9, precipitation: 40 };
  show(renderer, skies.clearDay);
  assert.deepEqual([sky.time, sky.tier, sky.moonlight, renderer.effects.weather, renderer.effects.exposure, renderer.skyFollowsWeather], [7, 'medium', 1, { seconds: 9 }, { compensation: skies.clearDay.stops, minimum: -6 }, true]);
  show(renderer, skies.deepBlueNight, 'high');
  const times = 2 ** 11.5;
  assert.deepEqual([sky.tier, sky.moonlight, sky.stars, sky.look.nightLight, renderer.effects.exposure.compensation], ['high', times, 6 * times, 3 * times, 0]);
});
