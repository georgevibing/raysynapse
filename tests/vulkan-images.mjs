// SPDX-License-Identifier: MIT
// Check captures from the raysynapse/device/vulkan test executables in a fresh directory.
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { blendInCodes, checkHdr, compareHdr, half } from './vulkan-hdr.mjs';

function checkPixel(image, x, y, expected, label, limit = 2) {
  const index = 4 * (y * image.width + x);
  const pixel = image.data.subarray(index, index + 4);
  if (expected.some((value, i) => Math.abs(pixel[i] - value) > limit))
    throw new Error(`${image.path} ${label} at (${x},${y}) expected ${expected} ±${limit}, got ${[...pixel]}`);
}

// Pixel centres nearest the authored positions in the orthographic view.
// The 2×2 texture is bilinearly filtered. Its dark channels can pick up a
// little of the next texel, especially in the half-size HUD view.
function checkCards(image, left = 0, top = 0, width = image.width, height = image.height) {
  const at = (x, y, ...args) => checkPixel(image, left + Math.floor((width + x * height) / 2),
    top + Math.floor((1 - y) * height / 2), ...args);
  const clear = [6, 9, 13, 255];
  at(0, .9, clear, 'clear');
  at(.86, .215, clear, 'cutout');
  at(-.32, .08, [184, 111, 58, 255], 'lit foreground in front of the strip');
  at(0, .08, [3, 98, 100, 255], 'half-transparent cyan over clear');
  at(-.86, .435, [188, 0, 0, 255], 'left card', 35);
  at(.34, .215, [188, 0, 0, 255], 'upper left', 35);
  at(.34, -.435, [0, 0, 188, 255], 'lower left', 35);
  at(.86, -.435, [188, 188, 0, 255], 'lower right', 35);
}

function compare(a, b, limit) {
  let worst = 0, index = 0;
  for (let i = 0; i < a.data.length; ++i) {
    const error = Math.abs(a.data[i] - b.data[i]);
    if (error > worst) {
      worst = error;
      index = i;
    }
  }
  if (worst > limit) {
    const x = Math.floor(index / 4) % a.width, y = Math.floor(index / (4 * a.width));
    throw new Error(`${a.path} vs ${b.path} at (${x},${y}) ${'RGBA'[index % 4]} differed by ${worst}, limit ${limit}`);
  }
  return worst;
}

// How many pixels of the area [left, top, right, bottom) differ by more than `amount` in some channel.
function changedPixels(a, b, [left, top, right, bottom], amount) {
  let changed = 0;
  for (let y = top; y < bottom; ++y)
    for (let x = left; x < right; ++x) {
      const i = 4 * (y * a.width + x);
      if ([0, 1, 2].some(c => Math.abs(a.data[i + c] - b.data[i + c]) > amount)) ++changed;
    }
  return changed;
}

// At least `share` of the area has to differ between the images with and without an effect.
function leavesMark(on, off, area, amount, share) {
  const total = (area[2] - area[0]) * (area[3] - area[1]), changed = changedPixels(on, off, area, amount);
  if (changed < share * total)
    throw new Error(`${on.path} vs ${off.path} only ${changed} of ${total} pixels changed by more than ${amount}`);
}

// One technique on, off and on again. In the area [left, top, right, bottom) at least `share` of the pixels
// must differ by more than `amount` in some channel without it. The last picture has to repeat the first.
function toggled([on, off, again], area, amount, share = .9) {
  compare(on, again, 0);
  leavesMark(on, off, area, amount, share);
}

function forward(folder, load) {
  const first = load('forward');
  checkCards(first);
  checkCards(load('resized', 301, 221));
  for (const name of ['culled', 'restored', 'rejected']) compare(first, load(name), 0);
  const hud = load('hud');
  checkCards(hud, 16, 32, 192, 128);
  checkPixel(hud, 8, 8, [0, 0, 0, 255], 'HUD clear');
  checkPixel(hud, 232, 40, [51, 102, 153, 255], 'HUD rectangle');
  checkPixel(hud, 280, 96, [145, 79, 191, 255], 'sRGB sprite');
  compare(hud, load('hud-retained'), 0);
  // The whole feed, a rectangle and a sprite, then the camera alone.
  const alone = load('hud-off');
  toggled([hud, alone, load('hud-again')], [224, 32, 352, 160], 40);
  compare(alone, first, 0);
  const empty = load('forward-off');
  toggled([first, empty, load('forward-again')], [88, 96, 128, 160], 40);
  for (const [x, y] of [[192, 128], [100, 120], [380, 250]]) checkPixel(empty, x, y, [6, 9, 13, 255], 'no camera');
  for (const name of ['empty', 'empty-culled']) compare(empty, load(name), 0); // A scene without draws, on both ways to cull.
  // The card at the lower right is missing only while the GPU tests its bounding box.
  const culled = load('cull-on'), all = load('cull-off');
  toggled([culled, all, load('cull-again')], [292, 216, 322, 244], 40);
  compare(all, load('cull-changed'), 0);
  checkPixel(culled, 307, 230, [6, 9, 13, 255], 'card outside by its box');
  for (let y = 0; y < 200; ++y)
    if (!culled.data.subarray(y * 1536, y * 1536 + 1536).equals(all.data.subarray(y * 1536, y * 1536 + 1536)))
      throw new Error(`${culled.path} culling changed another card on row ${y}`);
  if (existsSync(join(folder, 'stale.png'))) throw new Error(`Unexpected stale capture in ${folder}`);
  if (['maps', 'maps-rejected', 'maps-restored'].some(name => existsSync(join(folder, name + '.png')))) {
    const maps = load('maps');
    checkPixel(maps, 302, 100, [0, 188, 0, 255], 'replacement over the hole');
    compare(maps, load('maps-rejected'), 0);
    compare(first, load('maps-restored'), 0);
  } else console.log(`${folder} skipped material maps (build with RAYSYNAPSE_MATERIAL_MAPS=ON to check them)`);
}

function streaming(load) {
  const get = name => load('stream-' + name);
  const initial = get('initial'), vertices = get('vertices'), indices = get('indices');
  const coarse = get('coarse'), fine = get('fine'), refreshed = get('refreshed');
  const red = [188, 0, 0, 255], blue = [0, 0, 157, 255], clear = [0, 0, 0, 255];
  // The squares are 96 px wide and 24 px wide in the retained feed.
  for (const image of [initial, vertices, indices, coarse, fine, refreshed]) {
    checkPixel(image, 288, 128, [0, 188, 0, 255], 'unchanged texture');
    checkPixel(image, 32, 40, image === refreshed ? blue : red, 'monitor image');
  }
  checkPixel(initial, 96, 152, red, 'lower half');
  checkPixel(vertices, 96, 152, clear, 'moved vertices');
  checkPixel(vertices, 64, 96, red, 'second triangle');
  checkPixel(indices, 64, 96, clear, 'removed triangle');
  checkPixel(indices, 128, 116, red, 'kept triangle');
  for (const image of [coarse, refreshed]) {
    checkPixel(image, 72, 128, blue, 'coarse left');
    checkPixel(image, 120, 128, blue, 'coarse right');
  }
  // Pixel centres are half a pixel from the texel centres, so linear
  // filtering mixes approximately 1% of the other texel on this card.
  checkPixel(fine, 72, 128, [0, 0, 188, 255], 'finer bright stripe');
  checkPixel(fine, 120, 128, clear, 'finer dark stripe', 35);
  compare(initial, get('restored'), 0);
  compare(fine, get('rejected'), 0);
  compare(coarse, get('demoted'), 0);
  const growth = get('growth'), updated = get('new-feed'), yellow = [188, 188, 0, 255];
  for (const image of [growth, updated]) {
    checkPixel(image, 192, 128, yellow, 'new square');
    for (let y = 80; y < 176; ++y) {
      for (const start of [48, 240]) {
        const i = 4 * (y * image.width + start);
        if (!image.data.subarray(i, i + 384).equals(refreshed.data.subarray(i, i + 384)))
          throw new Error(`${image.path} changed an old square after growth at row ${y}`);
      }
    }
  }
  checkPixel(growth, 56, 40, clear, 'monitor retained across growth');
  checkPixel(updated, 56, 40, yellow, 'new square in refreshed monitor');
  const rebound = get('rebound'), queued = get('queued'), deferredGrow = get('deferred-grow');
  const green = [0, 188, 0, 255];
  for (const image of [rebound, queued, deferredGrow]) {
    checkPixel(image, 288, 128, green, 'unchanged right square');
    checkPixel(image, 192, 128, yellow, 'unchanged centre square');
    checkPixel(image, 32, 40, blue, 'retained monitor left square');
    checkPixel(image, 56, 40, yellow, 'retained monitor centre square');
  }
  checkPixel(rebound, 72, 128, green, 'rebound left square');
  checkPixel(rebound, 120, 128, green, 'rebound left square right half');
  checkPixel(rebound, 96, 152, green, 'rebound left square lower half');
  checkPixel(queued, 96, 152, clear, 'queued lower half removed');
  checkPixel(queued, 64, 96, clear, 'queued second triangle removed');
  checkPixel(queued, 128, 116, blue, 'queued FIFO vertex overwrite and restored material');
  checkPixel(deferredGrow, 96, 152, clear, 'deferred vertex edit preserved across growth');
  checkPixel(deferredGrow, 64, 96, blue, 'restored second triangle across growth');
  checkPixel(deferredGrow, 128, 116, blue, 'kept first triangle across growth');
  compare(deferredGrow, get('after-reject'), 0);
  const other = get('rebound-off');
  toggled([rebound, other, get('rebound-again')], [52, 84, 140, 172], 60);
  compare(other, updated, 0);
}

function openSky(load, clearOnly, switched = false) {
  const count = (image, predicate) => {
    let n = 0;
    const end = 4 * image.width * Math.floor(image.height / 3);
    for (let i = 0; i < end; i += 4)
      if (predicate(image.data[i], image.data[i + 1], image.data[i + 2], i)) ++n;
    return n;
  };
  const illuminated = image => {
    if (count(image, (r, g, b) => r + g + b > 60) < image.width * image.height / 6)
      throw new Error(`${image.path} expected daylight above the foreground`);
    for (const x of [0, image.width - 1]) {
      const i = 4 * x;
      if (image.data[i] + image.data[i + 1] + image.data[i + 2] < 30)
        throw new Error(`${image.path} black sky corner at x=${x}`);
    }
  };
  const changed = (a, b) => {
    const n = count(a, (r, g, blue, i) => Math.abs(r - b.data[i]) > 4 ||
      Math.abs(g - b.data[i + 1]) > 4 || Math.abs(blue - b.data[i + 2]) > 4);
    if (n < 1500) throw new Error(`${a.path} vs ${b.path} only ${n} changed sky pixels`);
  };
  for (const samples of [1, 4]) {
    const get = (name, ...extent) => load(`${clearOnly ? 'clear' : 'open'}-sky-${samples}-${name}`, ...extent);
    const off = get('off'), day = get('day'), sunset = get('sunset'), noon = get('noon');
    compare(off, get('disabled'), 0);
    compare(day, get('rejected'), 0);
    checkPixel(off, 192, 36, [0, 0, 0, 255], 'sky disabled');
    for (const image of [day, noon]) {
      illuminated(image);
      if (count(image, (r, g, b) => b > r + 10) < 8000)
        throw new Error(`${image.path} clear daytime sky lacks blue light`);
      changed(image, sunset);
    }
    if (clearOnly) continue;
    if (switched && samples === 1)
      for (const name of ['refine', 'refine-4x', 'refine-1x']) illuminated(get(name));
    const clouds = get('clouds'), held = get('held'), turn = get('turn'), cut = get('cut');
    const high = get('high'), clear = get('clear'), without = get('clouds-off');
    toggled([clouds, without, get('clouds-again')], [20, 10, 364, 60], 8, .5);
    illuminated(without);
    for (const image of [clouds, held, turn, cut, high, clear, get('small', 255, 173),
      get('boundary', 256, 128), get('odd', 257, 173)]) illuminated(image);
    for (const image of [clouds, held, cut, high]) changed(image, clear);
    changed(turn, held);
    changed(cut, turn);
    if (count(clear, (r, g, b) => b > r + 10) < 8000)
      throw new Error(`${clear.path} clear sky did not recover after the cloud cut`);
  }
  if (clearOnly) return;
  // Dark green land from 1.5 km up, then the same view with a closed white
  // layer below the camera. Scattering land fills the left half.
  const land = load('open-sky-above-clear'), layer = load('open-sky-above-clouds');
  for (const [first, name] of [[16, 'scattering'], [land.width / 2 + 16, 'plain']]) {
    const end = first + land.width / 2 - 32;
    let covered = 0, total = 0;
    for (let y = 16; y < land.height - 16; ++y)
      for (let x = first; x < end; ++x, ++total) {
        const i = 4 * (y * land.width + x);
        if (layer.data[i] - land.data[i] > 25) ++covered;
      }
    if (covered < .9 * total)
      throw new Error(`${layer.path} clouds cover only ${covered} of ${total} pixels of ${name} land`);
  }
}

// For this camera the orange blocker projects to 4440 pixels and moves 11.4 pixels right.
function blocker(image) {
  let count = 0, sum = 0;
  for (let i = 0; i < image.data.length; i += 4) {
    const r = image.data[i], g = image.data[i + 1], b = image.data[i + 2];
    if (r > 120 && r > 1.5 * g && r > 1.5 * b) {
      count++;
      sum += (i / 4) % image.width + .5;
    }
  }
  if (count < 4000 || count > 4800) throw new Error(`${image.path} unexpected blocker area ${count}`);
  return sum / count;
}

function baked(load, compact) {
  const get = name => {
    const dense = load('baked-' + name);
    if (compact) compare(dense, load('baked-compact-' + name), 0);
    return dense;
  };
  const off = get('off'), sky = get('sky'), gradient = get('vertices');
  const draw = get('draw'), blocked = get('blocked'), right = get('right'), open = get('open');
  compare(off, get('neutral'), 0);
  if (compact) compare(off, load('baked-compact-shared'), 0);
  compare(draw, blocked, 0);
  compare(open, get('rejected'), 0);
  const at = (image, x) => {
    const first = 4 * (128 * image.width + x);
    return [...image.data.subarray(first, first + 4)];
  };
  const ambient = at(off, 96);
  if (ambient[0] < 100 || ambient[0] > 135 || Math.max(...ambient.slice(0, 3)) - Math.min(...ambient.slice(0, 3)) > 2)
    throw new Error(`${off.path} expected neutral ambient light, got ${ambient}`);
  checkPixel(sky, 96, 128, [0, 0, 0, 255], 'closed sky');
  for (const image of [sky, gradient]) checkPixel(image, 288, 128, ambient, 'open sky on the neutral tail');
  const [red, g0, blue] = at(gradient, 64), [r1, g1, b1] = at(gradient, 128);
  if (red < 155 || b1 < 155 || blue < 60 || r1 < 60 || red - blue < 45 || b1 - r1 < 45 || g0 > 2 || g1 > 2)
    throw new Error(`${gradient.path} expected interpolated red to blue bounce`);
  checkPixel(draw, 288, 128, [0, 188, 0, 255], 'per-draw green bounce', 6);
  checkPixel(right, 96, 128, at(gradient, 96), 'lamp blocked at the vertices');
  checkPixel(open, 288, 128, at(right, 288), 'lamp unaffected on the right');
  if (at(right, 288)[0] < 100 || at(open, 96)[1] < 100)
    throw new Error(`${open.path} the live lamp did not reach both squares`);
}

// Convert exposed radiance to the default SDR output of the resolve pass.
function sdr(light) {
  const v = light / (1 + light);
  return Math.round(255 * (v < .0031308 ? 12.92 * v : 1.055 * Math.pow(v, 1 / 2.4) - .055));
}

function paintedMaterial(load) {
  const rgb = (r, g, b) => [sdr(r / 255), sdr(g / 255), sdr(b / 255), 255];
  for (const samples of [1, 4]) {
    const get = name => load(`material-${samples}-${name}`);
    const empty = get('empty'), colour = get('colour'), mask = get('mask'), corner = get('corner');
    compare(corner, get('rejected'), 0);
    compare(corner, get('painted'), 0);
    compare(corner, get('grown'), 0);
    compare(corner, get('restored'), 0);
    compare(corner, get('two-sided'), 0);
    const wall = get('wall');
    compare(wall, get('culled'), 0);
    compare(wall, get('one-sided'), 0);
    checkPixel(get('stock'), 160, 104, rgb(255, 255, 255), 'live switch to stock material');
    const cells = [[160, 104, 255, 64, 0, 0], [224, 104, 64, 191.5, 16, 255],
      [160, 152, 16, 20, 255, 64], [224, 152, 0, 191.5, 64, 192]];
    const swapped = get('swapped');
    for (const [x, y, red, green, blue, r8] of cells) {
      checkPixel(empty, x, y, rgb(0, 0, 0), 'zero initialization');
      checkPixel(colour, x, y, rgb(red, green, .5 * blue), 'RGBA8 upload');
      checkPixel(mask, x, y, rgb(red, green, .5 * (blue + r8)), 'R8 upload');
      checkPixel(swapped, x, y, rgb(.5 * (blue + r8), green, red), 'host colour hook');
    }
    checkPixel(mask, 96, 200, rgb(0, 0, 0), 'untouched corner');
    checkPixel(corner, 96, 200, rgb(128, 0, 16), 'last write in a texel');
    // At this pixel the bilinear filter is 31.5 / 64 of the way from
    // cell (1,1) to (2,1) and 47.5 / 48 from the empty row above.
    const mix = (a, b) => (a + (b - a) * 31.5 / 64) * 47.5 / 48;
    checkPixel(get('filtered'), 191, 103, rgb(mix(255, 64), mix(64, 191.5), mix(0, 135.5)), 'filtered pictures');
    checkPixel(get('blend'), 160, 104, rgb(255, 32, 0), 'stock film over a painted card');
    const solid = get('solid'), holes = get('holes');
    checkPixel(holes, 224, 104, rgb(64, 191.5, 135.5), 'kept cell');
    // The light falls left. A hole in the unpainted first column opens
    // the card in the camera and its cast shadow on the strip to its left.
    for (const x of [51, 96]) {
      const i = 4 * (120 * solid.width + x);
      if (holes.data[i] - solid.data[i] < 40)
        throw new Error(`${holes.path} missing camera or shadow hole at (${x},120)`);
    }
  }
}

// Integrate red radiance after undoing the sRGB and tone curves. Native
// and split bands can distribute the same light over different pixels.
function wireEnergy(image, x, y, expected, rows = 1) {
  let total = 0;
  for (let v = y; v < y + rows; ++v)
    for (let u = x - 2; u < x + 2; ++u) {
      const code = image.data[4 * (v * image.width + u)] / 255;
      const mapped = code <= .04045 ? code / 12.92 : Math.pow((code + .055) / 1.055, 2.4);
      total += mapped / (1 - mapped);
    }
  if (Math.abs(total - expected) > .015)
    throw new Error(`${image.path} expected red energy ${expected} near (${x},${y}), got ${total}`);
}

