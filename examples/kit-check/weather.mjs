// SPDX-License-Identifier: MIT
// The weather (docs/rain-and-snow.md) in the street of weather.cpp.
//   node weather.mjs --check <player> <new folder>
//     measures in a browser what makes rain and snow believable: roofs keep drops off, rain hardly shows against the sky,
//     puddles lie level, snow lies on what faces up, a moment looks the same played or sought, dry weather changes nothing,
//     a rainy noon is as bright as real ones, falling snow does not colour the light, and each material takes water as it says
//   node weather.mjs --native <kit-check-weather> <new folder>
//     measures the last of these in the native player, with Direct3D 12 or Vulkan
//   node weather.mjs --web <player> <new folder> <name>...   draws some of its pictures, or "blue hour", the one of the guide
// Windows draws the weather with the sky, see open-sky.mjs.
// Needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

// Still pictures without anything that gathers over frames, so that two of them can be compared.
const still = 'width=640 height=360 step=0 temporal=0 mirrors=0 ao=0 bloom=0 nosky=1 ambient=.4 sunlight=0 ev=1 frames=2 time=100';
const under = 'x=-6.6 y=1.7 yaw=-90 pitch=0', drops = 'rain=50 bright=6 veil=6 splashes=0';
const slab = 'y=4.5 z=17 yaw=0 pitch=-89 fov=60';
// Four pieces of green ground from above, one for each value of Material::wetting. Without rain nothing falls into the picture.
const greens = `${still} x=72 y=4.5 z=18 yaw=0 pitch=-89 fov=60`;
const stated = {
  'greens dry': greens, 'greens damp': `${greens} wet=.2`, 'greens wet': `${greens} wet=1`, 'greens puddles': `${greens} wet=1 puddles=1`,
  'greens unstated wet': `${greens} wet=1 unstated=1`, 'greens unstated puddles': `${greens} wet=1 puddles=1 unstated=1`,
};
const measured = {
  ...stated,
  roof: `${still} ${under} z=-1.8 ${drops}`, 'roof without': `${still} ${under} z=-1.8 ${drops} time=101`, // A second later: drops would have moved on.
  open: `${still} ${under} z=8 ${drops}`, 'open without': `${still} ${under} z=8 ${drops} detail=0`,
  level: `${still} ${slab} x=27 wet=1 puddles=1`, 'level without': `${still} ${slab} x=27 wet=1`,
  slope: `${still} ${slab} x=35 wet=1 puddles=1`, 'slope without': `${still} ${slab} x=35 wet=1`,
  snow: `${still} cover=40`, 'snow without': `${still}`,
  played: `${still} rain=20 wind=4 wind-z=1 time=99 step=.05 frames=21`, sought: `${still} rain=20 wind=4 wind-z=1`,
  dry: 'width=640 height=360 closed=0 sun=35 lamps=1 fog=1 frames=8', 'dry without': 'width=640 height=360 closed=0 sun=35 lamps=1 fog=1 frames=8 noweather=1',
  // A shader of the game that changes nothing gets wet as the material without one does.
  own: `${still} rain=10 wet=1 puddles=.4 own=1`, 'own without': `${still} rain=10 wet=1 puddles=.4`, 'own dry': `${still} own=1`,
  // Games with weather trace reflections with a program of their own, on dry floors too.
  ...Object.fromEntries([0, 1, 2].flatMap((quality) => ['', ' without'].map((without) => [`floor ${quality}${without}`, `width=640 height=360 closed=0 sun=35 x=55 y=2 z=21.5 yaw=0 pitch=-14 frames=8 mirror-quality=${quality}${without && ' noweather=1'}`]))),
  sky: 'width=960 height=540 step=0 temporal=0 mirrors=0 ao=0 bloom=0 closed=0 sun=50 time=100 frames=2 rain=20 splashes=0',
  'sky without': 'width=960 height=540 step=0 temporal=0 mirrors=0 ao=0 bloom=0 closed=0 sun=50 time=100 frames=2 rain=20 splashes=0 detail=0',
};
// The picture of the guide. The sun is as much stronger than the lamps as a real one, and the sky gives half of their light.
const hour = 'width=1920 height=1080 time=1500 step=.04 frames=200 auto=1 far=100000 x=-1.2 y=1.65 z=8 rain=10 wind=3 wind-z=1 wet=1 puddles=.5 lamps=1 sunlight=4000 sun=-2.8 azimuth=180 compensation=0';
const shown = { 'blue hour': hour };
// What ScreenReflections::maxThickness decides: how dark the road is below a car and before a railing 23 metres away.
for (const [name, where] of [['street', ''], ['car', 'x=1 y=1.4 z=2.5 yaw=13 pitch=-8'], ['railing', 'railing=1']])
  for (const metres of [.1, 1, 3]) shown[`${name} ${metres} m`] = `${hour} ${where} thick=${metres}`;

