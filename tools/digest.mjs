// Header-driven API digest generator for RaySynapse.
// Reads public C++23 headers under raysynapse/ and examples/starter/template/ and writes
// concise Markdown reference files under docs/api/ plus an index.
// Zero third-party dependencies.
import { mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

export const BUDGETS = Object.freeze({
  indexMaxLines: 120,
  moduleMaxLines: 420,
  totalMaxLines: 4550, // An agent reads the index and one or two pages, never all.
});

export const MODULES = Object.freeze([
  {
    id: 'host',
    title: 'Starter Host',
    target: 'starter template',
    include: '#include "host/world.hpp" // + game.hpp, hud.hpp, state.hpp, raster.hpp, moves.hpp',
    summary: 'Game base class, input, world loading, presets, HUD overlay, free flight and state snapshot.',
    headers: [
      'examples/starter/template/host/game.hpp',
      'examples/starter/template/host/world.hpp',
      'examples/starter/template/host/hud.hpp',
      'examples/starter/template/host/state.hpp',
      'examples/starter/template/raster.hpp',
      'examples/starter/template/moves.hpp',
    ],
    skipSymbols: new Set([
      'PackStamp', 'Description', 'Fit', 'fit', 'readDescription',
      'appendJsonString', 'appendJsonNumber', 'appendJsonVec3',
      'ObjectState', 'StateSnapshot', 'fillState', 'serializeStateJson',
      'minimumSize', 'maximumSize', 'scripted',
    ]),
    note: 'Internal serialization helpers (`Description`, `PackStamp`, `serializeStateJson`) remain in `host/world.hpp` and `host/state.hpp`.',
  },
  {
    id: 'stage',
    title: 'Stage',
    target: 'RaySynapse::stage',
    include: '#include <raysynapse/stage/stage.hpp>',
    summary: 'Load, spawn, move, tint, retexture, animate and unload models at run time with handles and budgets, and put level files on a stage.',
    headers: ['raysynapse/stage/stage.hpp', 'raysynapse/stage/level.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'pipeline',
    title: 'Pipeline, Exposure and HDR Output',
    target: 'RaySynapse::device',
    include: '#include <raysynapse/device/pipeline.hpp>',
    summary: 'Photometric GPU pipeline with shadows, sun cascades, automatic exposure, HDR display output, custom shaders and multi-view targets.',
    headers: ['raysynapse/device/pipeline.hpp', 'raysynapse/device/resolve.hpp', 'raysynapse/device/field.hpp', 'raysynapse/device/output.hpp', 'raysynapse/device/ray-shadows.hpp'],
    skipSymbols: new Set(['lightView', 'InferredFlag']), // InferredFlag reads and writes like a bool.
  },
  {
    id: 'diffuse-light',
    title: 'Diffuse Light and Contact Shadows',
    target: 'RaySynapse::device',
    include: '#include <raysynapse/device/pipeline.hpp>',
    summary: 'Scene lighting, probe traversal, ambient occlusion and light points for Pipeline.',
    headers: ['raysynapse/device/light-points.hpp', 'raysynapse/device/ambient-occlusion.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'upscaling',
    title: 'Upscaling Settings and State',
    target: 'RaySynapse::device',
    include: '#include <raysynapse/device/upscaling.hpp>',
    summary: 'Optional per-view mode, technique, support, fallback reasons and owned completed-picture state.',
    headers: ['raysynapse/device/upscaling.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'volumes',
    title: 'Live Fire and Smoke',
    target: 'RaySynapse::device',
    include: '#include <raysynapse/device/pipeline.hpp>',
    summary: 'Volume, its sources, solids, movers, colours and sparks for `Pipeline::setVolumes`, and VolumeState.',
    headers: ['raysynapse/device/volume.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'device',
    title: 'Forward Device, HUD and Frame Stats',
    target: 'RaySynapse::device',
    include: '#include <raysynapse/device/device.hpp>',
    summary: 'Direct forward Device, Lighting, Config, TextureStats, UASTC pre-transcoding, Hud composition, HostPicture, RenderTarget and FrameStats.',
    headers: [
      'raysynapse/device/device.hpp',
      'raysynapse/device/hud.hpp',
      'raysynapse/device/pictures.hpp',
      'raysynapse/device/frame-stats.hpp',
    ],
    skipSymbols: new Set(['Uniforms', 'makeUniforms', 'validateLighting', 'HudQuad']),
    note: 'Low-level uniform packing (`Uniforms`, `HudQuad`) remains in `raysynapse/device/device.hpp` and `raysynapse/device/hud.hpp`.',
  },
  {
    id: 'render',
    title: 'Render Core, Camera, Materials and Textures',
    target: 'RaySynapse::render',
    include: '#include <raysynapse/render/camera.hpp> // + scene.hpp, material.hpp, frame.hpp, texture-format.hpp, mesh.hpp, append.hpp, skinning.hpp, thickness.hpp, cornea.hpp',
    summary: 'Perspective/orthographic camera, ray picking, Scene, Material, ViewInput, Texture Format/CompressionSupport, MeshBuilder and raycast.',
    headers: [
      'raysynapse/render/camera.hpp',
      'raysynapse/render/material.hpp',
      'raysynapse/render/frame.hpp',
      'raysynapse/render/scene.hpp',
      'raysynapse/render/texture-format.hpp',
      'raysynapse/render/mesh.hpp',
      'raysynapse/render/append.hpp',
      'raysynapse/render/skinning.hpp',
      'raysynapse/render/thickness.hpp',
      'raysynapse/render/cornea.hpp',
    ],
    skipSymbols: new Set(['Instance', 'CutPolicy', 'FrameView', 'ShadowView', 'FramePacket', 'checkPoser', 'Deformation']),
    note: 'Low-level pass encoding (`Renderer`, `DrawQueue`, `Visibility`, `Lod`, `Weather`, `Fx`) stays in `raysynapse/render/README.md`.',
  },
  {
    id: 'cameras',
    title: 'Game Cameras',
    target: 'RaySynapse::render',
    include: '#include <raysynapse/render/camera-director.hpp> // + camera-rig.hpp, camera-shots.hpp',
    summary: 'Follow, orbit and free-flight cameras, lenses, and a `Director` that blends, cuts, shakes and keeps out of walls, and film shots.',
    headers: ['raysynapse/render/camera-rig.hpp', 'raysynapse/render/camera-director.hpp', 'raysynapse/render/camera-shots.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'lights',
    title: 'Local Lights, Shadow Pages and Environment',
    target: 'RaySynapse::render + RaySynapse::materials',
    include: '#include <raysynapse/render/lights.hpp> // + shadow-pages.hpp, materials/environment.hpp',
    summary: 'Point/spot lights, camera-fitted sun shadow cascades, shadow page options and baked IBL Environment.',
    headers: [
      'raysynapse/render/lights.hpp',
      'raysynapse/render/shadow-pages.hpp',
      'raysynapse/materials/environment.hpp',
    ],
    skipSymbols: new Set(['State', 'Update', 'validate', 'GUARD', 'Set']),
    note: 'Internal shadow scheduler types (`Set`, `State`, `Update`) remain in `raysynapse/render/shadow-pages.hpp` and `raysynapse/render/lights.hpp`.',
  },
  {
    id: 'animation',
    title: 'Animation, Graph and Attachments',
    target: 'RaySynapse::animation',
    include: '#include <raysynapse/animation/graph.hpp> // + animation.hpp, attachments.hpp',
    summary: 'Rig, clip Player, blend-space animation Graph and Animator (IK, look-at, events, root motion), and joint attachment().',
    headers: [
      'raysynapse/animation/animation.hpp',
      'raysynapse/animation/graph.hpp',
      'raysynapse/animation/attachments.hpp',
    ],
    skipSymbols: new Set(['Binding', 'Influence', 'Delta', 'Morph', 'Channel', 'Interpolation', 'Track', 'Clip', 'sampleTrack']),
    note: 'Low-level track/morph asset structs (`Binding`, `Influence`, `Track`) remain in `raysynapse/animation/animation.hpp`.',
  },
  {
    id: 'text',
    title: 'Unicode HUD Text',
    target: 'RaySynapse::text',
    include: '#include <raysynapse/text/hud.hpp>',
    summary: 'TrueType/OpenType font loading, fallback chains, wrapping layout and HUD text drawing. RaySynapse::shaping adds joined letters and both directions.',
    headers: ['raysynapse/text/fonts.hpp', 'raysynapse/text/hud.hpp', 'raysynapse/text/shaping.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'input',
    title: 'Input',
    target: 'RaySynapse::input',
    include: '#include <raysynapse/input/input.hpp>',
    summary: 'Actions of a player from keyboard, mouse, gamepads and touch: presses, holds, sticks, camera turns, sets, prompts, rumble and the devices behind them.',
    headers: ['raysynapse/input/input.hpp', 'raysynapse/input/controls.hpp', 'raysynapse/input/keys.hpp', 'raysynapse/input/shape.hpp'],
    skipSymbols: new Set(['keys', 'KeyInfo', 'info', 'keyFromScan', 'keyFromCode', 'shape', 'Shape', 'presses', 'shapeAxis', 'pressedAt']),
    note: 'The table of keys with their codes is in `raysynapse/input/keys.hpp`.',
  },
  {
    id: 'save',
    title: 'Save games and settings',
    target: 'RaySynapse::save',
    include: '#include <raysynapse/save/save.hpp>',
    summary: 'Saved games with slots, facts, parts and autosaves, settings that stay, and the functions that say what belongs to a type.',
    headers: ['raysynapse/save/store.hpp', 'raysynapse/save/settings.hpp', 'raysynapse/save/fields.hpp', 'raysynapse/save/value.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'navigation',
    title: 'Find the way',
    target: 'RaySynapse::navigation',
    include: '#include <raysynapse/navigation/crowd.hpp>',
    summary: 'The ground of a level, paths over it, obstacles, doors, links and many people who walk at once. Air and water, and many who fly or swim.',
    headers: ['raysynapse/navigation/navigation.hpp', 'raysynapse/navigation/crowd.hpp', 'raysynapse/navigation/volume.hpp', 'raysynapse/navigation/flock.hpp', 'raysynapse/navigation/scene.hpp', 'raysynapse/navigation/level.hpp', 'raysynapse/navigation/bodies.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'characters',
    title: 'Characters, vehicles, water and what breaks',
    target: 'RaySynapse::physics',
    include: '#include <raysynapse/physics/character.hpp>',
    summary: 'Characters that walk, ragdolls that flinch, fall and get up, cars, bikes and tanks, walls that fall to pieces and water that carries. Part of the physics module.',
    headers: ['raysynapse/physics/character.hpp', 'raysynapse/physics/ragdoll.hpp', 'raysynapse/physics/vehicle.hpp', 'raysynapse/physics/breakable.hpp', 'raysynapse/physics/water.hpp'],
    skipSymbols: new Set(),
    note: 'Ragdolls also need `RaySynapse::animation`.',
  },
  {
    id: 'physics',
    title: 'Physics',
    target: 'RaySynapse::physics',
    include: '#include <raysynapse/physics/physics.hpp>',
    summary: 'Bodies, shapes, layers, triggers, contacts, joints, rays and sweeps, and levels that are solid.',
    headers: ['raysynapse/physics/physics.hpp', 'raysynapse/physics/shapes.hpp', 'raysynapse/physics/scene.hpp', 'raysynapse/physics/stage.hpp'],
    skipSymbols: new Set(),
    note: 'Without a stage, `physics.hpp` alone needs only GLM.',
  },
  {
    id: 'sound',
    title: 'Sound',
    target: 'RaySynapse::sound',
    include: '#include <raysynapse/sound/sound.hpp>',
    summary: 'Mixer that plays files by name on Windows and in the browser: voices, groups, fades, places, the listener, state and problems.',
    headers: ['raysynapse/sound/sound.hpp', 'raysynapse/sound/backend.hpp'],
    skipSymbols: new Set(['statusName', 'readFile']),
    note: 'The mixing core and its commands are in `raysynapse/sound/core.hpp`.',
  },
  {
    id: 'assets',
    title: 'Asset Packs and Background Streaming',
    target: 'RaySynapse::assets + RaySynapse::assets-stream',
    include: '#include <raysynapse/assets/stream.hpp>',
    summary: 'Synchronous pack reading (`loadScene`), cancellation scopes and non-blocking background `Stream<T>`.',
    headers: ['raysynapse/assets/pack.hpp', 'raysynapse/assets/stream.hpp', 'raysynapse/assets/pages.hpp'],
    skipSymbols: new Set(['require', 'Reader']),
    note: 'Low-level binary `Reader` stays in `raysynapse/assets/pack.hpp`.',
  },
  {
    id: 'gameplay',
    title: 'Pooled Actors and BVH Picking',
    target: 'RaySynapse::render',
    include: '#include <raysynapse/render/gameplay.hpp>',
    summary: 'Fixed-topology pooled `game::World`, per-actor `Style` and BVH-accelerated `Picker` for custom loops.',
    headers: ['raysynapse/render/gameplay.hpp'],
    skipSymbols: new Set(),
  },
  {
    id: 'debug',
    title: 'Debugging Tools',
    target: 'RaySynapse::render',
    include: '#include <raysynapse/render/profile-panel.hpp> // + profile.hpp, console.hpp, console-panel.hpp, memory.hpp, time-control.hpp, debug-draw.hpp, ../stage/inspect.hpp, ../device/picture-layers.hpp, ../device/lost-device.hpp',
    summary: 'A profiler for the game and the graphics card, a console and a log, what fills the memory, pause and single steps, what a picked object is, shapes and words in the world, the layers of a picture, and the report of a stopped graphics card.',
    headers: ['raysynapse/render/profile.hpp', 'raysynapse/render/profile-panel.hpp', 'raysynapse/render/console.hpp', 'raysynapse/render/console-panel.hpp', 'raysynapse/render/memory.hpp', 'raysynapse/device/console-commands.hpp', 'raysynapse/device/capture-tool.hpp', 'raysynapse/device/last-pass.hpp', 'raysynapse/render/time-control.hpp', 'raysynapse/render/debug-history.hpp', 'raysynapse/input/time-keys.hpp', 'raysynapse/stage/inspect.hpp', 'raysynapse/render/debug-draw.hpp', 'raysynapse/render/light-shapes.hpp', 'raysynapse/sound/debug-shapes.hpp', 'raysynapse/device/picture-layers.hpp', 'raysynapse/device/lost-device.hpp'],
    skipSymbols: new Set(),
  },
]);

const SKIP_NAMESPACES = new Set(['detail', 'ibl', 'mesh_detail', 'attachment_detail', 'map_detail', 'thickness_detail', 'doll_detail']);

const MAINTAINER_NOTE = /^(?:SPDX-|---|===|Must match\b|Values \d+\.\.\d+ preserve\b|See publish\.mjs\b|Like game::World\b)/i;

const FACTUAL_SENTENCE = new RegExp(
  [
    // Throws, errors, refusal, return contracts, null/empty cases
    '\\b(?:throw|throws|thrown|invalid_argument|length_error|logic_error|out_of_range|runtime_error|Full|reject|rejects|refuse|refuses|returns? false|false for|false when|empty when|empty for|empty otherwise|empty before|empty after|empty until|empty releases?|empty restores?|empty removes?|null(?:\\s+(?:for|with|when|if|before|after|until|unless|otherwise))?|nullptr|nullopt|no value|leaves? .* unchanged|changes nothing|before anything changes)\\b',
    // Units, defaults, ranges, limits, requirements
    '\\b(?:metres?|meters?|radians?|degrees?|seconds?|nits?|candela|EV100|EV\\b|bytes?|KiB|MiB|pixels?|texels?|Hz|1/s|linear|sRGB|default|zero|negative|positive|minimum|maximum|limit|limits|range|within|at least|at most|must(?:\\s+not)?|needs?|requires?)\\b',
    '\\[[0-9.-]+\\s*,\\s*[0-9.-]+\\]|\\([0-9.-]+\\s*,\\s*[0-9.-]+\\]',
    // Lifetimes, borrows, ownership, invalidation, allocation, threading
    '\\b(?:borrow|borrows|borrowed|outlive|outlives|lifetime|valid until|stays? valid|stay alive|keep .* alive|keeps? (?:it|them|their|the) (?:alive|contents?)|stable address|invalidate|invalidates|thread|allocate|allocates|never allocate|between frames|before drawing|before the next|before the call|before this call|after the call|after update|after renderTo|while queued|until the next|can release|may (?:change|free)|unloaded|destroyed|stale|foreign|released|expires?|expire)\\b',
    // Coordinates, spaces, preconditions
    '\\b(?:only when|exclusive with|cannot be|does not|ignored|optional|clamped|normalized|unwrapped|right-handed|top-left|actor-space|world-space|joint-space|per frame|per-frame|once a frame|every frame|wait|waits)\\b',
  ].join('|'),
  'i',
);

// Split prose into sentences without breaking on decimals (0.25), C++ scopes (::), or common abbreviations.
function splitSentences(text) {
  const sentences = [];
  let start = 0;
  for (let i = 0; i < text.length; ++i) {
    if (text[i] === '.' && (i + 1 === text.length || text[i + 1] === ' ')) {
      const prev = i > 0 ? text[i - 1] : '';
      const next = i + 2 < text.length ? text[i + 2] : '';
      // Do not split inside decimal literals like "0.25" or ellipses "..." or "e.g." / "i.e."
      if (/\d/.test(prev) && /\d/.test(text[i + 1] ?? '')) continue;
      if (prev === '.' || text[i + 1] === '.') continue;
      if (/(?:e\.g|i\.e)$/i.test(text.slice(Math.max(0, i - 3), i + 1))) continue;
      if (i + 1 === text.length || /[A-Z0-9`\[({+-]/.test(next)) {
        const s = text.slice(start, i + 1).trim();
        if (s) sentences.push(s);
        start = i + 2;
      }
    }
  }
  const tail = text.slice(start).trim();
  if (tail) sentences.push(tail);
  return sentences;
}

// Keep every factual sentence from a header comment (units, defaults, limits, lifetimes,
// borrows, invalidation, preconditions and throws) plus the opening summary sentence;
// drop maintainer notes and narrative fluff without truncating facts.
function summarizeComment(lines) {
  if (!lines || lines.length === 0) return '';
  const cleaned = lines
    .map((l) => l.replace(/^\s*\/\/\/?\s?/, '').trim())
    .filter((l) => l && !/^(?:SPDX-|---|===)/i.test(l));
  if (cleaned.length === 0) return '';
  // Join BEFORE splitting into sentences so multi-line maintainer notes (e.g. "Values 0..4 preserve
  // ... cross-platform texture support.") are removed as whole sentences instead of starting mid-sentence (M2).
  const joined = cleaned.join(' ').replace(/\s+/g, ' ').trim();
  const sentences = splitSentences(joined).filter((s) => !MAINTAINER_NOTE.test(s));
  if (sentences.length === 0) return '';
  const kept = [];
  for (let i = 0; i < sentences.length; ++i) {
    const s = sentences[i];
    if (i === 0 || FACTUAL_SENTENCE.test(s)) kept.push(s);
  }
  return kept.join(' ');
}

// Preprocess raw header source: drop RAYSYNAPSE_STUDIO_BENCHMARK blocks and mark #ifndef __EMSCRIPTEN__ lines.
// RAYSYNAPSE_WEB_PROFILES is a test build, so what it adds to a browser is no part of the API there.
function preprocessHeader(raw) {
  const lines = raw.replace(/\r\n/g, '\n').split('\n');
  const out = [];
  const stack = []; // { skip: bool, winOnly: bool }
  for (const line of lines) {
    const trimmed = line.trim();
    if (/^#\s*if/.test(trimmed)) {
      const parentSkip = stack.some((s) => s.skip);
      const isBench = /RAYSYNAPSE_STUDIO_BENCHMARK/.test(trimmed);
      const isWinOnly = /^#\s*(?:ifndef\s+__EMSCRIPTEN__\b|if\s+!defined\(__EMSCRIPTEN__\)\s*\|\|\s*defined\(RAYSYNAPSE_WEB_PROFILES\))/.test(trimmed);
      stack.push({ skip: parentSkip || isBench, winOnly: isWinOnly });
      out.push({ text: '', winOnly: false });
      continue;
    }
    if (/^#\s*else\b/.test(trimmed)) {
      if (stack.length) {
        const top = stack[stack.length - 1];
        const parentSkip = stack.slice(0, -1).some((s) => s.skip);
        top.skip = parentSkip || !top.skip;
        top.winOnly = false;
      }
      out.push({ text: '', winOnly: false });
      continue;
    }
    if (/^#\s*endif\b/.test(trimmed)) {
      stack.pop();
      out.push({ text: '', winOnly: false });
      continue;
    }
    if (/^#\s*(pragma|include|define|undef)\b/.test(trimmed)) {
      out.push({ text: '', winOnly: false });
      continue;
    }
    const skip = stack.some((s) => s.skip);
    const winOnly = stack.some((s) => s.winOnly);
    out.push({ text: skip ? '' : line, winOnly });
  }
  return out;
}

function isDigitSep(str, i) {
  return str[i] === "'" && i > 0 && i + 1 < str.length && /[0-9a-fA-F]/.test(str[i - 1]) && /[0-9a-fA-F]/.test(str[i + 1]);
}

// Strip string/char literals and comments for brace counting, returning code + trailing comment.
function splitLineComment(line) {
  let inStr = false;
  let inChar = false;
  let esc = false;
  for (let i = 0; i < line.length; ++i) {
    const c = line[i];
    if (esc) { esc = false; continue; }
    if (c === '\\' && (inStr || inChar)) { esc = true; continue; }
    if (!inChar && c === '"') { inStr = !inStr; continue; }
    if (!inStr && c === "'" && !isDigitSep(line, i)) { inChar = !inChar; continue; }
    if (!inStr && !inChar && c === '/' && line[i + 1] === '/') {
      return { code: line.slice(0, i), comment: line.slice(i + 2).trim() };
    }
  }
  return { code: line, comment: '' };
}

function deltaBraces(code) {
  let delta = 0;
  let inStr = false;
  let inChar = false;
  let esc = false;
  for (let i = 0; i < code.length; ++i) {
    const c = code[i];
    if (esc) { esc = false; continue; }
    if (c === '\\' && (inStr || inChar)) { esc = true; continue; }
    if (!inChar && c === '"') { inStr = !inStr; continue; }
    if (!inStr && c === "'" && !isDigitSep(code, i)) { inChar = !inChar; continue; }
    if (!inStr && !inChar) {
      if (c === '{') ++delta;
      else if (c === '}') --delta;
    }
  }
  return delta;
}

function findCharOutside(str, target, start = 0) {
  let paren = 0, angle = 0, brace = 0, bracket = 0;
  let inStr = false, inChar = false, esc = false;
  for (let i = start; i < str.length; ++i) {
    const c = str[i];
    if (esc) { esc = false; continue; }
    if (c === '\\' && (inStr || inChar)) { esc = true; continue; }
    if (!inChar && c === '"') { inStr = !inStr; continue; }
    if (!inStr && c === "'" && !isDigitSep(str, i)) { inChar = !inChar; continue; }
    if (inStr || inChar) continue;
    if (c === target && paren === 0 && brace === 0 && bracket === 0 && (target !== ',' || angle === 0)) return i;
    if (c === '(') ++paren;
    else if (c === ')') --paren;
    else if (c === '{') ++brace;
    else if (c === '}') --brace;
    else if (c === '[') ++bracket;
    else if (c === ']') --bracket;
    else if (c === '<') ++angle;
    else if (c === '>' && angle > 0) --angle;
  }
  return -1;
}

function splitTopLevel(str, sep = ',') {
  const parts = [];
  let start = 0;
  while (start <= str.length) {
    const idx = findCharOutside(str, sep, start);
    if (idx < 0) {
      parts.push(str.slice(start));
      break;
    }
    parts.push(str.slice(start, idx));
    start = idx + 1;
  }
  return parts;
}

function stripAttributes(text) {
  return text.replace(/\[\[[^\]]*\]\]\s*/g, '').trim();
}

function parseFieldList(decl) {
  // Given e.g. "float minimum = -6, maximum = 18;" or "glm::vec3 sky{.3f, .45f, .7f}, sunToward{.5f, 1, .45f};"
  const clean = stripAttributes(decl.replace(/;\s*$/, '').trim());
  const parts = splitTopLevel(clean, ',').map((p) => p.trim()).filter(Boolean);
  if (parts.length <= 1) return [clean];
  // Extract base type from the first declarator (everything before identifier).
  const first = parts[0];
  const m = first.match(/^(.+?)([*&]*\s*[A-Za-z_]\w*(?:\s*\[[^\]]*\])?(?:\s*(?:=|\{)[\s\S]*)?)$/);
  if (!m) return [clean];
  const baseType = m[1].trim();
  const out = [first];
  for (let i = 1; i < parts.length; ++i) {
    out.push(`${baseType} ${parts[i]}`);
  }
  return out;
}

function stripTemplateAndRequires(s) {
  let rest = stripAttributes(s);
  if (rest.startsWith('template')) {
    const lt = rest.indexOf('<');
    if (lt >= 0) {
      let depth = 0;
      for (let i = lt; i < rest.length; ++i) {
        if (rest[i] === '<') ++depth;
        else if (rest[i] === '>') { --depth; if (depth === 0) { rest = rest.slice(i + 1).trim(); break; } }
      }
    }
  }
  if (/^requires\b/.test(rest)) {
    rest = rest.slice('requires'.length).trim();
    if (rest.startsWith('(')) {
      let depth = 0;
      for (let i = 0; i < rest.length; ++i) {
        if (rest[i] === '(') ++depth;
        else if (rest[i] === ')') { --depth; if (depth === 0) { rest = rest.slice(i + 1).trim(); break; } }
      }
    } else {
      // Single concept constraint like `requires std::predicate<Ignore&, std::size_t>`
      // Advance past identifier/template args until next declaration keyword/attribute/return type
      const m = rest.match(/^[A-Za-z_][\w:]*(?:<[^>]*>)?\s+([\s\S]*)$/);
      if (m) rest = m[1].trim();
    }
  }
  return stripAttributes(rest);
}

function isOutOfLineMemberDef(sig) {
  const s = stripTemplateAndRequires(sig);
  const paren = findCharOutside(s, '(');
  if (paren <= 0) return false;
  const head = s.slice(0, paren).trim();
  // Match qualified declarator `ClassName::method` at the end of head (not return type `glm::vec3 foo`)
  return /[A-Za-z_]\w*::[~A-Za-z_]\w*$/.test(head);
}

function extractSignatureName(sig) {
  const s = stripTemplateAndRequires(sig);
  // Enum
  let m = s.match(/^enum(?:\s+class|\s+struct)?\s+([A-Za-z_]\w*)/);
  if (m) return m[1];
  // Using alias
  m = s.match(/^using\s+([A-Za-z_]\w*)\s*=/);
  if (m) return m[1];
  // Function / method: identifier right before '(' (skip operator overloads)
  const paren = findCharOutside(s, '(');
  if (paren > 0) {
    const head = s.slice(0, paren).trim();
    const op = head.match(/\b(operator\s*[^\s(]+)$/);
    if (op) return op[1].replace(/\s+/g, ' ');
    const fn = head.match(/([~A-Za-z_]\w*)$/);
    if (fn) return fn[1];
  }
  // Field / variable: identifier before '=', '{', '[', ';'
  const beforeInit = s.split(/[={[]/)[0].trim();
  const id = beforeInit.match(/([A-Za-z_]\w*)$/);
  return id ? id[1] : '';
}

function normalizeFuncSignature(rawDecl) {
  let s = stripAttributes(rawDecl).replace(/\s*;\s*$/, '').trim();
  // Remove member initializer list `: foo(bar), ...` on constructors if present
  const headOffset = (() => {
    const stripped = stripTemplateAndRequires(s);
    const idx = s.indexOf(stripped);
    return idx >= 0 ? idx : 0;
  })();
  const closeParen = (() => {
    const open = findCharOutside(s, '(', headOffset);
    if (open < 0) return -1;
    let depth = 0;
    for (let i = open; i < s.length; ++i) {
      if (s[i] === '(') ++depth;
      else if (s[i] === ')') { --depth; if (depth === 0) return i; }
    }
    return -1;
  })();
  if (closeParen > 0) {
    const tail = s.slice(closeParen + 1);
    const colon = findCharOutside(tail, ':');
    // Only strip single ':' (not '::') when preceded by whitespace or ')'
    if (colon >= 0 && tail[colon + 1] !== ':' && tail[colon - 1] !== ':') {
      s = s.slice(0, closeParen + 1) + tail.slice(0, colon);
    }
  }
  return s
    .replace(/\r?\n/g, ' ')
    .replace(/\s+/g, ' ')
    .replace(/\s*,\s*/g, ', ')
    .replace(/\(\s+/g, '(')
    .replace(/\s+\)/g, ')')
    .replace(/\s+;/g, ';')
    .trim();
}

/**
 * Parse a single C++23 header file and return structured public declarations.
 */
export function parseHeader(rawSource, relPath) {
  const lines = preprocessHeader(rawSource);
  const items = []; // top-level public items: { kind: 'type'|'enum'|'func'|'var'|'alias', namespace, name, signature, comment, members, winOnly, file }

  const scopes = []; // { kind: 'namespace'|'type'|'body', name, access, typeItem, skip }
  let pendingComments = [];
  let stmt = '';
  let stmtWinOnly = false;
  let stmtComment = '';
  let inTemplatePrefix = false;

  const currentNamespace = () =>
    scopes
      .filter((s) => s.kind === 'namespace' && s.name)
      .map((s) => s.name)
      .join('::');

  const isSkipped = () => scopes.some((s) => s.skip);
  const currentTypeScope = () => {
    for (let i = scopes.length - 1; i >= 0; --i) {
      if (scopes[i].kind === 'body') return null;
      if (scopes[i].kind === 'type') return scopes[i];
    }
    return null;
  };
  const insideBody = () => scopes.some((s) => s.kind === 'body');

  const flushPending = () => {
    const c = summarizeComment(pendingComments);
    pendingComments = [];
    return c;
  };

  for (let idx = 0; idx < lines.length; ++idx) {
    const { text: rawLine, winOnly } = lines[idx];
    const { code: rawCode, comment: lineComment } = splitLineComment(rawLine);
    const trimmed = rawCode.trim();

    if (insideBody()) {
      const d = deltaBraces(rawCode);
      if (d !== 0) {
        if (d > 0) {
          for (let k = 0; k < d; ++k) scopes.push({ kind: 'body', skip: true });
        } else {
          for (let k = 0; k < -d && scopes.length; ++k) scopes.pop();
        }
      }
      if (!insideBody()) pendingComments = [];
      continue;
    }

    if (!trimmed) {
      if (lineComment) {
        if (!stmt) pendingComments.push(lineComment);
        else if (!stmtComment) stmtComment = lineComment;
      } else if (!stmt) {
        // Blank line resets detached comments (file headers, section breaks)
        pendingComments = [];
      }
      continue;
    }

    // Access specifiers inside a class/struct
    const typeScope = currentTypeScope();
    if (!stmt && typeScope && /^(public|private|protected)\s*:/.test(trimmed)) {
      const m = trimmed.match(/^(public|private|protected)\s*:(.*)$/);
      typeScope.access = m[1];
      pendingComments = [];
      const rest = m[2].trim();
      if (!rest) continue;
      // Rare inline member after public: — fall through with rest
    }

    // Ignore stray closing brace(s) ending a namespace or type
    if (!stmt && trimmed.startsWith('}')) {
      const closes = (trimmed.match(/\}/g) || []).length;
      for (let k = 0; k < closes && scopes.length; ++k) scopes.pop();
      pendingComments = [];
      continue;
    }

    // Accumulate statement across lines
    if (!stmt) {
      stmt = trimmed;
      stmtWinOnly = winOnly;
      stmtComment = lineComment;
      inTemplatePrefix = /^template\s*</.test(trimmed);
    } else {
      stmt += ' ' + trimmed;
      if (lineComment && !stmtComment) stmtComment = lineComment;
    }

    // Skip static_assert, friend, using namespace
    if (/^(static_assert|friend|using\s+namespace)\b/.test(stmt)) {
      if (stmt.endsWith(';') && deltaBraces(stmt) === 0) {
        stmt = ''; stmtComment = ''; pendingComments = [];
      }
      continue;
    }

    // Namespace opening
    const nsMatch = stmt.match(/^namespace\s+([A-Za-z_][\w:]*)\s*\{$/);
    if (nsMatch) {
      const nsName = nsMatch[1];
      const skip = isSkipped() || nsName.split('::').some((seg) => SKIP_NAMESPACES.has(seg));
      scopes.push({ kind: 'namespace', name: nsName, skip });
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }
    if (/^namespace\s*\{$/.test(stmt)) {
      scopes.push({ kind: 'namespace', name: '', skip: true });
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }

    // Check if template prefix needs more lines (e.g., template <class T>\n struct Foo {)
    if (inTemplatePrefix && !stmt.includes('{') && !stmt.includes(';')) {
      continue;
    }
    inTemplatePrefix = false;

    const cleanStmt = stripAttributes(stmt);

    // Enum declaration (single-line or multi-line)
    const enumMatch = cleanStmt.match(/^enum(?:\s+(class|struct))?\s+([A-Za-z_]\w*)(?:\s*:\s*([^{;]+?))?\s*\{([\s\S]*)$/);
    if (enumMatch) {
      // Collect until closing '};'
      let fullEnum = cleanStmt;
      const enumComment = flushPending() || stmtComment;
      let j = idx;
      let depth = deltaBraces(rawCode);
      if (depth > 0) {
        // Need remaining lines until matching '}'
        const enumLines = [rawCode];
        while (j + 1 < lines.length && depth > 0) {
          ++j;
          const next = splitLineComment(lines[j].text);
          enumLines.push(next.code);
          depth += deltaBraces(next.code);
        }
        fullEnum = stripAttributes(enumLines.join(' '));
        idx = j;
      }
      const em = fullEnum.match(/^enum(?:\s+(class|struct))?\s+([A-Za-z_]\w*)(?:\s*:\s*([^{]+?))?\s*\{([\s\S]*)\}\s*;?/);
      if (em && !isSkipped() && (!typeScope || typeScope.access === 'public')) {
        const enumKind = em[1] ? `enum ${em[1]}` : 'enum';
        const enumName = em[2];
        const underlying = em[3] ? ` : ${em[3].trim()}` : '';
        const values = em[4]
          .split(',')
          .map((v) => v.trim())
          .filter(Boolean)
          .map((v) => v.replace(/\s+/g, ' '));
        const item = {
          kind: 'enum',
          namespace: currentNamespace(),
          name: enumName,
          signature: `${enumKind} ${enumName}${underlying} { ${values.join(', ')} }`,
          values: values.map((v) => v.split(/\s*=/)[0].trim()),
          comment: enumComment,
          winOnly: stmtWinOnly,
          file: relPath,
        };
        if (typeScope) typeScope.typeItem.members.push(item);
        else items.push(item);
      }
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }

    // Class / Struct opening
    const typeMatch = cleanStmt.match(/^(?:(template\s*<[^>]*>)\s+)?(struct|class)\s+(?:alignas\([^)]*\)\s+)?([A-Za-z_]\w*)(?:\s+final)?(?:\s*:\s*([^{;]+?))?\s*\{(.*)$/);
    if (typeMatch) {
      const tpl = typeMatch[1] ? typeMatch[1].replace(/\s+/g, ' ') + ' ' : '';
      const kw = typeMatch[2];
      const name = typeMatch[3];
      const bases = typeMatch[4] ? ` : ${typeMatch[4].trim().replace(/\s+/g, ' ')}` : '';
      const afterBrace = typeMatch[5].trim();
      const comment = flushPending() || stmtComment;
      const visible = !isSkipped() && (!typeScope || typeScope.access === 'public');
      const typeItem = {
        kind: 'type',
        namespace: currentNamespace(),
        parentType: typeScope ? typeScope.typeItem.name : '',
        name,
        signature: `${tpl}${kw} ${name}${bases}`,
        comment,
        members: [],
        winOnly: stmtWinOnly,
        file: relPath,
      };
      if (visible) {
        if (typeScope) typeScope.typeItem.members.push(typeItem);
        else items.push(typeItem);
      }
      const d = deltaBraces('{' + afterBrace);
      if (d > 0) {
        scopes.push({
          kind: 'type',
          name,
          access: kw === 'struct' ? 'public' : 'private',
          typeItem,
          skip: !visible,
        });
        // Handle rare single-line struct with member + '}' on same line
      }
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }

    // Forward declaration of class/struct: skip
    if (/^(?:template\s*<[^>]*>\s+)?(?:struct|class)\s+[A-Za-z_]\w*\s*;$/.test(cleanStmt)) {
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }

    // Complete statement ending with ';' OR opening a function body '{'
    const braceIdx = findCharOutside(stmt, '{');
    const semiIdx = findCharOutside(stmt, ';');
    const declAfterTpl = stripTemplateAndRequires(stmt);
    const declOffset = Math.max(0, stmt.indexOf(declAfterTpl));
    const parenIdx = findCharOutside(stmt, '(', declOffset);
    const eqIdx = findCharOutside(stmt, '=', declOffset);

    // Function with inline body `{ ... }` (brace comes after `)` and NOT after `=` as an initializer)
    const isFuncWithBody = parenIdx >= 0 && braceIdx > parenIdx && (eqIdx < 0 || eqIdx > braceIdx || eqIdx < parenIdx);
    if (isFuncWithBody) {
      const sigPart = stmt.slice(0, braceIdx).trim();
      const bodyPart = stmt.slice(braceIdx);
      const comment = flushPending() || stmtComment;
      const visible = !isSkipped() && (!typeScope || typeScope.access === 'public');
      if (visible) {
        const sig = normalizeFuncSignature(sigPart);
        const name = extractSignatureName(sig);
        const skipCtorDtorNoise =
          name.startsWith('~') ||
          /^operator\s*==/.test(name) ||
          /=\s*delete\b/.test(sig) ||
          (!typeScope && isOutOfLineMemberDef(sig));
        if (name && !skipCtorDtorNoise) {
          const isSectionNote = Boolean(typeScope && comment && /^(?:Every|All)\s+\w+\s+below\b/i.test(comment));
          if (isSectionNote) {
            typeScope.typeItem.members.push({ kind: 'note', comment, file: relPath });
          }
          const item = {
            kind: 'func',
            namespace: currentNamespace(),
            name,
            signature: sig,
            comment: isSectionNote ? '' : comment,
            winOnly: stmtWinOnly,
            file: relPath,
          };
          if (typeScope) typeScope.typeItem.members.push(item);
          else items.push(item);
        }
      }
      const d = deltaBraces(bodyPart);
      if (d > 0) {
        for (let k = 0; k < d; ++k) scopes.push({ kind: 'body', skip: true });
      }
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }

    // Declaration ending with ';' (prototype, field, constant, using alias)
    if (semiIdx >= 0 && deltaBraces(stmt) === 0) {
      const comment = flushPending() || stmtComment;
      const visible = !isSkipped() && (!typeScope || typeScope.access === 'public');
      if (visible) {
        const stripped = stripAttributes(stmt);
        const isDeleted = /=\s*delete\s*;$/.test(stripped);
        const isDefaultOp = /operator\s*==.*=\s*default\s*;$/.test(stripped);
        const isUsing = /^using\s+/.test(stripped);
        const isDtor = /^~[A-Za-z_]\w*\s*\(/.test(stripped) || /^virtual\s+~[A-Za-z_]\w*\s*\(/.test(stripped);
        if (!isDeleted && !isDefaultOp && !isDtor) {
          if (isUsing) {
            if (/^using\s+[A-Za-z_]\w*\s*=/.test(stripped)) {
              const sig = normalizeFuncSignature(stripped);
              const name = extractSignatureName(sig);
              const item = { kind: 'alias', namespace: currentNamespace(), name, signature: sig, comment, winOnly: stmtWinOnly, file: relPath };
              if (typeScope) typeScope.typeItem.members.push(item);
              else items.push(item);
            }
          } else {
            // Distinguish function declaration from field/variable declaration:
            const p = findCharOutside(stripped, '(', Math.max(0, stripped.indexOf(stripTemplateAndRequires(stripped))));
            const eq = findCharOutside(stripped, '=');
            const b = findCharOutside(stripped, '{');
            const isFunc = p >= 0 && (eq < 0 || eq > p) && (b < 0 || b > p);
            if (isFunc) {
              const sig = normalizeFuncSignature(stripped);
              const name = extractSignatureName(sig);
              if (name && (typeScope || !isOutOfLineMemberDef(sig))) {
                const isSectionNote = Boolean(typeScope && comment && /^(?:Every|All)\s+\w+\s+below\b/i.test(comment));
                if (isSectionNote) {
                  typeScope.typeItem.members.push({ kind: 'note', comment, file: relPath });
                }
                const item = { kind: 'func', namespace: currentNamespace(), name, signature: sig, comment: isSectionNote ? '' : comment, winOnly: stmtWinOnly, file: relPath };
                if (typeScope) typeScope.typeItem.members.push(item);
                else items.push(item);
              }
            } else {
              // Field or variable(s): attribute a multi-declarator comment to the specific field
              // it names (e.g. "note: ..." or "references and maxOverlap ..."), never a sibling (M2).
              const decls = parseFieldList(stripped);
              const parsedDecls = decls.map((d) => {
                const sig = d.replace(/\s+/g, ' ').trim();
                return { sig, name: extractSignatureName(sig) };
              }).filter((d) => d.name);
              let commentOwner = 0;
              if (parsedDecls.length > 1 && comment) {
                const prefixM = /^([A-Za-z_]\w*)\s*:/.exec(comment);
                const prefixIdx = prefixM ? parsedDecls.findIndex((d) => d.name === prefixM[1]) : -1;
                if (prefixIdx >= 0) {
                  commentOwner = prefixIdx;
                } else {
                  const mentioned = parsedDecls
                    .map((d, idx) => ({ idx, pos: comment.search(new RegExp(`\\b${d.name}\\b`)) }))
                    .filter((m) => m.pos >= 0)
                    .sort((a, b) => a.pos - b.pos);
                  if (mentioned.length > 0 && mentioned.length < parsedDecls.length) {
                    commentOwner = mentioned[0].idx;
                  }
                }
              }
              for (let fi = 0; fi < parsedDecls.length; ++fi) {
                const { sig, name } = parsedDecls[fi];
                const fieldComment = fi === commentOwner ? comment : '';
                const item = { kind: 'var', namespace: currentNamespace(), name, signature: sig, comment: fieldComment, winOnly: stmtWinOnly, file: relPath };
                if (typeScope) typeScope.typeItem.members.push(item);
                else items.push(item);
              }
            }
          }
        }
      }
      stmt = ''; stmtComment = ''; pendingComments = [];
      continue;
    }
  }

  return items;
}

function formatLine(sig, comment, winOnly) {
  const tag = winOnly ? ' *(Windows only)*' : '';
  return `- \`${sig}\`${tag}${comment ? ` — ${comment}` : ''}`;
}

function renderType(typeItem, indent = '') {
  const lines = [];
  const nsPrefix = typeItem.namespace && !indent ? `${typeItem.namespace}::` : '';
  const heading = indent ? `${indent}- **\`${typeItem.signature}\`**` : `### \`${nsPrefix}${typeItem.name}\``;
  // If a large struct's pre-struct comment actually describes one of its opening fields
  // (for example "// World-space bounds... 2*extent/resolution" above Effects) rather than the
  // struct as a whole, attach it to that field instead of the struct heading.
  let typeComment = typeItem.comment;
  const memberExtraComment = new Map();
  if (typeComment && typeItem.members.length >= 8 && !new RegExp(`\\b${typeItem.name}\\b`).test(typeComment)) {
    const firstVars = typeItem.members.filter((m) => m.kind === 'var').slice(0, 3);
    const mentioned = firstVars.filter((m) => new RegExp(`\\b${m.name}\\b`).test(typeComment));
    if (mentioned.length === 1) {
      memberExtraComment.set(mentioned[0], typeComment);
      typeComment = '';
    }
  }
  lines.push(`${heading}${typeComment ? ` — ${typeComment}` : ''}`);
  for (let i = 0; i < typeItem.members.length; ++i) {
    const m = typeItem.members[i];
    if (m.kind === 'type') {
      lines.push(...renderType(m, indent + '  '));
    } else if (m.kind === 'note') {
      lines.push(`${indent}*Note: ${m.comment}*`);
    } else {
      const entries = [];
      let member = m;
      // The adjacent Finish constants select diagnostic pictures. List
      // them together, keeping each declaration and description intact.
      const picture = (item) => typeItem.name === 'Finish' && item?.signature?.startsWith('static constexpr int ');
      // Keep short adjacent fields of the same type together. Retain each
      // declaration and leave documented and platform-specific fields alone.
      const fieldType = (item) => item?.kind === 'var' && !item.comment && !item.winOnly &&
        !memberExtraComment.has(item) && item.signature.length <= 36 &&
        /^(\w+(?:::\w+)*)\s+\w+\b/.exec(item.signature)?.[1];
      do {
        const extra = memberExtraComment.get(member);
        const combined = extra ? (member.comment ? `${member.comment} ${extra}` : extra) : member.comment;
        entries.push(formatLine(member.signature, combined, member.winOnly).slice(2));
        // Adjacent overloads are one operation. Keep every exact signature,
        // comment and platform tag; notes and unrelated members stay separate.
        const next = typeItem.members[i + 1];
        // Fitted sun shadows have two pairs of fields that are set together.
        const sunPair = { sunDistance: 'sunReach', sunCache: 'sunPoolMiB' };
        const sunFields = typeItem.name === 'Quality' && Boolean(next) && Object.hasOwn(sunPair, member.name) && sunPair[member.name] === next.name;
        const pair = entries.length === 1 && fieldType(member) && fieldType(member) === fieldType(next);
        if (!pair && !sunFields && !(picture(member) && picture(next)) &&
            (m.kind !== 'func' || next?.kind !== 'func' || next.name !== m.name)) break;
        member = typeItem.members[++i];
      } while (true);
      lines.push(`${indent}- ${entries.join(picture(m) ? ' · ' : '; ')}`);
    }
  }
  return lines;
}

function qualifyFreeSignature(item) {
  const nsPrefix = item.namespace ? `${item.namespace}::` : '';
  if (!nsPrefix || !item.name) return item.signature;
  if (item.kind === 'enum') {
    return item.signature.replace(/^(enum(?:\s+\w+)?\s+)/, `$1${nsPrefix}`);
  }
  if (item.kind === 'alias') {
    return item.signature.replace(/^(using\s+)/, `$1${nsPrefix}`);
  }
  // Qualify the declared identifier name (before '(' for functions, before '=', '{', '[' or end for vars).
  if (item.kind === 'func') {
    const p = findCharOutside(item.signature, '(');
    if (p > 0) {
      const head = item.signature.slice(0, p);
      const rx = new RegExp(`\\b(${item.name})\\s*$`);
      if (rx.test(head) && !head.trimEnd().endsWith(`::${item.name}`)) {
        return head.replace(rx, `${nsPrefix}$1`) + item.signature.slice(p);
      }
    }
    return item.signature;
  }
  if (item.kind === 'var') {
    const rx = new RegExp(`\\b(${item.name})(?=\\s*(?:[={\\[]|$))`);
    if (rx.test(item.signature) && !item.signature.includes(`::${item.name}`)) {
      return item.signature.replace(rx, `${nsPrefix}$1`);
    }
  }
  return item.signature;
}

export function extractDigest(rootDir) {
  const modules = [];
  for (const mod of MODULES) {
    const items = [];
    for (const rel of mod.headers) {
      const full = join(rootDir, rel);
      const raw = readFileSync(full, 'utf8');
      const parsed = parseHeader(raw, rel).filter((item) => !mod.skipSymbols.has(item.name));
      items.push(...parsed);
    }
    modules.push({ ...mod, items });
  }
  return modules;
}

export function renderDigest(rootDir) {
  const modules = extractDigest(rootDir);
  const files = new Map();

  for (const mod of modules) {
    const lines = [
      `<!-- Generated by tools/digest.mjs from public headers. Do not edit by hand. -->`,
      `# ${mod.title}`,
      ``,
      `Target: \`${mod.target}\` · \`${mod.include}\``,
      `Headers: ${mod.headers.map((h) => `\`${h}\``).join(', ')}`,
    ];
    if (mod.note) lines.push(`Note: ${mod.note}`);
    lines.push('');

    const freeItems = mod.items.filter((i) => i.kind !== 'type');
    const types = mod.items.filter((i) => i.kind === 'type');

    if (freeItems.length) {
      lines.push('## Free Functions, Enums and Constants');
      // Handles that differ only in their tag share a line, where the first of them stands.
      const handle = /^using (\S+) = Handle<struct \w+Tag>$/;
      const handles = freeItems.map((item) => (item.comment || item.winOnly ? null : handle.exec(qualifyFreeSignature(item))?.[1])).filter(Boolean);
      for (const item of freeItems) {
        const signature = qualifyFreeSignature(item), name = item.comment || item.winOnly ? null : handle.exec(signature)?.[1];
        if (!name || handles.length < 2) lines.push(formatLine(signature, item.comment, item.winOnly));
        else if (name === handles[0]) lines.push(formatLine(`using ${handles.join(', ')} = Handle<…>`, 'Each is a type of its own.', false));
      }
      lines.push('');
    }

    for (const t of types) {
      lines.push(...renderType(t));
      lines.push('');
    }

    // Trim trailing blank lines to one final newline
    while (lines.length > 1 && lines[lines.length - 1] === '') lines.pop();
    files.set(`${mod.id}.md`, lines.join('\n') + '\n');
  }

  // Render index.md
  const indexLines = [
    `<!-- Generated by tools/digest.mjs from public headers. Do not edit by hand. -->`,
    `# RaySynapse API Digest`,
    ``,
    `Check this digest before calling a function; if it is not here, it does not exist.`,
    `Conventions: right-handed +Y up, metres, radians, linear RGB radiance, W moves toward -Z, yaw 0 faces +Z.`,
    ``,
    `| Module | Target | Lines | Summary |`,
    `|---|---|---:|---|`,
  ];
  for (const mod of modules) {
    const content = files.get(`${mod.id}.md`);
    const lineCount = content.trimEnd().split('\n').length;
    indexLines.push(`| [${mod.id}](${mod.id}.md) | \`${mod.target}\` | ${lineCount} | ${mod.summary} |`);
  }
  indexLines.push('');
  indexLines.push(`## Quick Lookup`);
  indexLines.push(`- In a generated game: run \`./dev docs\`, \`./dev docs <module>\`, or \`./dev docs <symbol>\` (add \`--json\` for structured output).`);
  indexLines.push(`- Working copy-paste patterns: [recipes](../recipes/index.md).`);
  indexLines.push(`- Lower-level pass encoding, LOD, weather and particle systems: see \`raysynapse/README.md\`.`);
  files.set('index.md', indexLines.join('\n') + '\n');

  return { files, modules };
}

export function measureBudgets(files) {
  const indexLines = files.get('index.md').trimEnd().split('\n').length;
  const moduleLines = {};
  let totalLines = indexLines;
  for (const [name, content] of files) {
    if (name === 'index.md') continue;
    const n = content.trimEnd().split('\n').length;
    moduleLines[name] = n;
    totalLines += n;
  }
  const violations = [];
  if (indexLines > BUDGETS.indexMaxLines) {
    violations.push(`index.md has ${indexLines} lines (budget <= ${BUDGETS.indexMaxLines})`);
  }
  for (const [name, n] of Object.entries(moduleLines)) {
    if (n > BUDGETS.moduleMaxLines) {
      violations.push(`${name} has ${n} lines (budget <= ${BUDGETS.moduleMaxLines})`);
    }
  }
  if (totalLines > BUDGETS.totalMaxLines) {
    violations.push(`total digest has ${totalLines} lines (budget <= ${BUDGETS.totalMaxLines})`);
  }
  return { indexLines, moduleLines, totalLines, violations };
}

export function collectSymbols(modules) {
  const names = new Set();
  const qualified = new Set();
  const signatures = []; // { module, qualifiedName, name, signature, file }

  const walk = (modId, item, typePath = []) => {
    if (item.kind === 'note' || !item.name) return;
    const ns = item.namespace ? item.namespace.split('::') : [];
    const parts = [...ns, ...typePath, item.name];
    const q = parts.join('::');
    names.add(item.name);
    qualified.add(q);
    // Also add short suffixes like Stage::spawn, gpu::Pipeline::setSunCascades, animation::Graph::parameter
    for (let i = 1; i < parts.length; ++i) {
      qualified.add(parts.slice(i).join('::'));
    }
    signatures.push({ module: modId, qualifiedName: q, name: item.name, signature: item.signature, file: item.file, kind: item.kind });
    if (item.kind === 'enum' && Array.isArray(item.values)) {
      for (const v of item.values) {
        names.add(v);
        qualified.add(`${q}::${v}`);
        qualified.add(`${item.name}::${v}`);
      }
    }
    if (item.members) {
      for (const m of item.members) walk(modId, m, [...typePath, item.name]);
    }
  };

  for (const mod of modules) {
    for (const item of mod.items) walk(mod.id, item);
  }
  return { names, qualified, signatures };
}

export function verifyDocSymbols(markdownText, symbols) {
  // Check every qualified raysynapse::... or host::... symbol reference in prose or C++ code blocks
  // against the extracted digest symbols. Covers namespaces represented in the digest.
  const COVERED_NS = new Set(['stage', 'gpu', 'animation', 'text', 'assets']);
  const SKIP_TAIL = new Set(['detail', 'std', 'glm']);
  const missing = [];
  const seen = new Set();

  // Match raysynapse::ns::Sym or raysynapse::ns::Type::member or host::Sym / host::Type::member
  const rx = /\b(?:raysynapse::(stage|gpu|animation|text|assets)::([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)|host::([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*))/g;
  for (const m of markdownText.matchAll(rx)) {
    const isHost = !m[1];
    const ns = isHost ? 'host' : `raysynapse::${m[1]}`;
    const rest = isHost ? m[3] : m[2];
    if (!isHost && !COVERED_NS.has(m[1])) continue;
    const parts = rest.split('::');
    if (SKIP_TAIL.has(parts[0])) continue;
    // Ignore nested namespaces like raysynapse::animation::graph alone (check the symbol inside it)
    if (rest === 'graph' || rest === 'lights' || rest === 'shadows' || rest === 'game') continue;
    const full = `${ns}::${rest}`;
    if (seen.has(full)) continue;
    seen.add(full);
    // Accept exact qualified match OR parent type + member match
    if (symbols.qualified.has(full) || symbols.qualified.has(rest)) continue;
    // Also check if rest is `graph::Type::member`
    if (parts.length >= 2 && symbols.qualified.has(parts.slice(-2).join('::'))) continue;
    missing.push(full);
  }
  return missing;
}

export function writeDigest(rootDir, outDir = join(rootDir, 'docs/api')) {
  const { files, modules } = renderDigest(rootDir);
  const stats = measureBudgets(files);
  mkdirSync(outDir, { recursive: true });
  // Remove stale .md files not in current module set
  for (const existing of readdirSync(outDir)) {
    if (existing.endsWith('.md') && !files.has(existing)) {
      rmSync(join(outDir, existing), { force: true });
    }
  }
  for (const [name, content] of files) {
    writeFileSync(join(outDir, name), content, 'utf8');
  }
  return { files, modules, stats };
}

export function checkDigest(rootDir, outDir = join(rootDir, 'docs/api')) {
  const { files, modules } = renderDigest(rootDir);
  const stats = measureBudgets(files);
  const diffs = [];
  let existing = [];
  try {
    existing = readdirSync(outDir).filter((f) => f.endsWith('.md')).sort();
  } catch {
    diffs.push(`Missing digest directory: ${outDir}`);
  }
  const expected = [...files.keys()].sort();
  for (const name of expected) {
    const path = join(outDir, name);
    let actual = null;
    try { actual = readFileSync(path, 'utf8').replace(/\r\n/g, '\n'); } catch { /* missing */ }
    if (actual === null) diffs.push(`Missing file: ${name}`);
    else if (actual !== files.get(name)) diffs.push(`Stale file: ${name}`);
  }
  for (const name of existing) {
    if (!files.has(name)) diffs.push(`Unexpected extra file: ${name}`);
  }
  return { ok: diffs.length === 0 && stats.violations.length === 0, diffs, stats, files, modules };
}

const USAGE = `Usage: node tools/digest.mjs [--check] [--help]

  (no flags)  Regenerate docs/api/*.md from public C++23 headers
  --check     Verify docs/api/*.md matches fresh header extraction and line budgets
  --help, -h  Print this help message without modifying any files`;

const isMain = process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  const args = process.argv.slice(2);
  if (args.includes('--help') || args.includes('-h')) {
    console.log(USAGE);
    process.exit(0);
  }
  const unknown = args.filter((a) => a !== '--check');
  if (unknown.length) {
    console.error(`Unknown option: ${unknown[0]}\n\n${USAGE}`);
    process.exit(1);
  }
  const rootDir = resolve(dirname(fileURLToPath(import.meta.url)), '..');
  const check = args.includes('--check');
  if (check) {
    const res = checkDigest(rootDir);
    if (!res.ok) {
      for (const d of res.diffs) console.error(d);
      for (const v of res.stats.violations) console.error('Budget violation:', v);
      console.error('Run: node tools/digest.mjs');
      process.exit(1);
    }
    console.log(`API digest is up to date (${res.stats.totalLines} lines across ${res.files.size} files; index ${res.stats.indexLines} lines).`);
  } else {
    const res = writeDigest(rootDir);
    if (res.stats.violations.length) {
      for (const v of res.stats.violations) console.error('Budget violation:', v);
      process.exit(1);
    }
    console.log(`Wrote docs/api/ (${res.stats.totalLines} lines across ${res.files.size} files; index ${res.stats.indexLines} lines).`);
    for (const [name, n] of Object.entries(res.stats.moduleLines)) {
      console.log(`  ${name.padEnd(16)} ${String(n).padStart(4)} lines`);
    }
  }
}