function upscaleMaterials(load) {
  const get = name => load(`upscale-materials-${name}`);
  const black = [0, 0, 0, 255], blue = [0, 0, sdr(.96), 255];
  checkPixel(get('opaque'), 118, 128, black, 'solid pane before transmission');
  for (const image of [get('glass'), get('warm'), get('restore')]) {
    checkPixel(image, 118, 128, blue, 'wall through the glass');
    const i = 4 * (128 * image.width + 218);
    if (image.data[i] < 145 || image.data[i + 2] > 4)
      throw new Error(`${image.path} missing depth lookup on the host surface`);
  }
  const shift = get('shift');
  for (const x of [118, 218]) {
    const i = 4 * (128 * shift.width + x);
    if (shift.data[i + 1] < 145 || shift.data[i] > 35 || shift.data[i + 2] > 35)
      throw new Error(`${shift.path} missing green wall at x=${x}`);
  }
  const blend = get('blend'), i = 4 * (128 * blend.width + 266);
  if (blend.data[i] < 90 || blend.data[i + 2] < 100)
    throw new Error(`${blend.path} missing mixed host surface and blue background`);
  for (const image of [get('edge'), get('skin')])
    if (image.data[4 * (128 * image.width + 118)] < 80)
      throw new Error(`${image.path} missing scattering surface`);
  for (const image of [get('wire'), get('wire-warm')]) {
    wireEnergy(image, 192, 84, .25);
    checkPixel(image, 192, 128, [0, 188, 188, 255], 'screen hides subpixel wire');
  }
  const moved = get('wire-shift');
  wireEnergy(moved, 192, 84, 0);
  wireEnergy(moved, 256, 84, .25);
  wireEnergy(moved, 256, 128, .25);
  compare(get('lamps'), get('lamps-away'), 6); // What moves behind a far lamp keeps its motion.
}

function thinGeometry(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`thin-${samples}-${name}`);
    const marked = get('marked'), first = get('first');
    compare(marked, get('recovered'), 0);
    compare(first, get('reset'), 0);
    wireEnergy(get('ordinary'), 80, 84, 0);
    compare(get('ordinary'), get('off'), 0);
    toggled([marked, get('off'), get('again')], [112, 80, 118, 90], samples === 1 ? 40 : 8, .15);
    for (const image of [marked, first, get('hold'), get('move'), get('continuous')]) {
      const dx = image.path.endsWith('-move.png') ? 16 : 0;
      if (dx) wireEnergy(image, 80, 84, 0);
      for (const shift of [dx, 160]) {
        wireEnergy(image, 80 + shift, 84, .1875);
        wireEnergy(image, 114 + shift, 84, .375);
        wireEnergy(image, 150 + shift, 66, .25 * .375, 4);
        checkPixel(image, 97 + shift, 44, [188, 0, 0, 255], 'ordinary cap in mixed draw');
      }
      checkPixel(image, 80 + dx, 128, [0, 188, 188, 255], 'foreground screen');
      wireEnergy(image, 240, 128, .1875);
    }
  }
}

function terrain(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`terrain-${samples}-${name}`);
    const plain = get('default'), layers = get('layers'), paint = get('paint'), replaced = get('replaced');
    compare(paint, get('rejected'), 0);
    compare(layers, get('restored'), 0);
    const patch = (image, x, y, mask) => {
      const start = 4 * (y * image.width + x);
      const rgb = image.data.subarray(start, start + 3);
      if (mask.some((bright, i) => bright ? rgb[i] < 130 : rgb[i] > 80))
        throw new Error(`${image.path} unexpected terrain at (${x},${y}): ${rgb.join(',')}`);
    };
    patch(plain, 20, 128, [1, 1, 1]);
    patch(plain, 230, 128, [1, 1, 1]);
    patch(layers, 20, 128, [1, 0, 0]);
    patch(layers, 60, 128, [0, 1, 0]);
    patch(layers, 108, 128, [0, 0, 1]);
    patch(layers, 158, 128, [1, 1, 0]);
    patch(paint, 84, 128, [0, 0, 1]);
    patch(paint, 132, 128, [0, 1, 0]);
    patch(replaced, 20, 128, [1, 0, 1]);
    patch(layers, 230, 128, [0, 1, 1]);
    if (samples === 4)
      checkPixel(layers, 288, 128, [188, 0, sdr(.5), 255], 'independent host picture');
    for (const image of [paint, replaced])
      for (let y = 0; y < image.height; ++y) {
        const start = 4 * (y * image.width + 192), end = 4 * ((y + 1) * image.width);
        if (!layers.data.subarray(start, end).equals(image.data.subarray(start, end)))
          throw new Error(`${image.path} changed the neighboring material on row ${y}`);
      }
  }
}

function lobes(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`lobe-${samples}-${name}`);
    const value = (image, x, channel = 0) => image.data[4 * (128 * image.width + x) + channel];
    const off = get('packed-off'), on = get('packed-on');
    compare(off, get('packed-restored'), 0);
    compare(off, get('independent-off'), 0);
    compare(off, get('independent-restored'), 0);
    compare(on, get('independent-on'), 2);
    // The sheen map is red. The specular tint on the second card is blue.
    if (value(on, 124) - value(on, 124, 1) < 15 || value(on, 124) - value(off, 124) < 10)
      throw new Error(`${on.path} red sheen absent on the left`);
    if (value(on, 242, 2) - value(on, 242) < 20 || value(off, 242) - value(on, 242) < 10)
      throw new Error(`${on.path} blue specular tint absent on the right`);
    const plain = get('plain'), coat = get('coat');
    // Equal distances to the highlight. Only the left half carries coat.
    if (Math.abs(value(plain, 159) - value(plain, 224)) > 2 || value(coat, 159) - value(coat, 224) < 15)
      throw new Error(`${coat.path} expected only the mapped half to carry the coat`);
    const pane = get('pane');
    compare(pane, get('red'), 0);
    checkPixel(get('wall'), 192, 128, [188, 0, 0, 255], 'red wall');
    checkPixel(get('opaque'), 192, 128, [0, 0, 0, 255], 'opaque control');
    checkPixel(pane, 192, 128, [sdr(.96), 0, 0, 255], 'transmitted red');
    const solid = get('pane-off');
    toggled([pane, solid, get('pane-again')], [100, 60, 284, 196], 100);
    compare(solid, get('opaque'), 0);
    checkPixel(get('green'), 192, 128, [0, sdr(.96), 0, 255], 'transmitted green');
    // A scene with hair always keeps precise depth in the sun map.
    const hair = get('hair');
    compare(hair, get('hair-precise'), 0);
    if (value(hair, 192) < 40) throw new Error(`${hair.path} hair shades itself from the sun`);
  }
}

function scattering(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`scatter-${samples}-${name}`);
    const edge = get('edge'), blur = get('blur'), moved = get('moved');
    compare(get('stock'), get('off'), 0);
    compare(edge, get('fallback'), 0);
    compare(blur, get('restored'), 0);
    compare(blur, get('light'), 0);
    if (get('layers').data.equals(blur.data)) throw new Error('The layers view shows light');
    const movedEdge = get('moved-edge'), movedStock = get('moved-stock');
    if (samples === 1) compare(edge, get('independent'), 2);
    // The projected shadow is centred at x=171. The wall scatters red
    // over a longer distance than blue, visibly softening the border.
    let red = 0, blue = 0;
    for (let y = 110; y < 158; ++y)
      for (let x = 132; x < 203; ++x) {
        const i = 4 * (y * blur.width + x);
        if (Math.abs(blur.data[i] - edge.data[i]) > 4) ++red;
        if (Math.abs(blur.data[i + 2] - edge.data[i + 2]) > 4) ++blue;
      }
    if (red < 100 || red < blue + 50)
      throw new Error(`${blur.path} expected stronger red diffusion, got ${red} red and ${blue} blue samples`);
    const at = (image, x) => image.data[4 * (134 * image.width + x)];
    if (at(movedEdge, 181) - at(edge, 181) < 20 || at(movedStock, 181) - at(get('stock'), 181) < 20)
      throw new Error(`${moved.path} missing motion of the shadow without the blur`);
    if (at(moved, 181) - at(blur, 181) < 20 || at(blur, 102) - at(moved, 102) < 20)
      throw new Error(`${moved.path} missing motion of the softened shadow`);
  }
  // The card stands 20 cm in front of the sheet and has no shadow in the map.
  // The low sun moves its contact shadow left of the card at x=179.
  const off = load('scatter-contact-off'), on = load('scatter-contact-on');
  compare(off, load('scatter-contact-reset'), 0);
  let darker = 0;
  for (let y = 90; y < 145; ++y)
    for (let x = 152; x < 178; ++x) {
      const i = 4 * (y * on.width + x) + 1;
      if (off.data[i] - on.data[i] > 4) ++darker;
    }
  if (darker < 70) throw new Error(`${on.path} only ${darker} scattering pixels got a contact shadow`);
  const control = 4 * (120 * on.width + 90) + 1;
  if (off.data[control] < 100 || Math.abs(off.data[control] - on.data[control]) > 2)
    throw new Error(`${on.path} altered the distant sheet`);
}

function behind(load) {
  const red = [188, 0, 0, 255], green = [0, 188, 0, 255], blue = [0, 0, 188, 255];
  for (const samples of [1, 4]) {
    const get = name => load(`behind-${samples}-${name}`);
    for (const image of [get('wall'), get('through')]) {
      checkPixel(image, 160, 128, red, 'left wall');
      checkPixel(image, 224, 128, green, 'right wall');
    }
    const offset = get('offset');
    compare(offset, get('restored'), 0);
    for (const image of [offset, get('along')]) {
      checkPixel(image, 160, 128, green, 'look to the right');
      checkPixel(image, 96, 128, red, 'look within the left half');
    }
    checkPixel(get('blue'), 160, 128, blue, 'live colour copy');
    const fine = get('fine');
    checkPixel(fine, 160, 128, [0, sdr(400 * .0007), 0, 255], 'wall .7 mm further away');
    checkPixel(fine, 224, 128, [0, sdr(400 * .0012), 0, 255], 'wall 1.2 mm further away');
    const layers = get('layers');
    checkPixel(layers, 48, 128, [42, 50, 82, 255], 'wall beside the window');
    checkPixel(layers, 160, 128, [54, 80, 144, 255], 'window in front of the wall');
    const distance = get('distance'), moved = get('moved');
    // Moving the window 64 pixels to the right uncovers the original wall.
    // The sample at y=128 lies half a pixel below the eye axis. Behind::depth
    // measures the downward component of the displacement in world metres.
    const expected = (x, y = 128) => {
      const down = (y + .5 - 128) / 256;
      return [sdr(.6 * Math.hypot((x + .5 - 192) / 256, down, 1)), sdr(.6 * Math.max(0, down)), 0, 255];
    };
    checkPixel(distance, 96, 128, expected(96), 'through-window distance');
    checkPixel(moved, 96, 128, red, 'displaced vertex uncovered the wall');
    for (const image of [distance, moved]) {
      for (const y of [92, 128, 164])
        checkPixel(image, 160, y, expected(160, y), 'distance and drop to the wall');
      checkPixel(image, 160, 40, blue, 'sky distance sentinel');
    }
    // A floor with behind() and reflections: enabled from the first frame, enabled later, and with recreated images.
    const always = get('mirror-always');
    checkMirror(get('mirror'), -1, -1);
    checkMirror(always, -1, -1);
    for (const name of ['mirror-off', 'mirror-without']) checkMirror(get(name), -1, 0);
    for (const name of ['mirror-later', 'mirror-again']) checkMirror(get(name), -1, -1);
    compare(get('mirror-later'), always, 2);
  }
}

function field(load, graph) {
  const colour = (r, g, b) => [sdr(r), sdr(g), sdr(b), 255];
  const unchanged = (image, base, y) => {
    const start = 4 * y * image.width;
    if (!image.data.subarray(start).equals(base.data.subarray(start)))
      throw new Error(`${image.path} changed the scene below the program`);
  };
  for (const samples of [1, 4]) {
    const get = (name, ...extent) => load(`${graph ? 'graph' : 'field'}-${samples}-${name}`, ...extent);
    const bypass = get('bypass'), run = get('run'), reset = get('reset');
    compare(run, get('paused'), 0);
    for (const image of [run, reset]) unchanged(image, bypass, 64);
    const value = graph ? colour(257 / 512, .25 / 4, 1) : colour(.75, .75, .75);
    for (const image of [run, get('resized', 307, 209)])
      for (const x of [0, 192, image.width - 1])
        checkPixel(image, x, 63, value, 'last field element');
    checkPixel(reset, 192, 32, colour(0, 0, 0), 'zero after reset');
    if (bypass.data.equals(run.data) || bypass.data.equals(reset.data))
      throw new Error(`${bypass.path} field did not bypass the program`);
    // The program fills the upper 64 rows. Its records outlive a frame without it, and a copy changes nothing.
    const off = get('off');
    toggled([run, off, get('again')], [0, 0, 384, 64], 15);
    compare(off, bypass, 0);
    for (const name of ['kept', 'async-on', 'async-off', 'async-again']) compare(run, get(name), 0);
    if (graph) continue;
    const resolve = (name, ...extent) => load(`resolve-${samples}-${name}`, ...extent);
    const plain = resolve('off'), on = resolve('on'), changed = resolve('changed');
    compare(plain, bypass, 0);
    compare(plain, resolve('restored'), 0);
    for (const image of [on, changed]) unchanged(image, plain, 64);
    for (const image of [on, changed, resolve('resized', 307, 209)]) {
      checkPixel(image, 32, 32, colour(0, 1, 0), 'array layer 1 mip 1');
      checkPixel(image, 96, 32, colour(.5, 0, .5), 'linear repeat');
      checkPixel(image, 160, 32, colour(0, 0, 1), 'half-float texture');
      checkPixel(image, 224, 32, colour(1, 0, 0), 'anisotropic repeat');
      checkPixel(image, 280, 32, colour(.75, image === on ? .25 : 1, .0625), 'parameters 0, 4 and 8');
    }
    for (let y = 0; y < 64; ++y) {
      const start = 4 * y * on.width, end = start + 4 * 256;
      if (!on.data.subarray(start, end).equals(changed.data.subarray(start, end)))
        throw new Error(`${changed.path} parameters affected the texture strip on row ${y}`);
    }
  }
}

// Two of four particles are alive and in front of the eye. The near one hides a corner of the far one.
function sprites(load) {
  const [on, off, again] = ['on', 'off', 'again'].map(name => load(`sprites-${name}`, 192, 128));
  const green = [0, 255, 0, 255], red = [255, 0, 0, 255], black = [0, 0, 0, 255];
  toggled([on, off, again], [40, 20, 100, 76], 200);
  // They moved by .125 in two steps, which is 12 pixels.
  for (const [x, y, colour] of [[26, 18, green], [118, 78, green], [122, 78, red], [118, 82, red], [166, 110, red],
    [22, 48, black], [170, 80, black], [30, 100, black], [150, 30, black]])
    checkPixel(on, x, y, colour, 'sorted sprite');
  for (const [x, y] of [[60, 40], [150, 100]]) checkPixel(off, x, y, black, 'no particles');
}

// The draw order of one frame. The host surface shows the wall behind it with swapped channels, so the glass in front
// of both shows whether the scene copy was made too early.
function order(folder, load) {
  const get = (name, ...extent) => load('order-' + name, ...extent), one = sdr(1), glass = sdr(.96);
  const red = [one, 0, 0, 255], green = [0, one, 0, 255], blue = [0, 0, one, 255], black = [0, 0, 0, 255];
  const mostly = (image, x, y, channel, what) => {
    const seen = [...image.data.subarray(4 * (y * image.width + x), 4 * (y * image.width + x) + 3)];
    if (Math.abs(seen[channel] - glass) > 2 || seen.some((v, c) => c !== channel && v > 2))
      throw new Error(`${image.path} expected ${what} at (${x},${y}), got ${seen}`);
  };
  const zero = get('zero-copies'), single = get('one-copy'), two = get('two-copies'), before = get('opaque-before-glass');
  for (const image of [zero, single, two, before]) {
    checkPixel(image, 30, 200, red, 'wall');
    checkPixel(image, 60, 60, blue, 'cutout');
    checkPixel(image, 104, 60, red, 'hole of the cutout');
  }
  checkPixel(zero, 240, 128, red, 'wall without the host surface');
  for (const image of [single, two]) checkPixel(image, 192, 128, green, 'host surface');
  checkPixel(single, 320, 128, red, 'wall without glass');
  mostly(two, 270, 128, 1, 'the host surface through glass');
  mostly(two, 320, 128, 0, 'the wall through glass');
  mostly(before, 270, 128, 0, 'the wall through glass');
  compare(zero, get('zero-again'), 0);
  compare(two, get('two-again'), 0);

  toggled(['on', 'off', 'again'].map(name => get('depth-recovery-' + name)), [150, 80, 180, 160], 4, .05);

  const reversed = get('depth-reversed'), standard = get('depth-standard');
  compare(reversed, standard, 1);
  // The blue card goes through the wall. Only its near half shows.
  for (const image of [reversed, standard]) {
    checkPixel(image, 50, 60, red, 'wall before the far half');
    checkPixel(image, 75, 60, red, 'wall before the far half');
    mostly(image, 270, 128, 1, 'the host surface through glass');
  }

  const [first, still, moved, held, back] = ['first', 'still', 'moved', 'held', 'back'].map(name => get('pages-refresh-' + name));
  compare(first, still, 0);
  compare(moved, held, 0);
  toggled([first, moved, back], [70, 90, 130, 150], 30, .15);
  for (let y = 0; y < 256; ++y)
    if (!first.data.subarray(4 * (384 * y + 200), 4 * 384 * (y + 1)).equals(moved.data.subarray(4 * (384 * y + 200), 4 * 384 * (y + 1))))
      throw new Error(`${moved.path} moved the shadow on the other page in row ${y}`);

  // Layers in the order of the mesh, with their distance towards the first camera.
  const layers = [[[1, 0, 0], .3], [[0, 1, 0], -.3], [[0, 0, 1], .1], [[1, 1, 1], -.1]];
  const blend = list => [...list.reduce((under, [colour]) => under.map((v, c) => .5 * v + .5 * colour[c]), [0, 0, 0]).map(sdr), 255];
  const farFirst = side => layers.toSorted((a, b) => side * (a[1] - b[1]));
  const front = get('draw-order-front'), behind = get('draw-order-back');
  for (const [x, y] of [[192, 128], [140, 90], [250, 170]]) {
    checkPixel(front, x, y, blend(farFirst(1)), 'layers from the front');
    checkPixel(behind, x, y, blend(farFirst(-1)), 'layers from behind');
    checkPixel(get('draw-order-unsorted'), x, y, blend(layers), 'layers as authored');
  }
  compare(front, get('draw-order-front-again'), 0);

  for (const samples of [1, 4]) {
    const [both, cutout, strip, again] = ['both', 'cutout', 'strip', 'again'].map(name => get(`thin-cutout-${samples}-${name}`));
    compare(both, again, 0);
    for (const image of [both, cutout]) {
      checkPixel(image, 60, 60, blue, 'cutout');
      checkPixel(image, 104, 60, black, 'hole of the cutout');
    }
    // If the strip were drawn twice, its integrated light would exceed its width.
    for (const image of [both, strip]) for (const y of [90, 128, 160]) wireEnergy(image, 150, y, .375);
    checkPixel(strip, 60, 60, black, 'no cutout');
    checkPixel(cutout, 150, 128, black, 'no strip');
  }

  const [off, on, after, without] = ['off', 'on', 'again', 'without'].map(name => get('external-last-pass-' + name));
  toggled([on, off, after], [8, 8, 48, 32], 100);
  checkPixel(on, 28, 20, [0, 255, 255, 255], 'mark of the host');
  compare(off, without, 0);
  compare(off, two, 0);
  if (existsSync(join(folder, 'order-external-last-pass-refused.png'))) throw new Error('A refused frame was shown');

  const grey = name => get('exposure-change-' + name).data[4 * (128 * 384 + 192)];
  const [calm, step, part, settled] = ['calm', 'step', 'part', 'settled'].map(grey);
  if (step < calm + 60 || part >= step || part <= settled || Math.abs(settled - calm) > 2)
    throw new Error(`Exposure expected a bright step that settles, got ${[calm, step, part, settled]}`);

  // After a cut the image equals that of a new pipeline. Without the cut it still contains the previous view.
  const cut = get('temporal-cut-cut'), kept = get('temporal-cut-kept');
  compare(cut, get('temporal-cut-fresh'), 0);
  let trail = 0;
  for (let i = 0; i < cut.data.length; i += 4) if ([0, 1, 2].some(c => Math.abs(cut.data[i + c] - kept.data[i + c]) > 4)) ++trail;
  if (trail < 100) throw new Error(`${kept.path} shows only ${trail} pixels of the earlier camera`);

  for (const turn of [0, 1, 2]) {
    const [loaded, smaller, restored] = [['loaded'], ['smaller', 320, 224], ['restored']]
      .map(([name, ...extent]) => get(`resize-reload-${turn}-${name}`, ...extent));
    checkPixel(loaded, 30, 200, red, 'wall');
    checkPixel(smaller, 20, 175, red, 'wall');
    checkPixel(restored, 30, 200, red, 'wall');
    if (turn) for (const name of ['loaded', 'restored']) compare(get(`resize-reload-0-${name}`), get(`resize-reload-${turn}-${name}`), 0);
  }

  const linear = code => (code /= 255) <= .04045 ? code / 12.92 : ((code + .055) / 1.055) ** 2.4;
  const brown = [...[200, 100, 50].map(code => sdr(linear(code))), 255], image = get('unsupported-format-plain');
  checkPixel(image, 30, 200, brown, 'ordinary image');
  compare(image, get('unsupported-format-again'), 0);
  if (existsSync(join(folder, 'order-unsupported-format-foreign.png'))) throw new Error('A refused image was drawn');
  // Only a build with the transcoder has this picture.
  if (existsSync(join(folder, 'order-unsupported-format-converted.png'))) compare(image, get('unsupported-format-converted'), 2);
}

