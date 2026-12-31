// SPDX-License-Identifier: MIT
// Offscreen scRGB captures use 1 = 80 nits. PFM stores unclipped linear RGB,
// bottom row first. The corresponding PNG clips at the chosen paper white.
import { readFileSync } from 'node:fs';

const encode = value => Math.round(255 * Math.min(1, value <= .0031308
  ? 12.92 * value : 1.055 * value ** (1 / 2.4) - .055));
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
  return result;
}

export function checkHdr(load, compare, checkPixel, edge, layers, toggled) {
  const get = name => load('output-hdr-' + name, 288, 192);
  const scene = get('scene'), resized = load('output-hdr-resized', 253, 171);
  for (const name of ['fallback', 'off']) compare(edge, get(name), 0);
  for (const name of ['rejected', 'restored']) compare(scene, get(name), 0);
  compare(layers, get('layers'), 1);
  const focus = get('focus');
  toggled([focus, scene, get('focus-again')], [142, 47, 211, 129], 4, .35);
  // The blur rounds to half floats several times, so two compilers may part by more than the last bit. Check its raw
  // values against its own preview only. The previews of two APIs still compare.
  linear({...focus}, 2);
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
  const blend = [.8, .1, .2].map((c, i) => encode(.5 * (decode(c) + decode(clear[i]))));
  checkPixel(hud, 184, 96, [...blend, 255], 'linear HUD blend', 1);
  console.log('Checked five raw scRGB maps, paper white, HDR clipping and the SDR feed');
}

export function compareHdr(actual, expected) {
  for (const [name, image] of actual) {
    if (!image.scRGB) continue;
    const reference = expected.get(name).scRGB;
    for (let i = 0; i < reference.length; ++i) {
      // The display stores binary16. Allow at most one step at this magnitude.
      const unit = 2 ** Math.max(-24, Math.floor(Math.log2(Math.max(reference[i], image.scRGB[i]))) - 10);
      if (Math.abs(image.scRGB[i] - reference[i]) > unit)
        throw new Error(`${name} scRGB at RGB index ${i} differed by more than one FP16 step`);
    }
  }
}
