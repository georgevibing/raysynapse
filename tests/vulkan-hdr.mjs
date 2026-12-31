// SPDX-License-Identifier: MIT
// Offscreen scRGB captures use 1 = 80 nits. PFM stores unclipped linear RGB,
// bottom row first. The corresponding PNG clips at the chosen paper white.
import { readFileSync } from 'node:fs';

const curve = value => value <= .0031308 ? 12.92 * value : 1.055 * value ** (1 / 2.4) - .055;
const encode = value => Math.round(255 * Math.min(1, curve(value)));
const decode = value => value <= .04045 ? value / 12.92 : ((value + .055) / 1.055) ** 2.4;

function linear(image, scale) {
  const {path, width, height, data} = image;
  const file = path.replace(/\.png$/, '.pfm');
  const bytes = readFileSync(file);
  const header = Buffer.from(`PF\n${width} ${height}\n-1\n`);
  if (bytes.length !== header.length + 12 * width * height || !bytes.subarray(0, header.length).equals(header))
    throw new Error(`${file} expected ${width}×${height} little-endian RGB float map`);
  const result = new Float32Array(3 * width * height);
  for (let y = 0; y < height; ++y) {
    const row = header.length + (height - 1 - y) * 12 * width;
    for (let x = 0; x < width; ++x) {
      const i = y * width + x;
      for (let c = 0; c < 3; ++c) {
        const value = bytes.readFloatLE(row + (3 * x + c) * 4);
        const code = data[4 * i + c];
        if (!(value >= 0 && value <= 5 * scale) || Math.abs(encode(value / scale) - code) > 1)
          throw new Error(`${file} invalid scRGB ${value} at (${x},${y}) channel ${c}, PNG code ${code}`);
        result[3 * i + c] = value;
      }
      if (data[4 * i + 3] !== 255) throw new Error(`${path} HDR preview must be opaque`);
    }
  }
  image.scRGB = result;
  image.white = scale;
  return result;
}

// A native HDR window blends in linear light. The canvas of a browser holds sRGB codes and blends those, as in SDR, so a
// half transparent colour looks darker there. See the HUD in docs/hdr-display.md. `image.blends(x, y)` names the codes
// from 0 to 1 below and above such a colour as [under, over]. This turns the native picture into the one of a browser.
export function blendInCodes(image) {
  const data = Uint8Array.from(image.data);
  for (let i = 0; i < data.length; i += 4) {
    const layers = image.blends(i / 4 % image.width, Math.floor(i / 4 / image.width));
    if (!layers) continue;
    const [under, over] = layers, share = c => Math.abs(decode(over[c]) - decode(under[c]));
    const c = [0, 1, 2].reduce((most, next) => share(next) > share(most) ? next : most);
    const alpha = (decode(data[i + c] / 255) - decode(under[c])) / (decode(over[c]) - decode(under[c]));
    for (let k = 0; k < 3; ++k) data[i + k] = Math.round(255 * (under[k] + alpha * (over[k] - under[k])));
  }
  return {...image, data};
}
// What half of `over` leaves on `under`, in codes from 0 to 255.
export const half = (under, over, browser) => under.map((code, i) => browser
  ? Math.round(255 * (code + over[i]) / 2) : encode((decode(code) + decode(over[i])) / 2));