function weather(load) {
  for (const samples of [1, 4]) {
    const get = (name, ...extent) => load(`weather-${samples}-${name}`, ...extent);
    const dry = get('dry'), wet = get('wet'), covered = get('covered'), moved = get('moved');
    compare(dry, get('clear'), 0);
    compare(covered, get('restored'), 0);
    // Without sunlight shadows, swapping the roof moves only the dry half.
    const red = (image, x, y = 210) => image.data[4 * (y * image.width + x)];
    for (const [image, x] of [[wet, 64], [covered, 64], [moved, 320]])
      if (Math.abs(red(dry, x) - red(image, x)) > 2)
        throw new Error(`${image.path} roof did not shelter x=${x}`);
    if (red(dry, 320) - red(wet, 320) < 8 || red(covered, 320) - red(dry, 320) < 20 ||
        red(moved, 64) - red(dry, 64) < 20)
      throw new Error(`${covered.path} wet or snowy ground missing outside the roof`);
    // Water alone darkens the open half of the floor and leaves the half below the roof.
    const water = get('water-on'), drained = get('water-off');
    toggled([water, drained, get('water-again')], [300, 200, 360, 230], 8);
    compare(drained, dry, 0);
    if (Math.abs(red(dry, 64) - red(water, 64)) > 2) throw new Error(`${water.path} roof did not shelter x=64`);
    const mist = get('mist'), dust = get('dust');
    if (red(mist, 280, 96) - red(dry, 280, 96) < 10 || red(dust, 280, 96) - red(dry, 280, 96) < 10 ||
        red(dust, 280, 96) - dust.data[4 * (96 * dust.width + 280) + 2] < 15)
      throw new Error(`${dust.path} expected bright mist and amber airborne dust against the sky`);
    const air = get('air'), rain = get('rain'), tick = get('tick'), snow = get('flakes');
    compare(tick, get('rejected'), 0);
    compare(rain, get('replay'), 0);
    const changed = (a, b) => {
      let count = 0;
      for (let i = 0; i < a.data.length; i += 4)
        if (Math.abs(a.data[i] - b.data[i]) > 4) ++count;
      if (count < 100) throw new Error(`${a.path} vs ${b.path} only ${count} visible changes`);
    };
    changed(rain, air);
    changed(tick, rain);
    changed(snow, rain);
    // Drops fall beside the roof alone. The low part of the view is floor in both pictures, so nothing else changes there.
    const low = [[0, 160, 192, 256], [192, 160, 384, 256]], other = get('rain-moved');
    for (const [image, open] of [[rain, 1], [other, 0]]) {
      const [covered, wetted] = [low[1 - open], low[open]].map(area => changedPixels(image, air, area, 4));
      if (wetted < 300 || 3 * covered > wetted)
        throw new Error(`${image.path} shows ${covered} pixels of drops below the roof and ${wetted} beside it`);
    }
    if (samples === 1) changed(snow, get('parallel'));
    else compare(snow, get('parallel-rejected'), 0);
    const resized = get('resized', 307, 209);
    let bright = 0, dark = 0;
    for (let i = 0; i < resized.data.length; i += 4) {
      if (resized.data[i] > 80) ++bright;
      if (resized.data[i] < 60) ++dark;
    }
    if (bright < 5000 || dark < 5000)
      throw new Error(`${resized.path} missing ground or sky after resize`);
  }
}

// One grey material in four layers, automatic, sealed, porous and foliage from the left, and beside them a surface that goes
// from sealed to porous.
function weatherLayers(load) {
  const get = name => load('weather-layers-' + name);
  // The mean green of 128 rows.
  const mean = (image, x, half = 4) => {
    let sum = 0;
    for (let y = 64; y < 192; ++y)
      for (let dx = -half; dx < half; ++dx) sum += image.data[4 * (y * image.width + x + dx) + 1];
    return sum / (256 * half);
  };
  const places = {automatic: 12, sealed: 60, between: 84, porous: 108, foliage: 168, left: 200, right: 376};
  const read = name => {
    const image = get(name);
    return {path: image.path, ...Object.fromEntries(Object.entries(places).map(([place, x]) => [place, mean(image, x)]))};
  };
  const expect = (ok, image, text) => { if (!ok) throw new Error(`${image.path} ${text}: ${JSON.stringify(image)}`); };
  const dry = read('dry'), wet = read('wet'), shine = read('shine'), unstated = read('unstated');
  compare(get('dry'), get('drained'), 0); // Without water the setting changes nothing.
  for (const place of Object.keys(places))
    expect(Math.abs(dry[place] - dry.sealed) < 1, dry, 'does not show one grey');
  for (const place of ['automatic', 'sealed', 'foliage', 'left'])
    expect(wet[place] > .9 * dry.sealed, wet, `${place} took in water`);
  expect(wet.porous < .8 * dry.sealed && wet.right < .8 * dry.sealed, wet, 'the porous ground stayed light');
  expect(wet.between > wet.porous + 8 && wet.between < wet.sealed - 8, wet, 'two layers do not blend');
  expect(shine.sealed > shine.foliage + 20, shine, 'the foliage got a film of water');
  for (const place of ['automatic', 'between', 'porous', 'foliage'])
    expect(Math.abs(unstated[place] - unstated.sealed) < 6, unstated, 'layers without a statement differ');
  // Thin snow lies in the low parts of a material first. The ground below it is dark.
  const low = get('low'), high = get('high'), more = mean(low, 288, 88) - mean(high, 288, 88);
  if (more < 20) throw new Error(`${low.path} is only ${more} codes brighter with snow than ${high.path}`);
}

// Rain in the window, alone and beside a target whose rain and mist go through the same buffers.
function weatherPair(load) {
  const get = name => load('weather-pair-' + name), alone = get('alone');
  compare(alone, get('last'), 0);
  compare(alone, get('first'), 0);
  leavesMark(alone, get('dropless'), [0, 0, 384, 256], 4, .001);
}

// Mist lit only by a sky image, in a pipeline that starts with one or four samples and switches to the other count.
function weatherSamples(load) {
  const get = (start, name) => load(`weather-samples-${start}-${name}`);
  for (const start of [1, 4]) {
    const mist = get(start, 'mist');
    toggled([mist, get(start, 'clear'), get(start, 'back')], [250, 20, 380, 100], 40);
    compare(mist, get(5 - start, 'other'), 0);
    checkPixel(mist, 300, 40, [147, 154, 162, 255], 'mist as bright as the sky around it');
  }
}

// Fog, rain, smoke and the sky are each disabled alone. Every one has to make a visible difference.
function underSky(load) {
  const get = name => load('weather-sky-' + name);
  // The views without one of them show the moment of `held`, a sixteenth of a second after `all`.
  const held = get('held'), whole = [0, 0, 384, 256];
  leavesMark(held, get('fogless'), whole, 4, .2);
  leavesMark(held, get('dry'), whole, 4, .2);
  leavesMark(held, get('skyless'), whole, 8, .5);
  leavesMark(held, get('smokeless'), [262, 150, 310, 200], 8, .3);
  leavesMark(get('all'), held, whole, 4, .001);
}

function stormyNight(load) {
  const get = name => load('weather-night-' + name);
  const strike = get('strike'), dark = get('dark'), whole = [0, 0, 384, 256];
  leavesMark(get('stars'), get('starless'), [192, 0, 384, 150], 8, .002);
  leavesMark(strike, dark, whole, 8, .5);
  leavesMark(get('fading'), dark, whole, 8, .2);
  // The channel of the lightning bolt is beside the roof.
  leavesMark(strike, get('unlined'), [192, 0, 260, 165], 40, .015);
}

// The picture of the offscreen view fills the window.
function heatAndSparks(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`volume-target-${samples}-${name}`, 192, 128);
    const fire = get('fire'), sparks = get('sparks');
    const flame = [84, 62, 108, 78], above = [76, 24, 116, 78], around = [56, 0, 136, 90];
    compare(get('off'), get('clear'), 0);
    leavesMark(fire, get('off'), flame, 8, .5);
    leavesMark(sparks, fire, around, 8, .002);
    const haze = get('haze'), both = get('both');
    leavesMark(haze, fire, above, 8, .02);
    leavesMark(both, sparks, above, 8, .02);
    leavesMark(both, haze, around, 8, .002);
  }
}

// Heat bends the bars above a fire, in the view of the window and through a pane of glass before it.
function heatBehindGlass(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`volume-heat-${samples}-${name}`);
    const flame = [168, 124, 216, 156], above = [152, 48, 232, 156], beside = [0, 0, 120, 256];
    compare(get('off'), get('clear'), 0);
    for (const glass of ['', 'glass-']) {
      const cool = get(glass + 'cool'), haze = get(glass + 'haze');
      leavesMark(cool, get(glass + 'off'), flame, 8, .5);
      leavesMark(haze, cool, above, 8, .02);
      const far = changedPixels(haze, cool, beside, 2);
      if (far) throw new Error(`${haze.path} bends ${far} pixels beside the volume`);
    }
  }
}

// Smoke that was there a frame before does not dim the sparks that leave the box of a fire.
function sparksOutside(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`volume-sparks-${samples}-${name}`);
    const above = [140, 60, 244, 130], fresh = get('fresh'), quiet = get('quiet'); // The box ends at row 137.
    leavesMark(get('smoke'), quiet, above, 40, .8);
    leavesMark(fresh, quiet, above, 24, .004);
    compare(get('after'), fresh, 0);
  }
}

// A static camera accumulates frames. An extinguished fire must leave no trace in the history.
function stillVolumes(load) {
  const get = name => load('volume-still-' + name);
  const empty = get('empty'), fire = get('fire'), flame = [172, 138, 194, 162], around = [140, 40, 196, 180];
  leavesMark(fire, empty, flame, 8, .3);
  fire.alone = true; // After that many steps the gas differs by rounding.
  const gone = get('gone'), ghost = changedPixels(gone, empty, around, 2);
  if (ghost) throw new Error(`${gone.path} still shows the fire on ${ghost} pixels`);
  leavesMark(get('held'), empty, flame, 8, .3);
  get('again');
}

function upscaleVolumes(load) {
  for (const profile of ['forward', 'reverse']) {
    const get = name => load(`upscale-volumes-${profile}-${name}`);
    const off = get('off'), cold = get('cold'), warm = get('warm');
    const hold = get('hold'), sparks = get('sparks'), rising = get('rising');
    compare(off, get('clear'), 0);
    // The front cyan pane is drawn after the smoke. The rear blue pane
    // must survive the opaque snapshot and the interruption of blending.
    for (const image of [off, cold, warm, hold, sparks, rising]) {
      checkPixel(image, 116, 150, [0, 0, 0, 255], 'outside the gas');
      const front = 4 * (128 * image.width + 207);
      const back = 4 * (128 * image.width + 169);
      if (image.data[front + 1] < 130 || image.data[front + 2] < 130 ||
          image.data[back + 2] < 130 || image.data[back + 1] > 45)
        throw new Error(`${image.path} missing tinted glass around the volume`);
    }
    let lit = 0, changed = 0;
    for (let y = 138; y < 162; ++y)
      for (let x = 178; x < 195; ++x) {
        const i = 4 * (y * off.width + x);
        if (off.data[i] > 2) throw new Error(`${off.path} fire present without the source`);
        if (cold.data[i] > 80 && cold.data[i] > cold.data[i + 2] + 25) ++lit;
        if (Math.abs(warm.data[i] - cold.data[i]) > 4) ++changed;
      }
    if (lit < 50 || changed < 30)
      throw new Error(`${cold.path} only ${lit} warm pixels and ${changed} changes`);
  }
}

function volumes(load) {
  for (const profile of ['1-full', '4-full', '1-reduced']) {
    const get = name => load(`volume-${profile}-${name}`);
    const off = get('off'), first = get('first'), next = get('next');
    compare(off, get('clear'), 0);
    compare(first, get('reset'), 0);
    compare(next, get('hold'), 0);
    compare(next, get('rejected'), 0);
    // The burner projects to x=173..211, y=150. A foreground screen
    // spans x=197..217 and must occlude the right part of the flame.
    for (const image of [off, first, next]) {
      checkPixel(image, 205, 150, [0, 188, 188, 255], 'screen in front of burner');
      checkPixel(image, 116, 150, [0, 0, 0, 255], 'black wall beyond the volume');
    }
    let lit = 0, changed = 0;
    for (let y = 138; y < 162; ++y)
      for (let x = 168; x < 195; ++x) {
        const i = 4 * (y * off.width + x);
        if (off.data[i] > 2) throw new Error(`${off.path} visible fire without a source`);
        if (first.data[i] > 80 && first.data[i] > first.data[i + 2] + 25) ++lit;
        if (Math.abs(next.data[i] - first.data[i]) > 4) ++changed;
      }
    if (lit < 70 || changed < 40)
      throw new Error(`${first.path} only ${lit} warm pixels and ${changed} changed on the next step`);
  }
  for (const samples of [1, 4]) {
    const get = name => load(`volume-glass-${samples}-${name}`);
    compare(get('solid'), get('blocked'), 0);
    const empty = get('empty'), behind = get('behind'), front = get('front'), both = get('both');
    // Both burners fit entirely on their own half. Adding the other one
    // must not change the first flame or composite it twice.
    const lit = [0, 0];
    for (let i = 0; i < both.data.length; i += 4) {
      const side = Number(i / 4 % both.width >= both.width / 2);
      const expected = side ? front : behind;
      const absent = side ? behind : front;
      for (let c = i; c < i + 4; ++c)
        if (both.data[c] !== expected.data[c] || absent.data[c] !== empty.data[c])
          throw new Error(`${both.path} changed the other flame at pixel ${i / 4}`);
      if (both.data[i] > 80 && both.data[i] > both.data[i + 2] + 25) ++lit[side];
    }
    if (lit.some(count => count < 70))
      throw new Error(`${both.path} only ${lit[0]} warm pixels behind glass and ${lit[1]} in front`);
    compare(behind, get('clipped'), 0);
    compare(empty, get('clear'), 0);
    mixedTransmission(name => load(`volume-order-${samples}-${name}`));
  }
}

function mixedTransmission(get) {
  const blend = get('blend'), mixed = get('blend-glass');
  const right = get('right'), rightEmpty = get('right-empty');
  const left = get('left'), panes = get('panes');
  // The pane on the right spans x=212..367. Switching it on must preserve
  // both a plume over an ordinary blend and one in front of the left pane.
  const same = (a, b, x0, x1, y0, y1) => {
    for (let y = y0; y < y1; ++y)
      for (let x = x0; x < x1; ++x) {
        const i = 4 * (y * a.width + x);
        for (let c = i; c < i + 4; ++c)
          if (a.data[c] !== b.data[c])
            throw new Error(`${a.path} vs ${b.path} changed the composite at (${x},${y})`);
      }
  };
  same(blend, mixed, 0, 192, 0, 256);
  same(left, panes, 0, 192, 0, 256);
  compare(left, get('left-again'), 0);
  // At alpha one the only source of light from behind the blended pane
  // is the transmission copy. Compare inside the edges at both sample counts.
  same(right, get('blended'), 224, 344, 48, 208);
  same(rightEmpty, get('blended-empty'), 224, 344, 48, 208);

  // The left blend must stay in front of its pane when a fire on the right
  // enters the copy. Neither the blend nor a distant blended reader on the
  // left may keep that fire out of the near pane's transmission.
  const overlay = get('left-overlay'), overlayFire = get('left-overlay-fire');
  const rightOnly = get('right-only'), reader = get('left-reader');
  const open = get('two-open'), window = get('two-window');
  checkPixel(open, 300, 60, [0, 0, sdr(.15), 255], 'blue wall with the right window removed');
  same(open, window, 0, 192, 0, 256);
  compare(open, get('two-recovered'), 0);
  same(rightOnly, window, 192, 384, 0, 256);
  same(overlay, overlayFire, 0, 192, 0, 256);
  same(rightOnly, overlayFire, 192, 384, 0, 256);
  same(rightOnly, reader, 192, 384, 0, 256);
  checkPixel(overlay, 96, 128, [0, sdr(.65)], 'green blend in front of far glass');

  // Show that each control really changes the intended region. Probe the
  // green blend and the blue wall well away from the burners and pane edges.
  const base = get('blend-empty');
  checkPixel(base, 70, 60, [0, sdr(.65), sdr(.15 * .35), 255], 'ordinary blend over blue wall');
  checkPixel(rightEmpty, 70, 60, [0, 0, sdr(.15), 255], 'unobstructed wall');
  for (const [image, plain, x, channel] of [[mixed, blend, 320, 1], [left, rightEmpty, 70, 2],
    [panes, left, 320, 2], [rightEmpty, left, 320, 2], [overlay, rightOnly, 70, 2], [reader, rightOnly, 70, 2]]) {
    const i = 4 * (60 * image.width + x) + channel;
    if (image.data[i] >= plain.data[i]) throw new Error(`${image.path} missing tinted pane at (${x},60)`);
  }
  for (const [image, x] of [[blend, 128], [left, 128], [right, 256], [mixed, 256], [rightOnly, 256], [open, 144]]) {
    let lit = 0;
    for (let y = 100; y < 160; ++y)
      for (let column = x - 24; column < x + 24; ++column) {
        const i = 4 * (y * image.width + column);
        if (image.data[i] > 80 && image.data[i] > image.data[i + 2] + 25) ++lit;
      }
    if (lit < 70) throw new Error(`${image.path} only ${lit} warm pixels around x=${x}`);
  }
}

