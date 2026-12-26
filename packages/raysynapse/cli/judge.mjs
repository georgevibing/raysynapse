// SPDX-License-Identifier: MIT
// What a picture is like in numbers, and what they say. `npx raysynapse shot` and `./dev shot` of the C++ starter share this.

/** Brightness as the screen shows it, from 0 to 1, of RGBA bytes. `every` looks at one pixel in so many. Runs in a page too, so it uses nothing from outside. */
export function lightOf(pixels, every = 1) {
  const light = [], short = (value, digits = 3) => Number(value.toFixed(digits));
  let sum = 0, colour = 0, black = 0, white = 0;
  for (let i = 0; i < pixels.length; i += 4 * every) {
    const [r, g, b] = [pixels[i] / 255, pixels[i + 1] / 255, pixels[i + 2] / 255], y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    light.push(y);
    sum += y;
    colour += Math.max(r, g, b) - Math.min(r, g, b);
    black += Math.max(r, g, b) < 0.012;
    white += Math.min(r, g, b) > 0.988;
  }
  light.sort((a, b) => a - b);
  const count = light.length, at = (share) => short(light[Math.min(count - 1, Math.floor(share * count))]);
  return { mean: short(sum / count), dark: at(0.05), middle: at(0.5), bright: at(0.95), black: short((100 * black) / count, 1), white: short((100 * white) / count, 1), colour: short(colour / count) };
}

/** What the numbers of a picture say. Night scenes are dark on purpose, so these are hints. */
export function judge({ mean, dark, middle, bright, black, white, colour }) {
  const said = [];
  if (bright < 0.02) return ['The picture is black. Check the camera, the lamps and the sky'];
  if (bright - dark < 0.04) return [`The picture is one flat colour. ${mean > 0.9 ? 'It is far too bright' : 'Check the camera and the fog'}`];
  if (white > 8) said.push(`${white}% is pure white. Lower the light or lighting.exposure`);
  if (black > 25) said.push(`${black}% is pure black. Raise the sky light, or add a dim fill`);
  if (bright < 0.3) said.push(`Even the bright parts are dark (${bright}). Raise lighting.exposure or the key light`);
  if (bright - dark < 0.25 && bright >= 0.3) said.push(`Little contrast: from ${dark} to ${bright}. Lower the fog or the sky light, or raise the sun`);
  if (middle > 0.75) said.push(`Most of it is very bright (${middle}). Lower lighting.exposure`);
  if (colour < 0.03) said.push('Almost no colour. Give the key light or the sky a tint, and the materials a base colour');
  return said;
}