export function checkHdr(load, compare, checkPixel, edge, layers, toggled, browser) {
  const get = name => load('output-hdr-' + name, 288, 192);
  const scene = get('scene'), resized = load('output-hdr-resized', 253, 171);
  for (const name of ['fallback', 'off']) compare(edge, get(name), 0);
  for (const name of ['rejected', 'restored']) compare(scene, get(name), 0);
  compare(layers, get('layers'), 1);
  const focus = get('focus');
  toggled([focus, scene, get('focus-again')], [142, 47, 211, 129], 4, .35);
  linear(focus, 2);
  // Unlit 0.5 cd/m² and a card with red 0.8 + 2.0 cd/m². The lift above
  // the ordinary Reinhard curve is cubic in its strongest channel.
  const exposed = n => {
    const mapped = n / (1 + n);
    return 2 * mapped * (1 + 4 * mapped ** 3);
  };
  for (const image of [scene, resized]) {
    const rgb = linear(image, 2);
    const x = Math.floor(image.width / 2 + .4 * image.height / 2.35);
    const y = Math.floor(image.height / 2 - .1 * image.height / 2.35);
    const card = rgb[3 * (y * image.width + x)];
    if (Math.abs(rgb[0] - exposed(.5)) > .002 || Math.abs(card - exposed(2.8)) > .01)
      throw new Error(`${image.path} unexpected linear grey ${rgb[0]} or highlight ${card}`);
  }
  const hud = get('hud'), bright = get('brighter'), sdr = get('sdr-hud');
  compare(hud, get('kept'), 0);
  compare(hud, bright, 0);
  const a = linear(hud, 2), b = linear(bright, 4);
  for (let i = 0; i < a.length; ++i)
    if (b[i] !== 2 * a[i]) throw new Error(`${bright.path} doubling paper white failed at RGB index ${i}`);
  if (a[3 * (32 * hud.width + 192)] !== 2)
    throw new Error(`${hud.path} HUD white did not reach 160 nits`);
  const clear = [.02, .06, .18];
  for (const image of [hud, sdr]) {
    checkPixel(image, 4, 4, [...clear.map(c => Math.round(c * 255)), 255], 'clear', 1);
    checkPixel(image, 192, 32, [255, 255, 255, 255], 'paper white', 0);
    checkPixel(image, 240, 32, [51, 102, 153, 255], 'HUD tint', 1);
    checkPixel(image, 16, 16, [156, 156, 156, 255], 'retained SDR target', 1);
    checkPixel(image, 96, 52, [...[2.8, .8, .3].map(n => encode(n / (1 + n))), 255], 'SDR target card', 1);
  }
  const tint = [.8, .1, .2];
  checkPixel(hud, 184, 96, [...half(clear, tint, browser), 255], browser ? 'HUD blend in codes' : 'linear HUD blend', 1);
  for (const image of [hud, bright, get('kept')])
    image.blends = (x, y) => x >= 168 && x < 216 && y >= 80 && y < 128 && [clear, tint];
  console.log('Checked five raw scRGB maps, paper white, HDR clipping and the SDR feed');
}

// The display stores binary16, so two APIs may part by one step at this magnitude. After the focus blur a few values part
// by more. Measured on 31 December 2026 on an RTX 4090, Vulkan against Direct3D 12: 7 of 165,888 values differ, 6 by one
// step and 1 by two. The scene without the blur, its resized copy and both pictures with an interface are equal in every
// value, so the difference comes from the programs of the blur. Which of their operations rounds it is not known.
// These limits are for native APIs. The canvas of a browser holds sRGB codes as half floats, so its values are compared
// as such codes, and each may part by one step. Colours that were blended there are compared in the PNG alone.
const focused = {steps: 2, most: 16};

const step = value => 2 ** Math.max(-24, Math.floor(Math.log2(value)) - 10);
function compareCodes(name, image, native) {
  for (let i = 0; i < native.scRGB.length; ++i) {
    // The first row of a raw map is the bottom row of the picture.
    const pixel = Math.floor(i / 3), row = Math.floor(pixel / native.width);
    if (native.blends?.(pixel % native.width, native.height - 1 - row)) continue;
    const [a, b] = [image, native].map(({scRGB, white}) => curve(scRGB[i] / white));
    const unit = step(Math.max(a, b));
    if (!(Math.abs(Math.round(a / unit) - Math.round(b / unit)) <= 1))
      throw new Error(`${name} canvas code at RGB index ${i} differed by more than 1 FP16 step`);
  }
}

export function compareHdr(actual, expected, browser = false) {
  for (const [name, image] of actual) {
    if (!image.scRGB) continue;
    const native = expected.get(name), reference = native.scRGB;
    if (browser) {
      compareCodes(name, image, native);
      continue;
    }
    const {steps, most} = name === 'output-hdr-focus' ? focused : {steps: 1, most: Infinity};
    let differ = 0;
    for (let i = 0; i < reference.length; ++i) {
      if (image.scRGB[i] === reference[i]) continue;
      const unit = step(Math.max(reference[i], image.scRGB[i]));
      if (!(Math.abs(image.scRGB[i] - reference[i]) <= steps * unit))
        throw new Error(`${name} scRGB at RGB index ${i} differed by more than ${steps} FP16 step${steps > 1 ? 's' : ''}`);
      if (++differ > most) throw new Error(`${name} scRGB differed in more than ${most} values`);
    }
  }
}