// Light on a white card in the open at noon, in lux, for millimetres of rain an hour. Real days lie around these numbers.
const noon = [[.5, 13000], [2, 9000], [10, 3700], [40, 1300]];
const card = 'width=128 height=128 x=44 y=4.5 z=18 pitch=-89 yaw=0 fov=50 ev=0 step=.05 bloom=0 temporal=0 mirrors=0 ao=0 detail=0 splashes=0 frames=40';
const deck = 'closed=0 clouds=1 heaps=0 cloud-depth=918 cloud-base=300 cloud-rain=3 cloud-snow=1 temperature=-3 sun=30';

// Opens a player in a browser and hands its page to `use`.
async function visit(player, use) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => { const { port } = probe.address(); probe.close(() => done(port)); });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../tools/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({ channel: 'chromium', args: ['--enable-unsafe-webgpu', ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : process.platform === 'darwin' ? ['--use-angle=metal'] : [])] });
  try {
    const page = await browser.newPage({ viewport: { width: 1000, height: 600 }, deviceScaleFactor: 1 });
    page.on('console', (message) => message.text().trim() && console.log(message.text().slice(0, 600)));
    for (let tries = 0; ; ++tries) {
      try { await page.goto(`http://127.0.0.1:${port}/`); break; } catch (error) {
        if (tries === 30) throw error;
        await new Promise((done) => setTimeout(done, 100));
      }
    }
    await page.evaluate(() => window.ready);
    await use(page);
  } finally {
    await browser.close();
    server.kill();
  }
}
async function shoot(page, settings, file) {
  const value = (name, other) => Number([...settings.matchAll(new RegExp(`(?:^| )${name}=([-.0-9]+)`, 'g'))].at(-1)?.[1] ?? other), width = value('width', 1280), height = value('height', 720);
  await page.setViewportSize({ width, height });
  await page.evaluate(([w, h]) => { const view = document.querySelector('canvas'); view.width = w, view.height = h; }, [width, height]);
  let state;
  for (let tries = 0; tries < 1500 && (tries === 0 || state?.sky?.includes('coming')); ++tries) { // Clouds are drawn first.
    state = await page.evaluate((s) => window.draw(s, 0), settings);
  }
  for (let k = 1; k < value('frames', 24); ++k) state = await page.evaluate(([s, k]) => window.draw(s, k), [settings, k]);
  const bytes = await page.screenshot();
  writeFileSync(file, bytes);
  return { state, picture: PNG.sync.read(bytes) };
}
// How far two pictures differ within a part, given in shares of the width and height, and how bright the second one is.
function compare(a, b, [x0, y0, x1, y1] = [0, 0, 1, 1]) {
  let sum = 0, light = 0, most = 0, n = 0;
  for (let y = Math.floor(y0 * a.height); y < y1 * a.height; ++y)
    for (let x = Math.floor(x0 * a.width); x < x1 * a.width; ++x)
      for (let c = 0; c < 3; ++c, ++n) {
        const i = 4 * (y * a.width + x) + c, d = Math.abs(a.data[i] - b.data[i]);
        sum += d, light += b.data[i], most = Math.max(most, d);
      }
  return { mean: sum / n, most, share: sum / Math.max(1, light) };
}
// The light that the card returns, red, green and blue. The player writes a number into the bytes of each pixel.
async function light(page, settings, file) {
  const sums = [0, 0, 0], number = new DataView(new ArrayBuffer(4));
  for (const c of [0, 1, 2]) {
    const { data, width } = (await shoot(page, `${card} ${settings} channel=${c}`, file)).picture;
    for (let y = 40; y < 80; ++y)
      for (let x = 20; x < 50; ++x) {
        const i = 4 * (y * width + x);
        number.setUint32(0, ((data[i] << 24) | (data[i + 1] << 16) | (data[i + 2] << 8)) >>> 0);
        sums[c] += number.getFloat32(0) / 1200;
      }
  }
  return sums;
}
const bright = ([r, g, b]) => .2126 * r + .7152 * g + .0722 * b;
// Whether each material takes water as it says. The ground of all four is equally green and rough.
function wettings(made, want) {
  const part = (from, to) => [.134, .378, .622, .866].map((x) => compare(made[`greens ${from}`], made[`greens ${to}`], [x - .07, .3, x + .07, .7]));
  const [automatic, sealed, porous, foliage] = part('dry', 'damp');
  want(sealed.most <= 1, 'a sealed surface keeps its colour until a film forms', sealed.most);
  want(porous.mean > 1.5 * automatic.mean && automatic.mean > 2 * foliage.mean, 'a porous one darkens most, then an automatic one, and leaves the least', porous.mean, automatic.mean, foliage.mean);
  const filled = part('wet', 'puddles');
  want(filled.slice(0, 3).every(({ mean }) => mean > 1), 'puddles stand on green ground that is no foliage', ...filled.slice(0, 3).map(({ mean }) => mean));
  want(filled[3].most <= 1, 'and none on foliage', filled[3].most);
  const control = part('unstated wet', 'unstated puddles')[3];
  want(control.mean > 1, 'which has them too when its material says nothing', control.mean);
}
async function check(player, out) {
  mkdirSync(out);
  const made = {}, file = (name) => join(out, `${name.replaceAll(' ', '-')}.png`);
  // Rays through clouds take turns, counted from the first frame that has some. So these show the same only in a page each.
  for (const name of Object.keys(measured).filter((name) => name.startsWith('own')))
    await visit(player, async (page) => { made[name] = (await shoot(page, measured[name], file(name))).picture; });
  await visit(player, async (page) => {
    await shoot(page, measured.sky, join(out, 'first.png')); // The first picture of a browser may still lack a table.
    for (const [name, settings] of Object.entries(measured)) if (!name.startsWith('own')) made[name] = (await shoot(page, settings, file(name))).picture;
    // The sun above the air gives 133000 lux and has a radiance of 4 here. This one stands 40 degrees high.
    made.sun = await light(page, 'nosky=1 ambient=0 sunlight=4 closed=0', join(out, 'light.png'));
    made.noon = [];
    for (const [rain] of noon) made.noon.push(await light(page, `rain=${rain} sun=60`, join(out, 'light.png')));
    made.flakes = await light(page, `${deck} rain=3`, join(out, 'light.png')), made.still = await light(page, `${deck} rain=0`, join(out, 'light.png'));
  });
  const failed = [], pair = (name, part) => compare(made[name], made[`${name} without`], part);
  const want = (ok, what, ...numbers) => { console.log(`${ok ? 'ok     ' : 'FAILED '} ${what}: ${numbers.map((n) => n.toFixed(3)).join(', ')}`); if (!ok) failed.push(what); };
  const roof = pair('roof'), open = pair('open');
  want(open.mean > .3, 'drops fall in the open', open.mean);
  want(roof.most <= 1, 'and none below a roof', roof.most);
  const middle = [.3, .2, .7, .8], level = pair('level', middle), slope = pair('slope', middle);
  want(level.mean > 1, 'puddles stand on level ground', level.mean);
  want(slope.mean < .05 * level.mean, 'and none on a slope of 10 degrees', slope.mean);
  const ground = pair('snow', [.45, .75, .6, .95]), wall = pair('snow', [.86, .42, .92, .5]);
  want(ground.mean > 20, 'snow lies on the road', ground.mean);
  want(wall.mean < .1 * ground.mean, 'and not on a wall', wall.mean);
  const same = compare(made.played, made.sought);
  want(same.most <= 1, 'a moment looks the same played or sought', same.most);
  const dry = pair('dry');
  want(dry.most === 0, 'dry weather changes no pixel', dry.most);
  const floors = [0, 1, 2].map((quality) => pair(`floor ${quality}`).most);
  want(floors.every((most) => most === 0), 'nor one of a dry polished floor at any quality of its reflections', ...floors);
  const own = pair('own');
  want(own.most <= 1 && own.mean < .001, 'surfaces with a shader of the game get as wet as those without', own.most, own.mean);
  want(compare(made.own, made['own dry'], [0, .6, 1, 1]).mean > 1, 'and that shows on the ground', compare(made.own, made['own dry'], [0, .6, 1, 1]).mean);
  const sky = pair('sky', [.4, .05, .55, .25]), dark = pair('sky', [.645, .495, .71, .525]);
  want(dark.share > 0 && sky.share < .2 * dark.share, 'rain shows five times less against the sky than against something dark', sky.share, dark.share);
  noon.forEach(([rain, lux], i) => {
    const seen = bright(made.noon[i]) / bright(made.sun) * Math.sin(40 * Math.PI / 180) * 133000;
    want(Math.abs(Math.log2(seen / lux)) < 1 / 3, `noon under ${rain} mm/h has about ${lux} lux`, seen);
  });
  wettings(made, want);
  const tint = made.flakes[0] / made.flakes[2] / (made.still[0] / made.still[2]);
  want(Math.abs(tint - 1) < .03, 'falling snow leaves the colour of the light as it is', tint);
  assert.deepEqual(failed, []);
}