function fog(load) {
  // For a uniform medium the transmitted fraction is exp(-extinction * distance).
  function uniform(image, extinction, ambient) {
    for (const [direction, depth] of [[-1, 3], [1, 1.5], [0, 6]]) {
      const x = Math.floor(image.width / 2 + direction * .28 * image.height);
      const y = direction ? Math.floor(image.height / 2) : 8;
      const length = Math.hypot((x + .5 - image.width / 2) / image.height,
        (y + .5 - image.height / 2) / image.height, 1) * depth;
      const t = Math.exp(-extinction * length);
      const red = direction ? t : 0, white = direction < 0 ? t : 0;
      const blue = ambient ? 1 - t : 0;
      checkPixel(image, x, y, [sdr(red), sdr(white + .25 * blue), sdr(white + blue), 255],
        direction < 0 ? 'wall' : direction > 0 ? 'card' : 'background');
    }
  }
  for (const samples of [1, 4]) {
    const get = name => load(`fog-${samples}-${name}`);
    const off = get('off'), ambient = get('ambient'), patch = get('patch');
    uniform(off, 0, false);
    uniform(get('thin'), .24, false);
    uniform(get('dense'), .64, false);
    uniform(ambient, .64, true);
    uniform(load(`fog-${samples}-resized`, 307, 209), .64, true);
    compare(off, get('clear'), 0);
    compare(ambient, get('rejected'), 0);
    compare(ambient, get('restored'), 0);
    compare(patch, get('cut'), 0);
    compare(patch, get('resumed'), 0);
    for (const image of [patch, get('hold'), get('warm'), get('move')]) {
      const x = image.path.endsWith('-move.png') ? 97 : 120;
      const i = 4 * (128 * image.width + x);
      if (off.data[i] - image.data[i] < 30)
        throw new Error(`${image.path} local fog did not dim the wall at (${x},128)`);
      checkPixel(image, 192, 128, [188, 188, 188, 255], 'wall outside the local fog');
    }
  }
}

function upscaleAir(load) {
  function changed(a, b, y0, y1, minimum) {
    let count = 0;
    for (let i = y0 * a.width * 4; i < y1 * a.width * 4; i += 4) {
      if (Math.abs(a.data[i] - b.data[i]) > 4 || Math.abs(a.data[i + 1] - b.data[i + 1]) > 4 ||
          Math.abs(a.data[i + 2] - b.data[i + 2]) > 4) ++count;
    }
    if (count < minimum)
      throw new Error(`${a.path} vs ${b.path} only ${count} changed pixels in rows ${y0}–${y1 - 1}`);
  }
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...extent) => load(`upscale-air-${profile}-${name}`, ...extent);
    const day = get('day'), night = get('night');
    changed(day, night, 0, 72, 1500);
    compare(day, get('restored'), 2);
    const off = get('off'), clear = get('clear'), high = get('high');
    checkPixel(off, 192, 36, [0, 0, 0, 255], 'sky disabled');
    compare(off, get('disabled'), 2);
    changed(off, clear, 0, 72, 1500);
    changed(clear, high, 0, 72, 1500);
    const drift = get('drift'), cut = get('cut'), low = get('low'), held = get('held');
    changed(high, drift, 0, 72, 100);
    changed(high, cut, 0, 72, 100);
    changed(cut, low, 0, 72, 1500);
    for (const image of [day, clear, high, drift, cut, low, held, get('small', 381, 256)]) {
      let lit = 0;
      for (let i = 0; i < 4 * 72 * image.width; i += 4)
        if (image.data[i] + image.data[i + 1] + image.data[i + 2] > 30) ++lit;
      if (lit < image.width * 36) throw new Error(`${image.path} missing daylight`);
    }
    const dry = get('dry'), wet = get('wet'), mist = get('mist'), rain = get('rain');
    changed(dry, wet, 180, 246, 1500);
    changed(wet, mist, 0, 72, 1500);
    changed(mist, rain, 0, 256, 200);
    changed(rain, get('tick'), 0, 256, 200);
    compare(rain, get('replay'), 2);
    const moving = get('rain-direct');
    changed(moving, get('rain-still'), 0, 256, 200);
    compare(moving, get('rain-retry'), 0);
    compare(get('cut-direct'), get('cut-retry'), 0);
    compare(get('resize-direct'), get('resize-retry'), 0);
  }
}

// Light points round the light of the probes by a code or more in at least 7,700 pixels of the native pictures. Two
// programs that look for probes at every pixel differ in a last bit at most.
function readsPoints(points, pixel) {
  let other = 0;
  for (let i = 0; i < points.data.length; i += 4) other += !points.data.subarray(i, i + 3).equals(pixel.data.subarray(i, i + 3));
  if (other < 2000) throw new Error(`${points.path} read the probes at every pixel, ${other} pixels differ`);
}

function upscaleLighting(load) {
  function shade(off, on) {
    // The projected blocker spans x=179 to 227. Measure only the wall.
    let darker = 0;
    for (let y = 90; y < 145; ++y)
      for (let x = 152; x < 178; ++x) {
        const i = 4 * (y * on.width + x) + 1;
        if (off.data[i] - on.data[i] > 4) ++darker;
      }
    if (darker < 70) throw new Error(`${on.path} only ${darker} receiver pixels darkened`);
    const control = 4 * (120 * on.width + 90);
    if (off.data[control] < 100 || Math.abs(on.data[control] - off.data[control]) > 2)
      throw new Error(`${on.path} altered the distant receiver`);
  }

  for (const profile of ['forward', 'reverse']) {
    const get = name => load(`upscale-lighting-${profile}-${name}`);
    const clear = get('clear'), fogged = get('fog');
    compare(clear, get('restored'), 2);
    // Invert the display transform on the clear wall, then predict the
    // transmitted fraction at the same camera-space distance in absorbing fog.
    for (const x of [100, 140, 280]) {
      const i = 4 * (128 * clear.width + x);
      const mapped = Math.pow((clear.data[i] / 255 + .055) / 1.055, 2.4);
      const distance = 3 * Math.hypot((x + .5 - clear.width / 2) / clear.height, .5 / clear.height, 1);
      const expected = sdr(mapped / (1 - mapped) * Math.exp(-.64 * distance));
      checkPixel(fogged, x, 128, [expected, expected, expected, 255], 'absorbing fog on the receiver');
    }
    shade(clear, get('ambient'));
    const sun = get('sun');
    shade(sun, get('contact'));
    shade(sun, get('combined'));
    const dark = get('dark');
    for (let i = 0; i < dark.data.length; i += 4)
      if (Math.max(...dark.data.subarray(i, i + 3)) > 2)
        throw new Error(`${dark.path} direct lighting or visible emitter`);
    for (const name of ['probes', 'both', 'pixel', 'trace']) {
      const image = get(name);
      const i = 4 * (128 * image.width + 122);
      if (image.data[i] - image.data[i + 2] < 35)
        throw new Error(`${image.path} missing warm bounce on the left`);
    }
    readsPoints(get('trace'), get('pixel'));
  }
  // Red light from a shelf, on the wall above it. Another view worked out light of its own in between.
  toggled(['kept', 'kept-off', 'kept-again'].map(name => load(`upscale-lighting-${name}`)), [142, 134, 242, 156], 8);
}

function lightPoints(load) {
  readsPoints(load('points-play-probes'), load('points-play-pixel'));
  // The card is 2.8 m from the eye. Check the lit receiver beside its inner
  // edge, excluding the silhouette. The old position must clear at once.
  function shade(off, on, side) {
    const scale = on.height / 2.8;
    const edge = Math.floor(on.width / 2 + side * (.58 - .26) * scale);
    const row = Math.floor(on.height / 2 - .12 * scale);
    const card = Math.floor(on.width / 2 + side * .58 * scale);
    for (const image of [off, on]) {
      const i = 4 * (row * image.width + card);
      if (Math.max(...image.data.subarray(i, i + 3)) > 2)
        throw new Error(`${image.path} wall overwrote the near card at (${card},${row})`);
    }
    let darker = 0;
    for (let y = row - 23; y < row + 23; ++y) {
      for (let gap = 2; gap < 18; ++gap) {
        const x = edge - side * gap;
        const i = 4 * (y * on.width + x) + 1;
        if (off.data[i] - on.data[i] > 4) ++darker;
      }
      const old = Math.floor(on.width / 2 - side * .58 * scale);
      const i = 4 * (y * on.width + old) + 1;
      if (off.data[i] < 100 || Math.abs(off.data[i] - on.data[i]) > 2)
        throw new Error(`${on.path} stale shade on the far receiver at (${old},${y})`);
    }
    if (darker < 70) throw new Error(`${on.path} only ${darker} pixels of shade beside the card`);
  }
  for (const samples of [1, 4]) {
    const get = (name, ...size) => load(`points-${samples}-${name}`, ...size);
    const off = get('off'), first = get('first');
    compare(off, get('cold'), 0); // Per-pixel horizon shading reads the previous field.
    compare(first, get('fallback'), 0);
    compare(first, get('restored'), 0);
    shade(off, first, 1);
    shade(off, get('warm'), 1);
    shade(get('clear'), get('move'), -1);
    shade(get('small', 307, 209), get('resized', 307, 209), 1);
    const dark = get('dark');
    for (let i = 0; i < dark.data.length; i += 4)
      if (Math.max(...dark.data.subarray(i, i + 3)) > 2)
        throw new Error(`${dark.path} direct lighting or visible emitter`);
    for (const name of ['probes', 'both', 'pixel', 'trace']) {
      const image = get(name);
      const i = 4 * (128 * image.width + 122);
      if (image.data[i] - image.data[i + 2] < 35)
        throw new Error(`${image.path} missing warm bounce on the left`);
    }
    readsPoints(get('trace'), get('pixel'));
    if (samples === 1) {
      const cut = get('cut', 641, 360), hold = get('hold', 641, 360);
      for (const image of [cut, hold]) {
        const wall = 4 * (180 * image.width + 222);
        const card = 4 * (180 * image.width + 395);
        if (image.data[wall] < 100 || image.data[wall] - image.data[card] < 60)
          throw new Error(`${image.path} missing dark card or lit receiver`);
      }
    }
  }
}

function upscaleSamples(load) {
  const get = name => load('upscale-samples-' + name);
  const native = get('native'), normalized = get('normalized'), retained = get('retained');
  const scaled = get('scaled'), initial = get('initial');
  compare(native, get('restored'), 0);
  compare(native, get('saved'), 0);
  compare(native, retained, 0);
  compare(retained, get('retained-off'), 0);
  compare(normalized, get('normalized-again'), 0);
  compare(initial, get('again'), 0);
  compare(scaled, get('cutouts'), 0);
  for (const image of [native, normalized, scaled, initial, get('held')]) {
    checkPixel(image, 77, 64, [0, 0, 0, 255], 'mask hole');
    checkPixel(image, 236, 117, [188, 0, 0, 255], 'red foreground');
    const card = 4 * (64 * image.width + 46);
    const blend = 4 * (117 * image.width + 110);
    if (image.data[card] < 180 || image.data[card + 1] < 170 || image.data[card + 2] < 180 ||
        image.data[blend + 1] - image.data[blend] < 20 || image.data[blend] < 140)
      throw new Error(`${image.path} missing the opaque stripe or its translucent green overlay`);
  }
  // With the 4x-only program disabled the hidden magenta still enters
  // ordinary bilinear filtering on the white side of the alpha threshold.
  for (const image of [native, normalized])
    checkPixel(image, 58, 64, [188, 166, 188, 255], 'ordinary cutout filter');
  // Count intermediate red values only where the slanted edge crosses
  // black holes. In the 1x view every pixel here is solid red or clear.
  for (const image of [native, normalized]) {
    let edge = 0;
    for (let y = 65; y < 170; ++y) {
      for (let x = 200; x < 280; ++x) {
        if (x >= 220 && x < 263) continue;
        const i = 4 * (y * image.width + x);
        if (image.data[i] > 4 && image.data[i] < 184) ++edge;
      }
    }
    if (image === native ? edge < 30 : edge !== 0)
      throw new Error(`${image.path} got ${edge} partially covered pixels at the red edge`);
  }
}

function upscaleClusters(load) {
  function primary(image, x, y, channel) {
    const i = 4 * (y * image.width + x);
    const rgb = image.data.subarray(i, i + 3);
    if (rgb.some((n, k) => k === channel ? n < 100 : n > 4))
      throw new Error(`${image.path} failed cluster cut at (${x},${y}), RGB ${[...rgb]}`);
  }
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...extent) => load(`upscale-clusters-${profile}-${name}`, ...extent);
    const native = get('native'), scaled = get('scaled'), fine = get('fine'), moved = get('moved');
    // At 6.75 pixels the fine red quad fits only the native camera.
    // The FSR camera sees the coarse green triangle on its smaller grid.
    for (const image of [native, fine, get('held')]) {
      primary(image, 192, 128, 0);
      primary(image, 124, 70, 0);
    }
    primary(scaled, 192, 128, 1);
    primary(scaled, 124, 70, -1);
    primary(get('ordinary'), 192, 128, 2);
    primary(moved, 124, 70, -1);
    primary(moved, 304, 70, 0);
    compare(native, get('disabled'), 0);
    compare(fine, get('restored'), 2);
    compare(scaled, get('again'), 2);
    for (const name of ['resized', 'warm']) primary(get(name, 307, 209), 153, 104, 0);
  }
}

function clusters(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`clusters-${samples}-${name}`);
    const fine = get('fine'), coarse = get('coarse'), ordinary = get('ordinary'), moved = get('moved');
    compare(fine, get('restored'), 0);
    compare(fine, get('repeat'), 0);
    const channel = (frame, x, y, primary) => {
      const i = 4 * (y * frame.width + x);
      const rgb = frame.data.subarray(i, i + 3);
      if (rgb.some((n, k) => k === primary ? n < 100 : n > 4))
        throw new Error(`${frame.path} failed cluster cut at (${x},${y}), RGB ${[...rgb]}`);
    };
    // Two levels and the fallback have different tints and silhouettes.
    channel(fine, 124, 70, 0);
    channel(coarse, 192, 128, 1);
    channel(coarse, 124, 70, -1);
    channel(ordinary, 192, 128, 2);
    channel(moved, 124, 70, -1);
    channel(moved, 304, 70, 0);

    const pane = get('glass'), triangle = get('triangle'), shift = get('shift');
    compare(pane, get('glass-again'), 0);
    checkPixel(get('opaque'), 118, 128, [0, 0, 0, 255], 'ordinary opaque material');
    checkPixel(pane, 118, 128, [0, 0, sdr(.96), 255], 'transmission through the clustered pane');
    checkPixel(shift, 118, 128, [0, sdr(.96), 0, 255], 'updated wall behind the pane');
    const distance = x => [sdr(.6 * Math.hypot((x + .5 - 192) / 256, .5 / 256, 1)), sdr(.6 * .5 / 256), 0, 255];
    checkPixel(pane, 218, 128, distance(218), 'clustered host reading the depth copy');
    checkPixel(shift, 218, 128, [0, 188, 0, 255], 'displaced cluster uncovered the green wall');
    checkPixel(triangle, 266, 128, distance(266), 'coarse host depth copy');
    checkPixel(triangle, 218, 70, [0, 0, 188, 255], 'coarse host silhouette');
    if (samples === 1) {
      for (const image of [get('edge'), get('skin')]) {
        checkPixel(image, 70, 70, [0, 0, 188, 255], 'coarse scattering silhouette');
        if (image.data[4 * (128 * image.width + 118)] < 80)
          throw new Error('Missing clustered scattering surface');
      }
    }

    // Two bodies before a grey wall lean apart. Their clusters are red, and the triangles that a compute pass bends
    // with the same joints are blue. Outlines and shadows are the same, so only red and blue change places.
    const bent = get('bodies'), plain = get('bodies-plain'), leaned = get('bodies-moved'), simple = get('bodies-coarse');
    compare(bent, get('bodies-again'), 0);
    const swapped = {...plain, data: Buffer.from(plain.data)};
    for (let i = 0; i < swapped.data.length; i += 4) {
      swapped.data[i] = plain.data[i + 2];
      swapped.data[i + 2] = plain.data[i];
    }
    compare(bent, swapped, 2);
    const wall = (image, x, y) => {
      const [red, green, blue] = image.data.subarray(4 * (y * image.width + x));
      if (red < 40 || Math.max(red, green, blue) - Math.min(red, green, blue) > 2)
        throw new Error(`${image.path} expected the wall at (${x},${y}), got ${[red, green, blue]}`);
      return red;
    };
    const red = [188, 0, 0, 255], tip = [0, 188, 0, 255];
    for (const [image, on, off] of [[bent, [60, 310], [140, 242]], [leaned, [155, 212], [70, 290]]]) {
      for (const x of on) checkPixel(image, x, 51, red, 'upper edge of a bent body');
      for (const x of off) wall(image, x, 51);
    }
    for (const x of [124, 252]) checkPixel(simple, x, 79, tip, 'coarse cut of a bent body');
    for (const x of [155, 212]) wall(simple, x, 51);
    clusterColours(get, fine, bent);
  }
}

// PictureLayer::clusters: one colour for each cluster, and grey for everything that draws from ordinary triangles.
function clusterColours(get, fine, bent) {
  const at = (image, x, y) => [...image.data.subarray(4 * (y * image.width + x), 4 * (y * image.width + x) + 3)];
  const spread = rgb => Math.max(...rgb) - Math.min(...rgb);
  const expect = (image, x, y, coloured) => {
    const rgb = at(image, x, y);
    if (coloured ? spread(rgb) < 40 : spread(rgb) > 2 || !rgb[0])
      throw new Error(`${image.path} expected ${coloured ? 'the colour of a cluster' : 'grey'} at (${x},${y}), got ${rgb}`);
    return rgb;
  };
  const first = get('layer-fine'), second = get('layer-coarse'), triangles = get('layer-ordinary');
  const one = expect(first, 192, 128, true), other = expect(second, 192, 128, true);
  if (spread(one.map((v, i) => Math.abs(v - other[i]))) < 20) throw new Error(`${second.path} has the colour of the finer cluster`);
  expect(first, 124, 70, true);
  expect(triangles, 192, 128, false);
  compare(fine, get('layer-off'), 0);

  // Skinned bodies are coloured and the wall is grey. Multisampled edges between them have both.
  const layer = get('layer-bodies'), plain = get('layer-bodies-plain');
  let bodies = 0, walls = 0;
  for (let y = 0; y < bent.height; ++y)
    for (let x = 0; x < bent.width; ++x) {
      const [red, green, blue] = at(bent, x, y);
      const body = red > 180 && green + blue < 4;
      if (!body && spread([red, green, blue]) > 2) continue;
      if (body) expect(layer, x, y, true), expect(plain, x, y, false), ++bodies;
      else if (red > 4) expect(layer, x, y, false), ++walls;
    }
  if (bodies < 3000 || walls < 30000) throw new Error(`${layer.path} compared only ${bodies} pixels of bodies and ${walls} of the wall`);
}

