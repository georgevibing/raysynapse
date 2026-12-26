// SPDX-License-Identifier: MIT
// The public types as short pages for AI agents and for `npx raysynapse docs`: one line for each setting or method, with its
// default and its comment. The .d.ts files say the same in five times as many words. build.mjs writes these pages into the package.
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

/** The pages: a name, a title, what to import, the files to read and the options structs that belong to it. */
export const pages = [
  ['renderer', 'Renderer, support and errors', 'raysynapse', ['renderer', 'support', 'errors', 'options'], ['Budget', 'LightGrid', 'ViewSettings', 'Output', 'Quality']],
  ['objects', 'Models, copies, lamps and materials', 'raysynapse', ['objects', 'images', 'surfaces', 'pose', 'math'], ['LightSettings', 'Material', 'MaterialLobes', 'IndirectSurface', 'ReflectionPlane']],
  ['light', 'Sun, sky, exposure, fog and shadows', 'raysynapse', ['sky'], ['Lighting', 'Exposure', 'Fog', 'FogVolume', 'ContactShadows', 'AmbientOcclusion', 'BodyShade']],
  ['weather', 'Open sky, clouds, weather and wet ground', 'raysynapse', [], ['OpenSky', 'SkyAir', 'SkyClouds', 'SkyStorm', 'SkyHighClouds', 'SkyTrail', 'SkyLook', 'LightningLook', 'Weather', 'GroundWater', 'WeatherLook', 'OpenSkyState', 'SkyLight', 'WeatherState', 'WeatherNumbers', 'WeatherClouds']],
  ['effects', 'Effects and the finished picture', 'raysynapse', [], ['Effects', 'Finish', 'Outline', 'Cutaway', 'ScreenReflections']],
  ['cameras', 'Cameras and film shots', 'raysynapse', ['camera', 'cameras'], ['Lens', 'CameraState', 'Body', 'Orbit', 'Offer', 'Comfort', 'CameraKey', 'FilmShot']],
  ['scenery', 'Fire, terrain and levels', 'raysynapse', ['scenery'], ['Volume', 'VolumeSource', 'VolumeSolid', 'VolumeMover', 'FlameLook', 'SmokeLook', 'VolumeSparks', 'Heights', 'TerrainSettings', 'TerrainCost']],
  ['debug', 'Debug shapes, profiler and memory', 'raysynapse', ['debug', 'sheet', 'profiler'], ['DebugStyle', 'DebugDrawStats']],
  ['stats', 'What renderer.stats answers', 'raysynapse', [], ['StageStats', 'LightStats', 'ShadowStats', 'BodyShadeStats', 'TemporalState', 'ReflectionState', 'OutlineState', 'GeometryState', 'CullingState', 'ImageState', 'LightPointState', 'OutputState', 'ExposureReading', 'RasterStorage', 'TextureStats', 'VolumeState', 'OpenSkyState', 'SkyLight', 'WeatherState', 'WeatherNumbers', 'WeatherClouds']],
  ['particles', 'Particles, trails and decals', 'raysynapse/particles', ['particles', 'particles.gen'], []],
  ['physics', 'Physics', 'raysynapse/physics', ['physics', 'physics.gen'], []],
  ['animation', 'Animation graph', 'raysynapse/animation', ['animation', 'animation.gen'], []],
  ['navigation', 'Pathfinding, flying and swimming', 'raysynapse/navigation', ['navigation', 'volume', 'navigation.gen'], []],
  ['input', 'Input', 'raysynapse/input', ['input', 'input.gen'], []],
  ['sound', 'Sound', 'raysynapse/sound', ['sound', 'sound.gen'], []],
  ['save', 'Saves and settings', 'raysynapse/save', ['save'], []],
];
const leaveOut = new Set(['Structs', 'Names']);

const spaces = (text) => text.replace(/\s+/g, ' ').trim();