// The pictures of `stated` from the native player, which makes the folder itself.
function native(player, out) {
  writeFileSync(`${out}.txt`, Object.entries(stated).map(([name, settings]) => `${name} | ${settings}\n`).join(''));
  assert.equal(spawnSync(resolve(player), [out, `${out}.txt`], { stdio: 'inherit' }).status, 0, 'The player failed');
  const made = Object.fromEntries(Object.keys(stated).map((name) => [name, PNG.sync.read(readFileSync(join(out, `${name}.png`)))])), failed = [];
  wettings(made, (ok, what, ...numbers) => { console.log(`${ok ? 'ok     ' : 'FAILED '} ${what}: ${numbers.map((n) => n.toFixed(3)).join(', ')}`); if (!ok) failed.push(what); });
  assert.deepEqual(failed, []);
}

const [way, ...rest] = process.argv.slice(2);
if (way === '--check' && rest.length === 2) await check(...rest);
else if (way === '--native' && rest.length === 2) native(...rest);
else if (way === '--web' && rest.length > 2) {
  const [player, out, ...names] = rest;
  mkdirSync(out);
  await visit(player, async (page) => {
    for (const name of names) console.log(name, JSON.stringify((await shoot(page, { ...measured, ...shown }[name], join(out, `${name.replaceAll(' ', '-')}.png`))).state));
  });
} else {
  console.error('Usage: node weather.mjs --check <player> <new folder> | --native <player> <new folder> | --web <player> <new folder> <name>...');
  process.exitCode = 2;
}