function indirect(load) {
  // At z=0 the centres of the panels project onto x=122 and x=262.
  // The proxy rectangles never appear in the visible geometry.
  for (const profile of ['1', '4', '1-pages', '4-pages']) {
    const get = name => load(`indirect-${profile}-${name}`);
    const empty = get('empty'), left = get('left');
    for (let i = 0; i < empty.data.length; i += 4)
      if (empty.data[i] > 2 || empty.data[i + 1] > 2 || empty.data[i + 2] > 2)
        throw new Error(`${empty.path} expected no direct illumination`);
    for (const name of ['blocked', 'back', 'restored']) compare(empty, get(name), 0);
    if (profile === '1') {
      for (const name of ['zero', 'short']) compare(empty, get(name), 0);
      for (const name of ['retained', 'recovered']) compare(left, get(name), 0);
    }
    const panel = (image, onLeft, channel) => {
      const near = 4 * (128 * image.width + (onLeft ? 122 : 262));
      const far = 4 * (128 * image.width + (onLeft ? 262 : 122));
      const value = image.data[near + channel];
      if (value < 50 || value - image.data[far + channel] < 40 ||
          value - image.data[near + (channel + 1) % 3] < 35 ||
          value - image.data[near + (channel + 2) % 3] < 35)
        throw new Error(`${image.path} missing localized ${'RGB'[channel]} indirect light`);
      checkPixel(image, 12, 12, [0, 0, 0, 255], 'uncovered sky');
    };
    panel(left, true, 0);
    panel(get('right'), false, 0);
    panel(get('lamp'), true, 1);
    panel(get('sun'), true, 2);
  }
}

function diffuse(load) {
  const get = name => load('diffuse-' + name);
  const off = get('off'), shared = get('shared');
  compare(off, get('restored'), 0);
  compare(shared, get('retained'), 0);
  // The scene has no direct light. The luminous face points away from
  // the camera. Only the warm bounce should be visible on the receiver.
  for (let i = 0; i < off.data.length; i += 4)
    if (off.data[i] > 2 || off.data[i + 1] > 2 || off.data[i + 2] > 2)
      throw new Error(`${off.path} visible emitter or unexpected direct lighting`);
  const patch = (image, x) => {
    let sum = 0;
    for (let y = 104; y < 152; ++y)
      for (let u = x - 24; u < x + 24; ++u) {
        const i = 4 * (y * image.width + u);
        sum += image.data[i] - image.data[i + 2];
      }
    return sum / (48 * 48);
  };
  for (const image of [get('low'), shared, get('probes'), get('moved')]) {
    const left = patch(image, 122), right = patch(image, 262);
    const moved = image.path.endsWith('diffuse-moved.png');
    const near = moved ? right : left, far = moved ? left : right;
    if (near < 35 || near < far + 10)
      throw new Error(`${image.path} expected warm bounce near the panel, got left ${left} and right ${right}`);
    checkPixel(image, 12, 12, [0, 0, 0, 255], 'uncovered sky');
  }
  // The card spans x=179..227, y=79..155. Compare the receiver along
  // both sides on matched ticks, excluding the silhouette itself.
  for (let tick = 0; tick < 3; ++tick) {
    const control = get('control-' + tick), traced = get('contact-' + tick);
    if (!tick) {
      compare(control, traced, 0); // No per-pixel contact field until the next frame.
      continue;
    }
    let darker = 0;
    for (let y = 84; y < 150; ++y)
      for (let x = 155; x < 251; ++x) {
        if (x >= 178 && x < 228) continue;
        const i = 4 * (y * traced.width + x) + 1;
        if (control.data[i] - traced.data[i] > 4) ++darker;
      }
    if (darker < 70) throw new Error(`${traced.path} only ${darker} pixels of probe contact shade`);
  }
  // A sunlit red shelf that no camera sees lights the wall around x=122, not around x=262. Both have the same blue light
  // of the sky, so their difference is that of the shelf. The grid on surfaces sends few rays from each of its cells, so it
  // may miss more of the shelf than the probes. Then clouds lie over it. A closed layer lets no sun through. The probes keep
  // the light of the sky on the shelf, which the grid never has. A thin layer leaves the grid a part of the sun.
  const red = image => patch(image, 122) - patch(image, 262);
  const lit = {probes: red(get('sun-probes')), shared: red(get('sun-shared'))};
  for (const [name, least] of [['probes', 35], ['shared', 20]])
    if (lit[name] < least) throw new Error(`diffuse-sun-${name}.png expected red light of the sunlit shelf, got ${lit[name]}`);
  for (const name of ['cloud-off', 'thin-off']) get(name);
  for (const [name, least, most] of [['cloud-probes', 3, lit.probes / 3], ['cloud-shared', -1, 1], ['thin-shared', 2, lit.shared / 3]]) {
    const image = get(name), under = red(image);
    if (under < least || under > most)
      throw new Error(`${image.path} expected red light of ${least} to ${most} under clouds, got ${under}`);
  }
  // The card again, at every pixel and at the light points of a larger view.
  for (const [name, control, scale] of [['cloud-contact', 'cloud-control', 1], ['cloud-points', 'cloud-points-off', 2]]) {
    const traced = load('diffuse-' + name, 384 * scale, 256 * scale);
    const open = load('diffuse-' + control, 384 * scale, 256 * scale);
    let darker = 0;
    for (let y = 84 * scale; y < 150 * scale; ++y)
      for (let x = 155 * scale; x < 251 * scale; ++x) {
        if (x >= 177 * scale && x < 229 * scale) continue;
        const i = 4 * (y * traced.width + x) + 1;
        if (open.data[i] - traced.data[i] > 4) ++darker;
      }
    if (darker < 70 * scale * scale) throw new Error(`${traced.path} only ${darker} pixels of contact shade under clouds`);
  }
}

// At 3 m, the vertical field is 3 m high. The red panel is at y=-.1,
// and its virtual image lies at y=-1 across the floor at y=-.55.
function checkMirror(image, marker, reflection) {
  const { width, height, data } = image;
  const x = side => Math.floor(width / 2 + side * .52 * height / 3);
  checkPixel(image, x(marker), Math.floor(height * (.5 + .1 / 3)), [231, 0, 0, 255], 'red panel');
  for (const side of [-1, 1]) {
    let lit = 0;
    const cy = Math.floor(height * (.5 + 1 / 3));
    for (let y = cy - 8; y < cy + 8; ++y)
      for (let u = x(side) - 8; u < x(side) + 8; ++u) {
        const i = 4 * (y * width + u);
        if (data[i] > 80 && data[i + 1] < 5 && data[i + 2] < 5) ++lit;
      }
    if (side === reflection ? lit < 200 : lit > 0)
      throw new Error(`${image.path} unexpected reflection, ${lit} lit pixels near (${x(side)},${cy})`);
  }
}

function reflections(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`reflection-${samples}-${name}`);
    const small = name => load(`reflection-${samples}-${name}`, 307, 209);
    const off = get('off'), warm = get('warm'), disabled = get('disabled'), resize = small('resize');
    compare(off, get('cold'), 0);
    compare(warm, get('rejected'), 0);
    const direct = get('direct');
    if (!compare(direct, get('next'), 255)) throw new Error('Reflection control did not advance its sample pattern');
    compare(direct, get('retry'), 0);
    if (!compare(get('wet'), get('dry'), 255)) throw new Error('Wet and dry reflection controls are identical');
    compare(disabled, get('restart'), 0);
    compare(resize, small('released'), 0);
    compare(resize, small('recreated'), 0);
    checkMirror(off, -1, 0);
    checkMirror(warm, -1, -1);
    checkMirror(get('retained'), -1, -1);
    checkMirror(get('move'), 1, -1); // The shared trace reads the previous view.
    checkMirror(get('settled'), 1, 1);
    checkMirror(disabled, 1, 0);
    checkMirror(get('again'), 1, 1);
    checkMirror(resize, 1, 0);
    checkMirror(small('resized'), 1, 1);
    checkMirror(small('ready'), 1, 1);
    // A pane of clear glass over the marker, the floor and the background. The second picture is without the depth of the
    // capture. A pane reflects 4% of the light and passes the rest, so no channel may fall by more than that below what the
    // same place shows without a pane, and none may rise. One code is for rounding.
    const glass = get('glass');
    compare(glass, get('glass-card'), 0);
    for (const [name, x, y, open, u, v] of [['marker', 147, 136, off, 147, 136], ['floor', 200, 200, off, 200, 200],
      ['background', 300, 60, glass, 10, 10]]) {
      const at = (image, x, y) => [...image.data.subarray(4 * (y * image.width + x)).subarray(0, 3)];
      const seen = at(glass, x, y), bare = at(open, u, v);
      if (seen.some((value, i) => value < .96 * bare[i] - 1 || value > bare[i] + 1))
        throw new Error(`${glass.path} hides the ${name} behind the pane at (${x},${y}), got ${seen}, without a pane ${bare}`);
    }
  }
  // Wet ground, four samples and a mirror of one sample, all in one trace.
  checkMirror(load('reflection-wet-history-off'), -1, 0);
  for (const name of ['mirror', 'screen', 'dry']) checkMirror(load('reflection-wet-history-' + name), -1, -1);
  if (!compare(load('reflection-wet-history-screen'), load('reflection-wet-history-dry'), 255))
    throw new Error('Wet and dry reflections with history are identical');
  // The camera looks at the middle of a mirror drawn from clusters. The marker shows from five rows above it.
  for (const name of ['appear', 'stay']) {
    const { path, width, height, data } = load('reflection-clusters-' + name);
    let lit = 0;
    for (let y = height / 2 - 4; y < height / 2 + 12; ++y)
      for (let x = width / 2 - 8; x < width / 2 + 8; ++x) {
        const i = 4 * (y * width + x);
        if (data[i] > 80 && data[i + 1] < 5 && data[i + 2] < 5) ++lit;
      }
    if (lit < 200) throw new Error(`${path} does not show the marker in the mirror, ${lit} lit pixels of 256`);
  }
}

function upscalePlanar(load) {
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...extent) => load(`upscale-planar-${profile}-${name}`, ...extent);
    const off = get('off'), screen = get('screen'), first = get('first'), cut = get('cut');
    checkMirror(off, -1, 0);
    checkMirror(screen, -1, 0);
    compare(off, screen, 2);
    for (const image of [first, get('hold'), cut]) checkMirror(image, -1, -1);
    compare(first, cut, 2);
    const settled = get('settled'), fire = get('fire'), burn = get('burn');
    for (const image of [get('move'), settled, fire, burn, get('compact')]) checkMirror(image, 1, 1);
    for (const name of ['resized', 'warm']) checkMirror(get(name, 307, 209), 1, 1);
    // The projected burner is centred near (192,74), well above both
    // the marker and its reflection. It must survive composition with FSR.
    for (const image of [fire, burn]) {
      let lit = 0;
      for (let y = 44; y < 102; ++y)
        for (let x = 152; x < 232; ++x) {
          const i = 4 * (y * image.width + x);
          if (image.data[i] > settled.data[i] + 8) ++lit;
        }
      if (lit < 80) throw new Error(`${image.path} only ${lit} burner pixels above the mirror`);
    }
  }
  // Everything below the sheet is red or black, also in the first picture after dropped frames. Such a picture has no
  // reflections, so it is the same in two programs only where both dropped frames.
  for (const name of ['before', 'first', 'after']) {
    const image = load('upscale-planar-late-' + name);
    if (name === 'first') image.alone = true;
    else checkMirror(image, -1, -1);
    for (let y = 100; y < image.height; ++y)
      for (let x = 0; x < image.width; ++x) {
        const i = 4 * (y * image.width + x);
        if (Math.max(image.data[i + 1], image.data[i + 2]) > 8)
          throw new Error(`${image.path} shows ${[...image.data.subarray(i, i + 3)]} at (${x},${y}), where only red can be`);
      }
  }
}

function planar(load) {
  for (const samples of [1, 4]) {
    const get = name => load(`planar-${samples}-${name}`);
    const off = get('off'), start = get('start');
    compare(off, get('fallback'), 0); // Low uses screen tracing, cold after off.
    compare(start, get('reset'), 0);
    checkMirror(off, -1, 0);
    for (const image of [get('first'), start, get('hold')]) checkMirror(image, -1, -1);
    // The mirror camera sees the current marker, even on the first moved frame.
    for (const name of ['move', 'compact', 'shift', 'settled']) checkMirror(get(name), 1, 1);
    checkMirror(load(`planar-${samples}-resized`, 307, 209), 1, 1);
  }
}

function hidden(load) {
  for (const samples of [1, 4]) {
    const pair = name => {
      const get = mode => load(`hidden-${samples}-${mode}-${name}`, 192, 128);
      const direct = get('off');
      compare(direct, get('on'), 0);
      return direct;
    };
    const left = pair('cold'), right = pair('move'), clear = pair('clear');
    compare(left, pair('warm'), 0);
    compare(right, pair('hold'), 0);
    compare(left, pair('restored'), 0);
    const wall = [188, 0, 0, 255], green = [0, 188, 0, 255], blue = [0, 0, 188, 255];
    for (let tile = 0; tile < 32; ++tile) {
      const x = 42 + (tile % 4) * 8, y = 29 + Math.floor(tile / 4) * 10;
      checkPixel(left, x, y, wall, 'left occluder');
      checkPixel(left, x + 84, y, blue, 'right tile');
      checkPixel(right, x, y, green, 'newly visible left tile');
      checkPixel(right, x + 84, y, wall, 'right occluder');
      checkPixel(clear, x, y, green, 'uncovered left tile');
      checkPixel(clear, x + 84, y, blue, 'uncovered right tile');
    }
    checkPixel(clear, 46, 29, [0, 0, 0, 255], 'gap between tiles');
    // Without the test every tile behind the wall draws. The count of surfaces shows each of them.
    const [on, off, again] = ['on', 'off', 'again'].map(name => load(`hidden-${samples}-switch-${name}`, 192, 128));
    toggled([on, off, again], [28, 20, 80, 108], 40);
    compare(on, left, 0);
    const level = (x, y, c) => off.data[4 * (y * off.width + x) + c];
    for (let tile = 0; tile < 32; ++tile) {
      const x = 42 + (tile % 4) * 8, y = 29 + Math.floor(tile / 4) * 10;
      if (level(x, y, 2) - level(x + 4, y, 2) < 20) throw new Error(`${off.path} no hidden tile at (${x},${y})`);
    }

    // The same views with a clustered panel behind each bank, which shows between the tiles. The rest stays as it was.
    const beside = name => load(`hidden-${samples}-beside-${name}`, 192, 128);
    const shown = beside('on'), panel = [sdr(.5), 0, 0, 255];
    toggled([shown, beside('layers'), beside('again')], [28, 20, 80, 108], 40);
    for (const [image, tiles, gaps] of [[shown, left, [wall, panel]], [beside('move'), right, [panel, wall]],
      [beside('clear'), clear, [panel, panel]], [beside('plain'), left, [wall, [sdr(.5), sdr(.5), sdr(.5), 255]]]]) {
      const around = {...tiles, data: Buffer.from(tiles.data)};
      for (const [i, centre] of [54, 138].entries()) {
        checkPixel(image, centre, 64, gaps[i], 'panel between the tiles');
        for (let y = 54; y < 74; ++y) {
          const from = 4 * (y * image.width + centre - 10);
          image.data.copy(around.data, from, from, from + 80);
        }
      }
      compare(around, image, 0);
    }
  }
}

function upscaleDisplay(load) {
  const black = [0, 0, 0, 255], white = [188, 188, 188, 255];
  function marked(image, debug) {
    const y = Math.floor(image.height / 2);
    const left = Math.floor(image.width / 2 - image.height / 8);
    const right = Math.floor(image.width / 2 + image.height / 8);
    const edge = Math.floor(image.width / 2 + image.height / 4);
    checkPixel(image, left, y, [128, 0, 0, 255], 'hidden outline fill');
    checkPixel(image, right, y, [94, 221, 94, 255], 'visible outline fill');
    // The tested debug line crosses the outline at the centre row. Move
    // ten pixels down and follow the 3/16 shear of the selected card.
    const side = edge - 2;
    checkPixel(image, side + 3, y + 10, [255, 255, 0, 255], 'six display pixel line');
    checkPixel(image, side + 12, y + 10, black, 'outside the outline');
    checkPixel(image, edge + 3, y, debug ? [0, 255, 0, 255] : [255, 255, 0, 255], 'line over outline');
    checkPixel(image, 20, y, debug ? [0, 255, 0, 255] : black, 'tested line outside the silhouette');
  }
  for (const profile of ['forward', 'reverse']) {
    const get = name => load(`upscale-display-${profile}-${name}`);
    const sharp = get('sharp'), debug = get('debug'), focus = get('focus');
    for (const image of [sharp, debug, focus]) {
      checkPixel(image, 160, 128, black, 'black occluder in front of tested line');
      checkPixel(image, 224, 128, white, 'sharp white receiver');
    }
    checkPixel(debug, 20, 128, [0, 255, 0, 255], 'visible tested line');
    // A black occluder at 2.35 m blurs across a card in focus at 3 m.
    // Exclude the two pixels nearest the original silhouette.
    let darker = 0;
    for (let y = 85; y < 170; ++y)
      for (let x = 194; x < 200; ++x) {
        const i = 4 * (y * sharp.width + x);
        if (sharp.data[i] - focus.data[i] > 4) ++darker;
      }
    if (darker < 100) throw new Error(`${focus.path} near blur reached only ${darker} pixels of the card`);
    marked(get('outline'), false);
    for (const name of ['combined', 'stock', 'restored']) marked(get(name), true);
    marked(load(`upscale-display-${profile}-resized`, 307, 209), true);
  }
}