/** Cut a text into its statements or members: what stands between two `;` or after a closing `}`, each with the comment above it. */
function parts(text) {
  const found = [];
  let doc = '', start = 0, depth = 0;
  const end = (at) => { const code = text.slice(start, at).trim(); if (code) found.push({ doc, code }); doc = ''; };
  for (let i = 0; i < text.length; ++i) {
    if (text.startsWith('/*', i)) {
      const close = text.indexOf('*/', i) + 2;
      if (!depth && !text.slice(start, i).trim()) { if (text.startsWith('/**', i)) doc = text.slice(i, close); start = close; }
      i = close - 1;
    } else if (text.startsWith('//', i)) i = text.indexOf('\n', i);
    else if (`'"\``.includes(text[i])) { const quote = text[i]; while (text[++i] !== quote) if (text[i] === '\\') ++i; } // A text can hold any of these signs.
    else if ('({['.includes(text[i])) ++depth;
    else if (')}]'.includes(text[i])) {
      if (!--depth && text[i] === '}' && /^\s*(?:export )?(?:declare )?(?:abstract )?(?:interface|class)\b/.test(text.slice(start, i))) { end(i + 1); start = i + 1; }
    } else if (text[i] === ';' && !depth) { end(i); start = i + 1; }
  }
  end(text.length);
  return found;
}
function comment(doc) {
  const lines = doc.replace(/^\/\*\*|\*\/$/g, '').split('\n').map((line) => line.replace(/^\s*\* ?/, '')).join('\n').replace(/```[\s\S]*?```/g, '').replace(/\{@link ([^}]+)\}/g, '`$1`');
  const [text, ...tags] = lines.split(/(?:^|\s)@(?=[a-z])/), fallback = tags.find((tag) => tag.startsWith('defaultValue'));
  return { text: spaces(text), fallback: fallback && spaces(fallback.slice('defaultValue'.length)) };
}
const plain = (code) => spaces(code.replace(/\/\*[\s\S]*?\*\//g, '')).replaceAll('readonly ', '');

/** One line for each member. A getter and its setter are one field. */
function members(body) {
  const list = parts(body), setters = new Set(list.map(({ code }) => code.match(/^set (\w+)\(/)?.[1]).filter(Boolean));
  return list.flatMap(({ doc, code }) => {
    if (/^(?:set \w+\(|#|private\b|constructor\b|static _)/.test(code)) return [];
    const { text, fallback } = comment(doc), getter = code.match(/^get (\w+)\(\)/)?.[1];
    const line = plain(code).replace(/^get (\w+)\(\)/, '$1') + (fallback === undefined ? '' : ` = ${fallback}`);
    return [`- \`${line}\`${getter && !setters.has(getter) ? ' (read only)' : ''}${text ? ` ${text}` : ''}`];
  });
}

function declarations(file, only) {
  const out = new Map();
  for (const { doc, code } of parts(readFileSync(file, 'utf8'))) {
    const [, kind, name] = code.match(/^export (?:declare )?(?:abstract )?(interface|class|type|function|const) (\w+)/) ?? [];
    if (!name || leaveOut.has(name) || (only && !only.includes(name))) continue;
    const { text } = comment(doc), open = code.indexOf('{'), body = () => members(code.slice(open + 1, code.lastIndexOf('}')));
    const said = text ? [text] : [];
    if (kind === 'interface' || kind === 'class') out.set(name, [`### ${plain(code.slice(0, open)).replace(/^export (?:declare )?(?:interface|class) /, '')}`, ...said, ...body()].join('\n'));
    else if (kind === 'type' && /^export type \w+ = \{/.test(plain(code)) && code.trimEnd().endsWith('}')) out.set(name, [`### ${name}`, ...said, ...body()].join('\n'));
    else out.set(name, `- ${kind === 'type' ? 'type ' : ''}\`${plain(code).replace(/^export (?:declare )?(?:type|function|const) /, '')}\`${text ? ` ${text}` : ''}`);
  }
  return out;
}

/** Every page as text, from the folder with the .d.ts files. Throws when a struct of the options has no page. */
export function digest(dist) {
  const file = (name) => join(dist, `${name}.d.ts`), made = new Map(), options = declarations(file('options.gen')), used = new Set();
  const enums = [...options].filter(([, text]) => text.startsWith('- type'));
  for (const [id, title, from, files, structs] of pages) {
    const found = files.flatMap((name) => [...declarations(file(name)).values()]);
    for (const name of structs) {
      if (!options.has(name)) throw Error(`digest.mjs asks for ${name}, which options.gen.d.ts no longer has`);
      used.add(name);
      found.push(options.get(name));
    }
    const body = found.join('\n\n'), named = enums.filter(([name]) => new RegExp(`\\b${name}\\b`).test(body)).map(([, text]) => text);
    // Short lines first, so that a list of types and functions stays together.
    const flat = found.filter((part) => part.startsWith('- ')), blocks = found.filter((part) => !part.startsWith('- '));
    made.set(id, [`# ${title}`, `From \`${from}\`. Metres, seconds, radians and linear colour, unless a line says otherwise. \`= x\` is the default.`, ...blocks, ...(flat.length || named.length ? ['### Functions and types', [...flat, ...named].join('\n')] : [])].join('\n\n') + '\n');
  }
  const forgotten = [...options.keys()].filter((name) => !used.has(name) && !options.get(name).startsWith('- '));
  if (forgotten.length) throw Error(`Give ${forgotten.join(', ')} a page in packages/raysynapse/digest.mjs`);
  return made;
}