function outline(load, browser) {
  let single;
  for (const samples of [1, 4]) {
    const get = name => load(`outline-${samples}-${name}`);
    const off = get('off'), on = get('on'), margin = get('margin'), clipped = get('clipped');
    compare(off, get('unmarked'), 0);
    compare(on, get('recovered'), 0);
    // At y=128 the selected card runs from x=128 to x=256. Its left
    // half is behind black. The green and red fills have 50% opacity.
    const black = [0, 0, 0, 255], yellow = [255, 255, 0, 255], green = [94, 221, 94, 255];
    checkPixel(off, 160, 128, black, 'black occluder');
    checkPixel(off, 224, 128, [188, 188, 188, 255], 'white card');
    checkPixel(on, 160, 128, [128, 0, 0, 255], 'hidden fill');
    checkPixel(on, 124, 128, [255, 0, 255, 255], 'hidden line');
    checkPixel(on, 224, 128, green, 'visible fill');
    checkPixel(on, 259, 128, yellow, 'visible line');
    checkPixel(on, 265, 128, black, 'outside six-pixel line');
    checkPixel(margin, 160, 128, [0, 128, 0, 255], 'occluder within margin');
    checkPixel(margin, 124, 128, yellow, 'line within margin');
    checkPixel(clipped, 383, 128, green, 'fill at right edge');
    checkPixel(clipped, 300, 128, yellow, 'line moved with card');
    checkPixel(clipped, 259, 128, black, 'cleared previous outline');
    // The host shader moves the left card from x=32..96 to x=96..160. The
    // right card spans x=224..352 and has a hole at x=256..320, y=96..160.
    const hosts = get('hosts');
    checkPixel(hosts, 128, 128, green, 'fill of the moved card');
    checkPixel(hosts, 93, 128, yellow, 'line left of the moved card');
    checkPixel(hosts, 163, 128, yellow, 'line right of the moved card');
    checkPixel(hosts, 64, 128, black, 'place that the card left');
    checkPixel(hosts, 240, 128, green, 'fill beside the hole');
    checkPixel(hosts, 259, 128, yellow, 'line inside the hole');
    checkPixel(hosts, 288, 128, black, 'open hole');
    // A target of half the size has the card from x=64 to x=128 and the line as wide.
    const bare = get('target-off'), target = get('target-on');
    checkPixel(bare, 80, 64, black, 'black occluder on the target');
    checkPixel(bare, 112, 64, [188, 188, 188, 255], 'white card on the target');
    checkPixel(bare, 131, 64, black, 'no line on the target');
    checkPixel(target, 80, 64, [128, 0, 0, 255], 'hidden fill on the target');
    checkPixel(target, 60, 64, [255, 0, 255, 255], 'hidden line on the target');
    checkPixel(target, 112, 64, green, 'visible fill on the target');
    checkPixel(target, 131, 64, yellow, 'visible line on the target');
    checkPixel(target, 137, 64, black, 'outside the line on the target');
    // A red wire of half a pixel at x=160 stands in front of a blue card from (128,88) to (256,168). It is drawn after
    // the resolve, or into the linear picture of an HDR display, and the line of the card covers it.
    for (const display of ['wire-', 'wire-hdr-']) {
      const lined = get(display + 'on'), bare = get(display + 'off'), again = get(display + 'again');
      toggled([lined, bare, again], [130, 90, 254, 166], 40);
      const card = [...bare.data.subarray(4 * (128 * bare.width + 200)).subarray(0, 3)].map(code => code / 255);
      checkPixel(lined, 200, 128, [...half(card, [0, 1, 0], browser || display === 'wire-'), 255], 'half fill');
      if (display === 'wire-hdr-') for (const image of [lined, again]) image.blends = (x, y) => {
        const at = 4 * (y * bare.width + x), under = [...bare.data.subarray(at, at + 3)].map(code => code / 255);
        return [under, x >= 128 && x < 256 && y >= 88 && y < 168 ? [0, 1, 0] : [1, 1, 0]]; // The fill, then the line.
      };
      for (const y of [60, 85, 171]) {
        const [r, g, b] = bare.data.subarray(4 * (y * bare.width + 160));
        if (r < 100 || g || b) throw new Error(`${bare.path} no red wire at (160,${y}): ${r},${g},${b}`);
        if (y === 60) checkPixel(lined, 160, y, [r, g, b, 255], 'wire beyond the line', 0);
        else checkPixel(lined, 160, y, yellow, 'line over the wire');
      }
      checkPixel(lined, 200, 85, yellow, 'line beside the wire');
    }
    if (samples === 1) single = on;
    else {
      let changed = 0;
      for (let i = 0; i < on.data.length; i += 4)
        if (Math.abs(on.data[i] - single.data[i]) > 4) ++changed;
      if (changed < 100) throw new Error(`${on.path} four mask samples changed only ${changed} edge pixels`);
    }
  }
}

function temporal(load, recovery, nativeSurface) {
  let single, native;
  const profiles = ['native', '67', '50', 'surface'];
  if (nativeSurface) profiles.push('native-surface');
  if (recovery) profiles.push('recover');
  for (const profile of profiles) {
    const get = (name, ...extent) => load(`temporal-${profile}-${name}`, ...extent);
    const control = get('single'), start = get('start'), hold = get('hold'), move = get('move');
    compare(start, get('reset'), 0);
    compare(hold, get('alone'), 0);
    compare(move, get('repeat'), 0);
    compare(control, get('off'), 0);
    compare(start, get('again'), 0);
    const initial = blocker(start), distance = blocker(move) - initial;
    if (Math.abs(initial - 235.6) > 2 || Math.abs(distance - 11.4) > 2)
      throw new Error(`${move.path} unexpected blocker motion from x=${initial} by ${distance} pixels`);
    const plain = get('plain'), monitor = get('monitor');
    // The target camera is offset by .8 m. Its orange blocker is at
    // (64,52) and the main view must match everywhere outside the HUD.
    const i = 4 * (52 * monitor.width + 64);
    const [r, g, b] = monitor.data.subarray(i, i + 3);
    if (r < 120 || r < g * 1.5 || r < b * 1.5)
      throw new Error(`${monitor.path} missing target at (64,52)`);
    for (let y = 0; y < monitor.height; ++y) {
      const ranges = y >= 8 && y < 104 ? [[0, 8], [152, monitor.width]] : [[0, monitor.width]];
      for (const [left, right] of ranges) {
        const row = image => image.data.subarray(4 * (image.width * y + left), 4 * (image.width * y + right));
        if (!row(monitor).equals(row(plain)))
          throw new Error(`${monitor.path} changed main history outside the HUD on row ${y}`);
      }
    }
    if (profile === 'native') {
      single = control;
      native = hold;
    } else if (profile === 'native-surface') {
      compare(single, control, 0);
      if (move.data.equals(load('temporal-native-move').data))
        throw new Error(`${move.path} missed fine history on the moving native view`);
    } else if (profile === 'recover') {
      compare(single, control, 0);
      compare(start, load('temporal-native-start'), 0);
      compare(get('disabled'), load('temporal-67-start'), 0);
      compare(get('fixed'), get('fixed-requested'), 0);
      compare(get('half'), load('temporal-50-start'), 0);
      compare(get('surface'), load('temporal-surface-start'), 0);
      compare(start, get('restart'), 0);
      compare(hold, get('warm'), 0);
      compare(plain, get('reduced'), 0);
      // The third sample is back at 67% and must carry the two native samples.
      const ordinary = load('temporal-67-plain');
      let changed = 0;
      for (let y = 65; y < 171; ++y) for (let x = 196; x < 280; ++x) {
        const i = 4 * (y * plain.width + x) + 1;
        if (Math.abs(plain.data[i] - ordinary.data[i]) > 4) ++changed;
      }
      if (changed < 20) throw new Error(`${plain.path} lost the native samples on the return to 67%`);
      for (const [name, again] of [['resize', 'failed'], ['resize-hold', 'failed-hold'], ['resumed', 'failed-resumed']]) {
        const image = get(name, 307, 209);
        compare(image, get(again, 307, 209), 0);
        const i = 4 * (96 * image.width + 189);
        if (image.data[i] < 120 || image.data[i] < 1.5 * image.data[i + 1])
          throw new Error(`${image.path} missing resized blocker at (189,96)`);
      }
    } else {
      compare(single, control, 0);
      if (profile === '67') {
        // The setting moves one pipeline to full size and back. Each start is that of the pipeline's own scale.
        const full = get('full-hold');
        compare(full, native, 0);
        compare(get('full'), load('temporal-native-start'), 0);
        compare(get('scaled'), start, 0);
        toggled([hold, full, get('scaled-hold')], [196, 65, 280, 171], 4, .0067);
      }
      let changed = 0;
      for (let y = 65; y < 171; ++y)
        for (let x = 196; x < 280; ++x) {
          const j = 4 * (y * hold.width + x) + 1;
          if (Math.abs(hold.data[j] - native.data[j]) > 4) ++changed;
        }
      if (changed < 60) throw new Error(`${hold.path} changed only ${changed} foreground pixels at reduced scale`);
    }
  }
}

// The history must neither dim a lamp that has just appeared nor keep the light of one that was removed.
function lamp(load) {
  const [start, hold, moved, fresh] = ['start', 'hold', 'moved', 'fresh'].map(name => load('temporal-lamp-' + name));
  compare(start, hold, 2);
  compare(moved, fresh, 2);
  if (changedPixels(start, moved, [0, 0, start.width, start.height], 40) < 6) throw new Error(`${moved.path} shows no lamp that moved`);
}

// A lamp smaller than two pixels keeps the light that its surface shader gives it.
function shadedLamp(load) {
  const shader = load('material-lamp-shader'), stock = load('material-lamp-stock');
  let blue = 0;
  for (let i = 0; i < stock.data.length; i += 4) if (stock.data[i + 2] > stock.data[i] + 40) ++blue;
  if (blue < 3) throw new Error(`${stock.path} shows no blue lamp`);
  compare(shader, stock, 1);
}

function upscaleEffects(load) {
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...args) => load(`upscale-effects-${profile}-${name}`, ...args);
    const off = get('ambient-off'), on = get('ambient-on'), reset = get('ambient-reset');
    // Match the flat receiver controls in occlusion(). FSR jitters edges on
    // different ticks, so test illumination on the same side of the silhouette.
    let darker = 0, recovered = 0;
    for (let y = 90; y < 145; ++y)
      for (let x = 152; x < 178; ++x) {
        const i = 4 * (y * on.width + x) + 1;
        if (off.data[i] - on.data[i] > 4) {
          ++darker;
          if (reset.data[i] - on.data[i] > 4) ++recovered;
        }
      }
    if (darker < 70 || recovered < 70)
      throw new Error(`${on.path} only ${darker} receiver pixels darkened and ${recovered} recovered`);
    const control = 4 * (120 * on.width + 90);
    for (const frame of [on, reset])
      if (off.data[control] < 100 || Math.abs(frame.data[control] - off.data[control]) > 2)
        throw new Error(`${frame.path} altered the distant receiver`);

    // Check where the panel projects and where the previous camera sees it.
    checkMirror(get('mirror-off'), -1, 0);
    checkMirror(get('mirror-cold'), -1, 0);
    checkMirror(get('mirror-warm'), -1, -1);
    checkMirror(get('mirror-move'), 1, -1);
    checkMirror(get('mirror-settled'), 1, 1);
    checkMirror(get('mirror-cut'), 1, 0);
    checkMirror(get('mirror-recovered'), 1, 1);
    checkMirror(get('mirror-resize', 307, 209), 1, 0);
    checkMirror(get('mirror-resized', 307, 209), 1, 1);
  }
}

function upscaling(folder, load) {
  function card(image, x, y, red) {
    const i = 4 * (y * image.width + x);
    const [r, g, b] = image.data.subarray(i, i + 3);
    if (red ? r < 160 || r - g < 80 || g - b < 15 : b < 150 || b - r < 30 || Math.abs(g - r) > 10)
      throw new Error(`${image.path} missing ${red ? 'opaque vertex tint' : 'blue blend'} at (${x},${y}): ${r},${g},${b}`);
  }
  function geometry(image, left = -.52, right = .52) {
    const x = value => Math.floor(image.width / 2 + value * image.height / 2.35);
    const y = Math.floor(image.height / 2 - .1 * image.height / 2.35);
    card(image, x(left), y, true);
    card(image, x(right), y, false);
    checkPixel(image, 16, 16, [156, 156, 156, 255], 'neutral unlit plane');
  }
  function changed(a, b, label) {
    let count = 0;
    for (let i = 0; i < a.data.length; i += 4)
      if (Math.abs(a.data[i + 1] - b.data[i + 1]) > 4) ++count;
    if (count < 100) throw new Error(`${a.path} ${label} changed only ${count} pixels`);
  }
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...args) => load(`upscale-${profile}-${name}`, ...args);
    const off = get('off'), quality = get('quality'), held = get('held'), moved = get('moving');
    const spatial = get('spatial'), performance = get('performance');
    for (const image of [off, quality, held, spatial, performance, get('resized', 307, 209), get('small', 123, 87)])
      geometry(image);
    geometry(moved, -.225, .735);
    compare(off, get('disabled'), 0);
    compare(spatial, get('single'), 0);
    for (const name of ['cut', 'rejected', 'restored']) compare(quality, get(name), 0);
    // When a vendor upscaler is refused, the built-in one draws. A build that has the vendor upscaler saves no such
    // image.
    for (const name of ['dlss', 'amd'])
      if (existsSync(join(folder, `upscale-${profile}-${name}.png`))) compare(quality, get(name), 0);
    changed(spatial, off, 'spatial reconstruction');
    changed(quality, spatial, 'temporal reconstruction');
    changed(held, quality, 'history');
    changed(performance, quality, 'resolution change');
    const auto = get('auto');
    const i = 4 * (16 * auto.width + 16);
    if (auto.data[i] < 30 || auto.data[i] > 126 || Math.abs(auto.data[i] - auto.data[i + 2]) > 2)
      throw new Error(`${auto.path} unexpected metered grey level ${auto.data[i]}`);
    const feed = get('feed'), kept = get('retained');
    // At 192×128, the monitor camera's -0.25 X offset moves the centres
    // of the two cards to x=89 and x=145, including the eight-pixel inset.
    card(feed, 89, 66, true);
    card(feed, 145, 66, false);
    for (let y = 8; y < 136; ++y) {
      const row = image => image.data.subarray(4 * (image.width * y + 8), 4 * (image.width * y + 200));
      if (!row(feed).equals(row(kept))) throw new Error(`${kept.path} changed retained feed at row ${y}`);
    }
  }
}

function pipeline(folder, load) {
  let single;
  for (const profile of ['stock', 'photo', 'photo4', 'motion']) {
    const get = (shot, ...size) => load(`pipeline-${profile}-${shot}`, ...size);
    const off = get('off'), on = get('on'), start = get('start'), move = get('move');
    compare(start, get('reset'), 0);
    compare(on, get('restored'), 0);
    compare(off, get('dark'), 0);
    toggled([on, get('dark'), get('again')], [168, 130, 174, 136], 35);
    const resized = get('resized', 307, 209);
    // The blocker is .65 m in front of the receiver. Its shadow moves left by .65 m.
    const green = (image, x, y) => image.data[4 * (y * image.width + x) + 1];
    for (const image of [on, resized]) {
      const { width, height } = image;
      const x = Math.floor(width / 2 - height * .25 / 3), y = Math.floor(height / 2 + height * .0625 / 3);
      if (green(image, x, y) + 35 > green(image, x - 60, y))
        throw new Error(`${image.path} missing shadow at (${x},${y})`);
    }
    if (green(off, 171, 133) - green(on, 171, 133) < 35 ||
        Math.abs(green(off, 111, 133) - green(on, 111, 133)) > 2)
      throw new Error(`${on.path} disabling shadows must brighten only the covered patch`);
    const initial = blocker(start), distance = blocker(move) - initial;
    if (Math.abs(initial - 235.6) > 2 || Math.abs(distance - 11.4) > 2)
      throw new Error(`${move.path} unexpected blocker motion from x=${initial} by ${distance} pixels`);
    if (profile === 'photo') single = on;
    if (profile === 'photo4') {
      let changed = 0;
      for (let y = 65; y < 171; ++y)
        for (let x = 196; x < 280; ++x)
          if (Math.abs(green(on, x, y) - green(single, x, y)) > 4) changed++;
      if (changed < 100) throw new Error(`${on.path} 4x sampling changed only ${changed} foreground pixels`);
    }
  }
  const cutout = load('pipeline-cutout-on');
  const ordinary = load('pipeline-cutout-off');
  // Uniform grey can cancel the magenta tint while erasing every hole.
  checkPixel(cutout, 44, 64, [188, 188, 188, 255], 'white stripe');
  checkPixel(cutout, 77, 64, [0, 0, 0, 255], 'cutout hole');
  compare(cutout, load('pipeline-separate'), 0);
  // The cutout's hidden colour is magenta. Premultiplied filtering should
  // remove the tint from the surviving white stripes above the transparent pair.
  let corrected = 0;
  for (let x = 40; x < 340; ++x) {
    const i = 4 * (64 * ordinary.width + x);
    if (ordinary.data[i] - ordinary.data[i + 1] > 8 &&
        cutout.data[i] > 120 && Math.abs(cutout.data[i] - cutout.data[i + 1]) < 3) ++corrected;
  }
  if (corrected < 40) throw new Error(`${cutout.path} lost cutout filtering, only ${corrected} corrected pixels`);
  const center = 4 * (128 * cutout.width + 192);
  const [red, green] = cutout.data.subarray(center, center + 2);
  if (red <= green + 20 || green < 20) throw new Error(`${cutout.path} missing ordered red over green`);
  const off = load('pipeline-joint-off'), on = load('pipeline-joint-on');
  compare(off, load('pipeline-joint-reset'), 0);
  let changed = 0;
  for (let y = 52; y < 200; ++y)
    for (let x = 48; x < 160; ++x) {
      const i = 4 * (y * on.width + x);
      if (Math.abs(on.data[i] - off.data[i]) > 4) ++changed;
    }
  if (changed < 1000) throw new Error(`${on.path} joint filtering changed only ${changed} receiver pixels`);
  const triple = name => ['on', 'off', 'again'].map(step => load(`pipeline-${name}-${step}`));
  const wall = [sdr(.5), sdr(.5), sdr(.5), 255], clear = [0, 0, 0, 255];
  const opaque = triple('opaque');
  toggled(opaque, [40, 40, 340, 216], 40);
  checkPixel(opaque[0], 192, 128, wall, 'solid card');
  checkPixel(opaque[1], 192, 128, clear, 'no solid card');
  // The mask keeps the left half of its card. Without the mask the right half covers the wall.
  const masked = triple('masked');
  toggled(masked, [130, 80, 160, 176], 40);
  for (const [image, right] of [[masked[0], wall], [masked[1], [sdr(.1), sdr(.1), sdr(1), 255]]]) {
    checkPixel(image, 88, 128, [sdr(.1), sdr(.1), sdr(1), 255], 'left half of the card');
    checkPixel(image, 160, 128, right, 'right half of the card');
  }
  // Green over the wall, then red over both. The other order gives more green than red.
  const blend = triple('blend');
  toggled(blend, [235, 95, 300, 160], 20);
  checkPixel(blend[0], 262, 128, [sdr(.625), sdr(.375), sdr(.125), 255], 'near card over the far one');
  compare(blend[1], opaque[0], 0);
  // Between a rim corner and its chord only the full disc covers the wall.
  const lod = triple('lod'), middle = load('pipeline-lod-middle');
  toggled(lod, [246, 63, 256, 73], 60);
  checkPixel(lod[0], 251, 68, [sdr(.05), sdr(.05), sdr(.05), 255], 'wall outside the simplest version');
  checkPixel(middle, 251, 68, [sdr(1), sdr(.8), sdr(.1), 255], 'middle version');
  compare(lod[1], middle, 255);
  // Neither the profiler nor a request for a picture may change the picture.
  const timing = triple('timing');
  for (const image of timing) compare(load('pipeline-photo-on'), image, 0);
  const read = ['on', 'off', 'again'].map(step => load(`pipeline-capture-${step}`, 301, 173));
  for (const image of read.slice(1)) compare(read[0], image, 0);
  // The receiver ends inside the picture, so all four corners show the clear colour and the blocker stands right.
  for (const x of [0, 300]) for (const y of [0, 172]) checkPixel(read[0], x, y, [43, 52, 62, 255], 'corner');
  if (existsSync(join(folder, 'pipeline-capture-stale.png'))) throw new Error('A resized window kept a picture');
}

function state(folder, load) {
  const get = name => load('state-' + name, 288, 192);
  const initial = get('initial'), edited = get('edited'), msaa = get('msaa');
  // The unlit white triangle moves 1.5 m, or 96 pixels, to the right.
  const white = (image, x, y) => {
    const index = 4 * (y * image.width + x);
    const [r, g, b, a] = image.data.subarray(index, index + 4);
    if (r < 120 || Math.abs(g - r) > 2 || Math.abs(b - r) > 2 || a !== 255)
      throw new Error(`${image.path} expected a bright neutral triangle at (${x},${y})`);
  };
  const clear = [0, 0, 0, 255];
  white(initial, 96, 96);
  checkPixel(initial, 192, 96, clear, 'unoccupied destination');
  for (const image of [edited, msaa]) {
    white(image, 192, 96);
    checkPixel(image, 96, 96, clear, 'vacated position');
  }
  let coverage = 0;
  for (let i = 0; i < msaa.data.length; i += 4)
    if (Math.abs(msaa.data[i] - edited.data[i]) > 4) ++coverage;
  if (coverage < 80) throw new Error(`${msaa.path} 4x profile affected only ${coverage} pixels`);
  for (const name of ['rejected', 'restored', 'unchanged', 'recreated', 'single']) compare(edited, get(name), 0);
  const hud = get('hud');
  white(hud, 192, 96);
  white(hud, 104, 56);
  checkPixel(hud, 56, 56, clear, 'feed background');
  checkPixel(hud, 32, 144, [51, 102, 153, 255], 'pipeline HUD rectangle');
  compare(hud, get('retained'), 0);
  // The second texture that an edit added, 16 texels of four colours over 64 pixels.
  const sprite = get('sprite');
  for (const [x, y, colour] of [[28, 28, [255, 255, 0, 255]], [60, 28, [0, 0, 255, 255]], [28, 60, [0, 255, 0, 255]], [60, 60, [255, 0, 0, 255]]])
    checkPixel(sprite, x, y, colour, 'sprite of an added texture');
  white(sprite, 192, 96);
  // Another sun map in play. The wall has 64 pixels to a metre and its middle at 144. The shadow is where the card is now and
  // not where it was before the change, and the picture is that of a pipeline with this map from the start.
  for (const [name, now, before] of [['large', -.15, -.95], ['small', .55, -.15]]) {
    const image = get('shadow-' + name), level = metres => image.data[4 * (96 * image.width + Math.round(144 + 64 * metres))];
    if (2 * level(now) > level(before))
      throw new Error(`${image.path} has ${level(now)} in the shadow of the card and ${level(before)} where that was`);
    compare(image, get(`shadow-${name}-always`), 0);
  }
  if (['green', 'enabled', 'disabled', 'reset'].some(name => existsSync(join(folder, 'state-' + name + '.png')))) {
    const green = get('green');
    const index = 4 * (96 * green.width + 192);
    const [r, g, b] = green.data.subarray(index, index + 3);
    if (g < 120 || r + 60 > g || b + 60 > g) throw new Error(`${green.path} missing green map`);
    compare(green, get('enabled'), 0);
    for (const name of ['disabled', 'reset']) compare(edited, get(name), 0);
  } else console.log(`${folder} skipped pipeline material versions`);
}

function pages(load) {
  const get = name => load('page-' + name);
  compare(get('authored'), get('grouped'), 0);
  const off = get('off'), on = get('on'), hard = get('hard'), moved = get('moved');
  // Both planes are .65 m in front of the receiver. Project each shadow
  // independently of the page scheduler and of the backend's light transform.
  const patch = (image, x, y, shaded) => {
    const u = Math.floor(image.width / 2 + x * image.height / 3);
    const v = Math.floor(image.height / 2 - y * image.height / 3);
    const i = 4 * (v * image.width + u);
    const [r, g, b] = image.data.subarray(i, i + 3);
    if (Math.abs(r - g) > 4 || Math.abs(b - g) > 4 || (shaded ? g > 105 || g < 30 : g < 125))
      throw new Error(`${image.path} expected ${shaded ? 'shadow' : 'light'} at (${u},${v}), got ${r},${g},${b}`);
  };
  for (const image of [on, hard, load('page-resized', 307, 209)]) {
    patch(image, -.25, -.0625, true);
    patch(image, .5, -.6125, true);
    patch(image, -1.45, -.0625, false);
  }
  patch(off, -.25, -.0625, false);
  patch(off, .5, -.6125, false);
  const split = get('split');
  patch(split, -.75, -.0625, true);
  patch(split, .5, -.6125, true);
  patch(moved, -1.45, -.0625, true);
  patch(moved, -.25, -.0625, false);
  patch(moved, .5, -.6125, true);
  compare(moved, get('full'), 0);
  // The page follows the caster only when it is drawn again. The old shadow is the picture without that.
  toggled([moved, split, get('refresh-again')], [52, 124, 70, 143], 40);
  compare(moved, get('refresh-off'), 0);
  const cascades = ['on', 'off', 'again'].map(name => get('cascades-' + name));
  toggled(cascades, [162, 124, 180, 143], 40);
  patch(cascades[0], -.25, -.0625, true);
  patch(cascades[1], -.25, -.0625, false);
  compare(off, get('clear'), 0);
  for (const name of ['cached', 'restored', 'recovered']) compare(on, get(name), 0);
  const feed = get('feed'), smaller = get('feed-smaller');
  compare(feed, get('feed-restored'), 0);
  let distinct = 0;
  for (let y = 8; y < 104; ++y) {
    for (let i = (feed.width * y + 8) * 4; i < (feed.width * y + 152) * 4; ++i) {
      if (feed.data[i] !== smaller.data[i]) throw new Error('Changing page size lost the retained camera');
      if (Math.abs(feed.data[i] - on.data[i]) > 12) ++distinct;
    }
  }
  if (distinct < 256) throw new Error('The saved camera feed did not appear over the scene');
  let edges = 0;
  for (let i = 1; i < on.data.length; i += 4)
    if (Math.abs(on.data[i] - hard.data[i]) > 4) ++edges;
  if (edges < 20) throw new Error(`${hard.path} hard filtering affected only ${edges} pixels`);
}

// Perspective projection on the receiver. The sun is (1,.25,1) and the
// caster moves from +.4 to -.4, .65 in front of this plane.
function rayReceiver(image, x, shaded) {
  const u = Math.floor(image.width / 2 + x * image.height / 3);
  const v = Math.floor(image.height / 2 + .0625 * image.height / 3);
  const i = 4 * (v * image.width + u);
  const [r, g, b] = image.data.subarray(i, i + 3);
  if (Math.abs(r - g) > 4 || Math.abs(b - g) > 4 || (shaded ? g > 105 || g < 30 : g < 125))
    throw new Error(`${image.path} expected ${shaded ? 'shadow' : 'light'} at (${u},${v}), got ${r},${g},${b}`);
}

function upscaleRays(load, software) {
  for (const profile of ['forward', 'reverse']) {
    const get = (name, ...extent) => load(`upscale-rays-${profile}-${name}`, ...extent);
    const maps = get('maps'), contacts = get('contacts'), on = get(software ? 'fallback' : 'on');
    rayReceiver(get('off'), -.25, false);
    for (const image of [maps, contacts, on, get('warm'), get('resized', 307, 209), get('disabled', 307, 209)])
      rayReceiver(image, -.25, true);
    rayReceiver(get('moved'), -1.05, true);
    rayReceiver(on, -1.05, false);
    if (software) {
      compare(contacts, on, 2);
      continue;
    }
    // A traced edge must change in the final picture, independently of
    // whether the contact pass alone altered any of the receiver.
    let changes = 0;
    for (let y = 96; y < 169; ++y) for (let x = 138; x < 203; ++x) {
      const i = 4 * (y * on.width + x) + 1;
      if (Math.abs(on.data[i] - contacts.data[i]) > 4) ++changes;
    }
    if (changes < 20) throw new Error(`${on.path} ray filtering left the upscaled shadow unchanged`);
    const small = name => get(name, 307, 209);
    toggled([small('resized'), small('disabled'), small('again')], [110, 78, 163, 138], 4, .02);
  }
}

function cutoutRayShadows(load, software) {
  for (const samples of [1, 4]) {
    const get = name => load(`ray-shadow-${samples}-cut-${name}`);
    // The mask centre projects to x = .62 - .65. Probe each texel's
    // centre on the receiver, a quarter of the .56-wide card away.
    const halves = (image, left, right) => {
      rayReceiver(image, -.17, left);
      rayReceiver(image, .11, right);
    };
    halves(get('off'), false, false);
    const maps = get('maps');
    halves(maps, true, false);
    if (software) {
      compare(maps, get('unsupported'), 0);
      continue;
    }
    const on = get('on');
    halves(on, true, false);
    halves(get('flipped'), false, true);
    halves(get('vertices'), false, false);
    compare(on, get('held'), 0);
    compare(on, get('restored'), 0);
    compare(maps, get('disabled'), 0);
  }
}

function rayShadows(load, software) {
  for (const samples of [1, 4]) {
    const get = (name, ...args) => load(`ray-shadow-${samples}-${name}`, ...args);
    const maps = get('maps');
    // Keep the receiver's green channel independent of the host shader's
    // tint. At 1x it receives probe light, at 4x it uses baked vertices.
    const wall = (image, x, shaded) => {
      const u = Math.floor(image.width / 2 + x * image.height / 3);
      const v = Math.floor(image.height / 2 + .0625 * image.height / 3);
      const i = 4 * (v * image.width + u);
      const [r, g] = image.data.subarray(i, i + 2);
      if ((shaded ? g > 110 : g < 125) || (samples === 4 && r !== 0))
        throw new Error(`${image.path} unexpected lighting or host tint at (${u},${v}): ${r},${g}`);
      // The baked .02 bounce lights even the centre of the shadow. A misplaced
      // vertex varying can preserve the host tint while dropping this light.
      if (shaded && samples === 4 && g < maps.data[i + 1] + 4)
        throw new Error(`${image.path} missing baked light on the shaded receiver at (${u},${v})`);
    };
    wall(get('light-off'), -.25, false);
    const litMap = get('light-maps');
    wall(litMap, -.25, true);
    for (const name of software ? ['light-unsupported'] : ['light-on', 'light-pixel']) {
      const image = get(name);
      wall(image, -.25, true);
      wall(image, -1.05, false);
      if (software) continue;
      let changes = 0;
      for (let y = 96; y < 169; ++y) for (let x = 138; x < 203; ++x) {
        const i = 4 * (y * image.width + x) + 1;
        if (Math.abs(image.data[i] - litMap.data[i]) > 4) ++changes;
      }
      if (changes < 20) throw new Error(`${image.path} missing ray-filtered edge on lit receiver`);
    }
    rayReceiver(get('off'), -.25, false);
    rayReceiver(maps, -.25, true);
    compare(maps, get('fallback'), 0);
    if (software) {
      compare(maps, get('unsupported'), 0);
      continue;
    }
    const on = get('on'), moved = get('moved');
    for (const image of [on, get('resized', 307, 209), get('reference')]) {
      rayReceiver(image, -.25, true);
      rayReceiver(image, -1.05, false);
    }
    rayReceiver(moved, -1.05, true);
    rayReceiver(moved, -.25, false);
    for (const name of ['held', 'rejected', 'restored', 'recovered']) compare(on, get(name), 0);
    compare(maps, get('disabled'), 0);
    let edges = 0;
    for (let y = 96; y < 169; ++y) for (let x = 138; x < 203; ++x) {
      const i = 4 * (y * on.width + x) + 1;
      if (Math.abs(on.data[i] - maps.data[i]) > 4) ++edges;
    }
    if (edges < 20) throw new Error(`${on.path} ray shadows changed only ${edges} pixels around the shadow`);
    toggled([get('recovered'), get('disabled'), get('again')], [138, 96, 203, 169], 4, .02);
  }
}

// No object casts, so rays have nothing to hit and the maps are empty. The card still darkens the sheet beside it.
function emptyRayShadows(load) {
  const off = load('ray-shadow-empty-off'), contact = load('ray-shadow-empty-contact');
  compare(contact, load('ray-shadow-empty-traced'), 0);
  let darker = 0;
  for (let i = 1; i < off.data.length; i += 4) if (off.data[i] - contact.data[i] > 4) ++darker;
  if (darker < 70) throw new Error(`${contact.path} only ${darker} pixels got a contact shadow`);
}

function mixedRayShadows(load, software, mapped) {
  const get = name => load(`ray-shadow-4-${mapped ? 'mapped' : 'mixed'}-${name}`);
  const plain = load('ray-shadow-4-mixed-plain'), off = get('off'), maps = get('maps');
  const on = get(software ? 'unsupported' : 'on');
  const green = (image, x, y) => image.data[4 * (y * image.width + x) + 1];
  for (const image of [off, maps, on]) {
    // The host mask is out of frame. Its opaque half shadows the wall
    // at 1.255, and the other half must let sunlight through.
    rayReceiver(image, -.25, image !== off);
    rayReceiver(image, 1.255, mapped && image !== off);
    rayReceiver(image, 1.495, false);
    for (let y = 64; y < 96; ++y) {
      // The unmarked strip misses every sample. The marked one covers
      // part of each neighbouring pixel without hiding the wall.
      for (const x of [79, 80]) {
        const g = green(image, x, y);
        if (g < 80 || g > green(plain, x, y) - 2)
          throw new Error(`${image.path} missing partial strip coverage at (${x},${y})`);
      }
      const g = green(image, 120, y);
      if (green(plain, 120, y) > 4 || (mapped ? g > 4 : g < 75 || g > 135))
        throw new Error(`${image.path} unexpected mask coverage at (120,${y}) with green ${g}`);
    }
  }
  if (software) return compare(maps, on, 0);
  compare(on, get('held'), 0);
  compare(maps, get('disabled'), 0);
  let darker = 0;
  for (let y = 96; y < 169; ++y) for (let x = 138; x < 203; ++x)
    if (green(maps, x, y) > green(on, x, y) + 4) ++darker;
  if (darker < 20) throw new Error(`${on.path} lost the traced opaque edge`);
}

function rayTransport(load, software) {
  // At z=0 the visible width is 3 times the aspect ratio. The blocker lies
  // .65 m closer to the camera. Its left half is opaque, its right half clear.
  function read(image, x, y = -.0625) {
    const u = Math.floor(image.width / 2 + x * image.height / 3);
    const v = Math.floor(image.height / 2 - y * image.height / 3);
    const i = 4 * (v * image.width + u);
    return image.data.subarray(i, i + 3);
  }
  function shadow(image, centre, active) {
    const left = read(image, centre - .14 - .65);
    const right = read(image, centre + .14 - .65);
    if (right[1] < 115 || Math.abs(right[0] - right[1]) > 4 || Math.abs(left[0] - left[1]) > 4 ||
        (active ? left[1] < 25 || left[1] > 100 || right[1] - left[1] < 30 : left[1] < 115))
      throw new Error(`${image.path} unexpected alpha-tested shadow, left ${left} right ${right}`);
  }
  for (const samples of [1, 4]) {
    const get = (name, ...args) => load(`ray-transport-${samples}-${name}`, ...args);
    const automatic = get('auto');
    shadow(automatic, .62, true);
    if (software) {
      compare(automatic, get('fallback'), 0);
      continue;
    }
    const off = get('off'), on = get('on'), clear = get('unmasked');
    shadow(off, .62, false);
    shadow(on, .62, true);
    shadow(get('resized', 307, 209), .62, true);
    shadow(get('moved'), -.1, true);
    compare(on, automatic, 0);
    compare(off, clear, 0);
    for (const name of ['held', 'rejected', 'restored', 'recovered']) compare(on, get(name), 0);
    // Reflection rays hit the underside of the red card at x=.36*(1+.65/3).
    // Both primary lines of sight here miss the card, and its shadow mask is disabled.
    const mirror = get('reflection'), bounce = get('bounce');
    const before = read(clear, .36, .08), after = read(mirror, .36, .08);
    if (after[0] - before[0] < 8 || after[0] - after[1] < 8 || Math.abs(after[1] - before[1]) > 4)
      throw new Error(`${mirror.path} expected red reflection, got ${before} to ${after}`);
    let red = 0;
    for (let i = 0; i < bounce.data.length; i += 4)
      if (bounce.data[i] - clear.data[i] > 4 && bounce.data[i] > bounce.data[i + 1] + 4) ++red;
    if (red < 100) throw new Error(`${bounce.path} indirect light reached only ${red} receiver pixels`);
    // Maps keep the same shadow with another edge.
    const maps = get('raster');
    shadow(maps, .62, true);
    toggled([get('recovered'), maps, get('again')], [160, 96, 240, 169], 4, .01);
  }
}

function sky(load) {
  const get = name => load('sky-' + name, 288, 192);
  const panorama = get('panorama'), off = get('off'), turned = get('turned');
  const rgb = (image, x, y) => {
    const i = 4 * (y * image.width + x);
    return image.data.subarray(i, i + 3);
  };
  const dominant = (image, x, y, channel) => {
    const pixel = rgb(image, x, y);
    if (pixel[channel] < 140 || pixel.some((v, i) => i !== channel && v + 60 > pixel[channel]))
      throw new Error(`${image.path} unexpected panorama at (${x},${y}) got ${pixel.join(',')}`);
  };
  dominant(panorama, 144, 16, 2);
  dominant(panorama, 144, 176, 0);
  dominant(turned, 144, 96, 1);
  if (Math.max(...rgb(panorama, 144, 96)) < 60) throw new Error(`${panorama.path} no baked environment light`);
  for (const y of [16, 96, 176]) checkPixel(off, 144, y, [0, 0, 0, 255], 'environmentScale zero');
  for (const name of ['restored', 'reversed']) compare(panorama, get(name), 0);
  const day = get('air-day'), night = get('air-night');
  const [red, , blue] = rgb(day, 144, 16);
  if (blue < red + 12 || blue < rgb(night, 144, 16)[2] + 30 ||
      rgb(day, 144, 96)[1] < rgb(night, 144, 96)[1] + 30)
    throw new Error(`${day.path} expected a blue sky and sunlit receiver above the night levels`);
  compare(day, get('air-restored'), 0);
}

function outputPass(load, browser) {
  const panels = [1, 4].map(samples => {
    const panel = name => load(`panel-${samples}-${name}`, 288, 192);
    const bare = panel('bare'), reference = panel('reference');
    checkPixel(reference, 245, 159, [0, 255, 0, 255], 'HUD outside the host scissor');
    // The shifted feed places the red blocker over the grey receiver.
    const green = (80 * reference.width + 120) * 4 + 1;
    if (reference.data[green] >= bare.data[green]) throw new Error(`${reference.path} missing camera feed`);
    for (const name of ['retry', 'repeat', 'restored', 'again']) compare(reference, panel(name), 0);
    return bare;
  });
  if (!compare(...panels, 255)) throw new Error('LastPass sample controls were identical');
  const get = name => load('output-' + name, 288, 192);
  const manual = get('manual'), auto = get('auto'), resized = load('output-resized', 253, 171);
  // An unlit 0.5 cd/m² plane. Manual gain, then ISO 100 at EV 2,
  // then the same metered scene with one stop of positive compensation.
  for (const [image, gain] of [[manual, 1], [auto, 1 / 4.8], [resized, 1 / 2.4]]) {
    const linear = .5 * gain / (1 + .5 * gain);
    const level = Math.round(255 * (1.055 * linear ** (1 / 2.4) - .055));
    for (const [x, y] of [[2, 2], [120, 80], [250, 168]])
      checkPixel(image, x, y, [level, level, level, 255], 'metered plane');
  }
  compare(manual, get('restored'), 0);
  compare(auto, get('independent'), 0);
  toggled([auto, get('restored'), get('exposure-again')], [2, 2, 286, 190], 40);
  const edge = get('edge'), sharp = get('sharpen'), bloom = get('bloom');
  compare(edge, get('reset'), 0);
  for (const name of ['bloom-off', 'colour-off']) compare(edge, get(name), 0);
  toggled([bloom, get('bloom-off'), get('bloom-again')], [160, 60, 185, 120], 2, .3);
  // Warmer, more contrast and less saturation: the grey wall turns warm and the orange card loses part of its chroma.
  const graded = get('colour-on');
  toggled([graded, edge, get('colour-again')], [20, 20, 150, 170], 4);
  const at = (image, x, y) => image.data.subarray(4 * (y * image.width + x), 4 * (y * image.width + x) + 3);
  const [warm, , cold] = at(graded, 60, 96);
  if (warm < cold + 4) throw new Error(`${graded.path} expected a warm wall, got ${at(graded, 60, 96)}`);
  const compact = ['on', 'off', 'again'].map(name => get('compact-' + name));
  toggled(compact, [160, 60, 185, 120], 4, .2);
  const layers = get('layers'), focus = get('focus');
  toggled([focus, get('reset'), get('focus-again')], [142, 47, 211, 129], 4, .35);
  const targets = ['focus', 'sharp', 'focus-again'].map(name => get('target-' + name));
  toggled(targets, [79, 32, 113, 72], 4, .35);
  checkPixel(layers, 48, 96, [42, 50, 82, 255], 'single layer');
  checkPixel(layers, 177, 88, [54, 80, 144, 255], 'overlapping layers');
  let sharpened = 0, glow = 0, spread = 0;
  for (let i = 0; i < edge.data.length; i += 4) {
    if (Math.abs(edge.data[i] - sharp.data[i]) > 2) ++sharpened;
    if (edge.data[i] < 170 && bloom.data[i] - edge.data[i] > 2) ++glow;
    if (edge.data[i] < 170 && focus.data[i] - edge.data[i] > 4) ++spread;
  }
  if (sharpened < 80) throw new Error(`${sharp.path} sharpening changed only ${sharpened} pixels`);
  if (glow < 150) throw new Error(`${bloom.path} pyramid glow reached only ${glow} background pixels`);
  if (spread < 100) throw new Error(`${focus.path} defocused foreground spread over only ${spread} pixels`);
  checkHdr(load, compare, checkPixel, edge, layers, toggled, browser);
}

function deformation(load) {
  const get = name => load('deform-' + name, 288, 192);
  const rest = get('bend-rest'), moved = get('reference');
  // The lower edge moves 24 pixels and the upper edge stays put.
  const orange = [181, 73, 38, 255], clear = [0, 0, 0, 255];
  for (const image of [rest, moved]) {
    checkPixel(image, 77, 96, [165, 165, 165, 255], 'unchanged static mesh');
    checkPixel(image, 134, 54, orange, 'fixed upper edge');
    checkPixel(image, 230, 54, clear, 'outside upper edge');
  }
  checkPixel(rest, 134, 137, orange, 'resting left edge');
  checkPixel(rest, 230, 137, clear, 'outside resting right edge');
  checkPixel(moved, 134, 137, clear, 'vacated left edge');
  checkPixel(moved, 230, 137, orange, 'moved right edge');
  for (const name of ['bend-moved', 'skin-moved']) compare(moved, get(name), 0);
  for (const name of ['bend-reset', 'bend-off', 'skin-rest', 'skin-reset']) compare(rest, get(name), 0);
  toggled(['moved', 'off', 'again'].map(name => get('bend-' + name)), [225, 132, 235, 142], 100);
  toggled(['moved', 'off', 'again'].map(name => get('skin-' + name)), [225, 132, 235, 142], 100);
  const feed = get('feed-moved');
  checkPixel(feed, 134, 137, clear, 'vacated left edge in the feed');
  checkPixel(feed, 230, 137, orange, 'moved right edge in the feed');
  checkPixel(get('feed-rest'), 230, 137, clear, 'outside resting right edge in the feed');
  compare(feed, get('feed-after-loss'), 0);
  for (const profile of ['four', 'pairs', 'shared', 'copy', 'repeated']) {
    compare(rest, get(profile + '-rest'), 0);
    compare(moved, get(profile + '-moved'), 0);
    if (profile === 'shared') continue; // Immutable rest rejects shape changes.
    if (profile === 'repeated') {
      const hold = get(profile + '-hold');
      for (const y of [54, 96, 137])
        checkPixel(hold, 180, y, [128, 128, 0, 255], 'shared rows with independent prior palettes');
      continue;
    }
    const motion = get(profile + '-motion'), hold = get(profile + '-hold');
    const still = [128, 128, 0, 255];
    checkPixel(motion, 77, 96, still, 'static vertices before the pose');
    checkPixel(hold, 180, 137, still, 'second frame at the new shape');
    // Previous minus current X in pixels goes from 0 to 24 over 96 rows.
    // Motion inspection maps signed X/16 to red and absolute speed/16 to blue.
    for (const y of [54, 96, 137]) {
      const speed = Math.min(1, (y + .5 - 48) / 64);
      checkPixel(motion, 180, y, [Math.round(127.5 * (1 + speed)), 128,
        Math.round(255 * speed), 255], 'retained shape motion');
    }
  }
}

function occlusion(load) {
  // The projected blocker spans x=179 to 227. A low sun moves its shadow
  // left by 26 pixels. Ambient light also falls near the exposed edge.
  // A view of twice the size counts a quarter for each pixel.
  const darkened = (off, on, size = 1) => {
    let count = 0;
    for (let y = 90 * size; y < 145 * size; ++y)
      for (let x = 152 * size; x < 178 * size; ++x) {
        const i = 4 * (y * on.width + x) + 1;
        if (off.data[i] - on.data[i] > 4) ++count;
      }
    return count / size ** 2;
  };
  for (const profile of ['ambient', 'ambient4', 'contact', 'contact4', 'contact-lamp']) {
    const get = name => load(`occlusion-${profile}-${name}`);
    const off = get('off'), on = get('on');
    compare(off, get('reset'), 0);
    const darker = darkened(off, on);
    if (darker < 70) throw new Error(`${on.path} only ${darker} receiver pixels darkened`);
    const control = 4 * (120 * on.width + 90);
    if (off.data[control] < 100 || Math.abs(off.data[control] - on.data[control]) > 2)
      throw new Error(`${on.path} altered the distant receiver`);
  }
  // ContactShadows::length is a share of the height of the view, so both sizes show the same. The shadow begins 25 pixels
  // from the blocker, or 50 in the large view. A length of 0.14 reaches it, and 0.05 does not.
  const shades = [1, 2].map(size => {
    const get = name => load(`occlusion-contact${size === 2 ? '-large' : ''}-${name}`, 384 * size, 256 * size);
    const off = get('off');
    compare(off, get('reset'), 0);
    return Object.fromEntries(['on', 'reach', 'short'].map(name => [name, darkened(off, get(name), size)]));
  });
  const [small, large] = shades;
  for (const shade of shades)
    if (shade.on < 1000 || shade.reach < .9 * shade.on || shade.short > .1 * shade.on)
      throw new Error(`Contact shadows do not follow their length: ${JSON.stringify(shade)}`);
  for (const name of ['on', 'reach'])
    if (Math.abs(large[name] - small[name]) > .1 * small[name])
      throw new Error(`A contact shadow depends on the size of the view: ${JSON.stringify({small, large})}`);
}

function debugShapes(load) {
  const off = load('debug-off'), on = load('debug-on'), feed = load('debug-feed');
  compare(off, load('debug-cleared'), 0);
  compare(on, load('debug-restored'), 0);
  const black = [0, 0, 0, 255], white = [255, 255, 255, 255];
  checkPixel(off, 192, 80, black, 'empty view');
  for (const image of [on, feed, load('debug-resized', 192, 128)]) {
    const scale = image.width / 384;
    const at = (x, y, ...args) => checkPixel(image, x * scale, y * scale, ...args);
    at(192, 80, [64, 0, 0, 255], 'faded through the wall');
    at(192, 128, black, 'hidden by the wall');
    at(20, 128, [0, 255, 0, 255], 'visible end of the hidden line');
    at(192, 176, [0, 0, 255, 255], 'always visible');
    at(108, 110, [0, 245, 0, 255], 'filled triangle', 12);
    checkPixel(image, 120, 32, white, 'screen line');
    checkPixel(image, 60, 32, image === feed ? white : [255, 0, 255, 255], 'HUD over shapes');
  }
}

// The standalone studio uses a different viewport and names from the
// synthetic controls. Require all members of each group that was requested.
function studio(folder, load) {
  const has = name => existsSync(join(folder, name + '.png'));
  const read = (name, wide = false) => load(name, wide ? 480 : 360, wide ? 270 : 240);
  const changed = (a, b) => {
    if (a.data.equals(b.data)) throw new Error(`${b.path} made no change from ${a.path}`);
  };
  if (has('version-0')) {
    const versions = Array.from({length: 5}, (_, i) => read(`version-${i}`));
    changed(versions[0], versions[1]);
    for (let i = 2; i < versions.length; ++i) compare(versions[i - 2], versions[i], 0);
  }
  if (!has('frame-0')) return;
  const cards = Array.from({length: 7}, (_, i) => read(`frame-${i}`, i === 5));
  changed(cards[0], cards[1]);
  compare(cards[0], cards[6], 0);
  if (has('frame-7') || has('frame-8') || has('version-0')) {
    changed(cards[0], read('frame-7'));
    compare(cards[0], read('frame-8'), 0);
  }
  for (const kind of has('ray-0') ? ['light', 'ray'] : ['light']) {
    const shots = Array.from({length: 32}, (_, i) => read(`${kind}-${i}`, i === 13));
    changed(shots[0], shots[1]);
    compare(shots[1], shots[3], 0);
    compare(shots[12], shots[14], 0);
    for (let i = 0; i < 9; ++i)
      compare(read(`bend-control-${kind}-${i}`), read(`bend-compute-${kind}-${i}`), 0);
  }
}

function check(folder, browser = false) {
  const images = new Map();
  function load(name, width = 384, height = 256) {
    const path = join(folder, name + '.png');
    const image = PNG.sync.read(readFileSync(path));
    if (image.width !== width || image.height !== height)
      throw new Error(`${path} expected ${width}×${height}, got ${image.width}×${image.height}`);
    image.path = path;
    images.set(name, image);
    return image;
  }
  if (existsSync(join(folder, 'frame-0.png')) || existsSync(join(folder, 'version-0.png'))) studio(folder, load);
  if (existsSync(join(folder, 'forward.png'))) forward(folder, load);
  if (existsSync(join(folder, 'stream-initial.png'))) streaming(load);
  if (existsSync(join(folder, 'temporal-native-start.png')))
    temporal(load, existsSync(join(folder, 'temporal-recover-start.png')),
      existsSync(join(folder, 'temporal-native-surface-start.png')));
  if (existsSync(join(folder, 'temporal-lamp-start.png'))) lamp(load);
  if (existsSync(join(folder, 'sprites-on.png'))) sprites(load);
  if (existsSync(join(folder, 'order-zero-copies.png'))) order(folder, load);
  if (existsSync(join(folder, 'upscale-forward-off.png'))) upscaling(folder, load);
  if (existsSync(join(folder, 'upscale-maps-green.png'))) {
    checkPixel(load('upscale-maps-green'), 16, 16, [0, 156, 0, 255], 'map that a frame without a picture brought');
    compare(load('upscale-maps-green'), load('upscale-maps-again'), 0);
    for (const name of ['off', 'reset']) checkPixel(load('upscale-maps-' + name), 16, 16, [156, 156, 156, 255], 'material without its map');
  }
  if (existsSync(join(folder, 'upscale-effects-forward-ambient-off.png'))) upscaleEffects(load);
  if (existsSync(join(folder, 'outline-1-off.png'))) outline(load, browser);
  if (existsSync(join(folder, 'upscale-display-forward-sharp.png'))) upscaleDisplay(load);
  if (existsSync(join(folder, 'baked-off.png')))
    baked(load, existsSync(join(folder, 'baked-compact-off.png')));
  if (existsSync(join(folder, 'clusters-1-fine.png'))) clusters(load);
  if (existsSync(join(folder, 'upscale-samples-native.png'))) upscaleSamples(load);
  if (existsSync(join(folder, 'upscale-clusters-forward-native.png'))) upscaleClusters(load);
  if (existsSync(join(folder, 'indirect-1-empty.png'))) indirect(load);
  if (existsSync(join(folder, 'diffuse-off.png'))) diffuse(load);
  if (existsSync(join(folder, 'points-1-off.png'))) lightPoints(load);
  if (existsSync(join(folder, 'upscale-lighting-forward-clear.png'))) upscaleLighting(load);
  if (existsSync(join(folder, 'upscale-air-forward-day.png'))) upscaleAir(load);
  if (existsSync(join(folder, 'fog-1-off.png'))) fog(load);
  if (existsSync(join(folder, 'volume-sparks-1-fresh.png'))) sparksOutside(load);
  if (existsSync(join(folder, 'volume-still-empty.png'))) stillVolumes(load);
  if (existsSync(join(folder, 'upscale-volumes-forward-off.png'))) upscaleVolumes(load);
  if (existsSync(join(folder, 'volume-1-full-off.png'))) volumes(load);
  if (existsSync(join(folder, 'volume-target-1-off.png'))) heatAndSparks(load);
  if (existsSync(join(folder, 'volume-heat-1-off.png'))) heatBehindGlass(load);
  if (existsSync(join(folder, 'thin-1-ordinary.png'))) thinGeometry(load);
  if (existsSync(join(folder, 'upscale-materials-opaque.png'))) upscaleMaterials(load);
  if (existsSync(join(folder, 'material-1-empty.png'))) paintedMaterial(load);
  if (existsSync(join(folder, 'material-lamp-shader.png'))) shadedLamp(load);
  if (existsSync(join(folder, 'terrain-1-default.png'))) terrain(load);
  if (existsSync(join(folder, 'lobe-1-packed-off.png'))) lobes(load);
  if (existsSync(join(folder, 'scatter-1-stock.png'))) scattering(load);
  if (existsSync(join(folder, 'behind-1-wall.png'))) behind(load);
  if (existsSync(join(folder, 'field-1-bypass.png'))) field(load, false);
  if (existsSync(join(folder, 'graph-1-bypass.png'))) field(load, true);
  if (existsSync(join(folder, 'weather-1-dry.png'))) weather(load);
  if (existsSync(join(folder, 'weather-layers-dry.png'))) weatherLayers(load);
  if (existsSync(join(folder, 'weather-pair-alone.png'))) weatherPair(load);
  if (existsSync(join(folder, 'weather-samples-1-clear.png'))) weatherSamples(load);
  if (existsSync(join(folder, 'weather-sky-all.png'))) underSky(load);
  if (existsSync(join(folder, 'weather-night-stars.png'))) stormyNight(load);
  if (existsSync(join(folder, 'reflection-1-off.png'))) reflections(load);
  if (existsSync(join(folder, 'planar-1-off.png'))) planar(load);
  if (existsSync(join(folder, 'upscale-planar-forward-off.png'))) upscalePlanar(load);
  if (existsSync(join(folder, 'hidden-1-off-cold.png'))) hidden(load);
  if (existsSync(join(folder, 'pipeline-stock-off.png'))) pipeline(folder, load);
  if (existsSync(join(folder, 'state-initial.png'))) state(folder, load);
  if (existsSync(join(folder, 'page-off.png'))) pages(load);
  if (existsSync(join(folder, 'upscale-rays-forward-off.png')))
    upscaleRays(load, existsSync(join(folder, 'upscale-rays-forward-fallback.png')));
  if (existsSync(join(folder, 'ray-shadow-1-off.png')))
    rayShadows(load, existsSync(join(folder, 'ray-shadow-1-unsupported.png')));
  if (existsSync(join(folder, 'ray-shadow-empty-off.png'))) emptyRayShadows(load);
  if (existsSync(join(folder, 'ray-shadow-1-cut-off.png')))
    cutoutRayShadows(load, existsSync(join(folder, 'ray-shadow-1-cut-unsupported.png')));
  if (existsSync(join(folder, 'ray-shadow-4-mixed-plain.png'))) {
    const software = existsSync(join(folder, 'ray-shadow-4-mixed-unsupported.png'));
    for (const mapped of [false, true]) mixedRayShadows(load, software, mapped);
  }
  if (existsSync(join(folder, 'ray-transport-1-auto.png')))
    rayTransport(load, existsSync(join(folder, 'ray-transport-1-fallback.png')));
  if (existsSync(join(folder, 'sky-panorama.png'))) sky(load);
  if (existsSync(join(folder, 'open-sky-1-off.png')))
    openSky(load, false, existsSync(join(folder, 'open-sky-1-refine.png')));
  if (existsSync(join(folder, 'clear-sky-1-off.png'))) openSky(load, true);
  if (existsSync(join(folder, 'output-manual.png'))) outputPass(load, browser);
  if (existsSync(join(folder, 'deform-reference.png'))) deformation(load);
  if (existsSync(join(folder, 'occlusion-ambient-off.png'))) occlusion(load);
  if (existsSync(join(folder, 'debug-off.png'))) debugShapes(load);
  if (!images.size) throw new Error(`No Vulkan parity captures in ${folder}`);
  console.log(`${folder} passed ${images.size} image checks, exact repeat and recovery`);
  return images;
}

try {
  const paths = process.argv.slice(2), browser = paths.at(-1) === '--browser' && Boolean(paths.pop());
  const part = paths.at(-1) === '--part' && Boolean(paths.pop());
  const [candidate, reference, extra] = paths;
  if (!candidate || extra || (reference && resolve(candidate) === resolve(reference)))
    throw new Error('Use node tests/vulkan-images.mjs <vulkan-folder> [d3d12-folder] with separate captures.\n' +
      'With --browser at the end the first folder holds the pictures of a browser.\n' +
      'With --part the first folder holds only some of the pictures');
  if (part) {
    const names = readdirSync(candidate).filter(name => name.endsWith('.png'));
    const read = (folder, name) => Object.assign(PNG.sync.read(readFileSync(join(folder, name))), {path: join(folder, name)});
    if (!names.length) throw new Error(`No pictures in ${candidate}`);
    const worst = Math.max(...names.map(name => compare(read(candidate, name), read(reference, name), 2)));
    console.log(`Compared all RGBA channels in ${names.length} image pairs. Maximum difference ${worst}/255.`);
  }
  const actual = part ? null : check(candidate, browser);
  if (actual && reference) {
    const expected = check(reference);
    if (expected.size !== actual.size || [...actual.keys()].some(name => !expected.has(name)))
      throw new Error('Match the captured tests and RAYSYNAPSE_MATERIAL_MAPS in the two builds');
    compareHdr(actual, expected, browser);
    let worst = 0;
    const shared = [...actual].filter(([, image]) => !image.alone);
    for (const [name, image] of shared) {
      const native = expected.get(name);
      worst = Math.max(worst, compare(image, browser && native.blends ? blendInCodes(native) : native, 2));
    }
    console.log(`Compared all RGBA channels in ${shared.length} image pairs. Maximum difference ${worst}/255.`);
  }
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
