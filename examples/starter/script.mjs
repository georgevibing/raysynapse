// SPDX-License-Identifier: MIT
// Parse, validate and compile deterministic JSON input scripts for ./dev shot.
// Key names match host::Key in examples/starter/template/host/game.hpp in exact bit order.
import { mkdirSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { resolve } from 'node:path';
import { ProblemError } from './errors.mjs';

export const KEY_NAMES = Object.freeze([
  'w', 'a', 's', 'd',
  'up', 'left', 'down', 'right',
  'q', 'e', 'space', 'enter', 'shift', 'backtick',
  'digit1', 'digit2', 'digit3', 'digit4', 'digit5', 'digit6', 'c',
]);

const KEY_BITS = new Map(KEY_NAMES.map((name, index) => [name, 1 << index]));
export const DEFAULT_FPS = 60;
const QUALITIES = ['low', 'medium', 'high'];
const SHOT_NAME = /^[A-Za-z0-9._-]{1,64}$/;
// The schedule is held in memory, about 200 bytes a frame, so this many take 200 MB. They are 4.6 hours at 60 frames a
// second. --timeout limits how long a run takes.
export const MAX_FRAMES = 1_000_000;

const invalid = (message, fix) => new ProblemError('RS-SHOT-SCRIPT-INVALID', message, { stage: 'shot', fix });

function keyMask(value, where) {
  const list = Array.isArray(value) ? value : [value];
  if (!list.length) throw invalid(`${where} must name at least one key.`, `Valid keys: ${KEY_NAMES.join(', ')}.`);
  let mask = 0;
  for (const name of list) {
    if (typeof name !== 'string' || !KEY_BITS.has(name))
      throw invalid(`${where} has unknown key ${JSON.stringify(name)}.`, `Use exact key names from host/game.hpp: ${KEY_NAMES.join(', ')}.`);
    mask |= KEY_BITS.get(name);
  }
  return mask;
}

function framesIn(seconds, name, fps, where) {
  if (typeof seconds !== 'number' || !Number.isFinite(seconds) || seconds <= 0)
    throw invalid(`${where} "${name}" must be a finite number of seconds greater than 0.`);
  const count = Math.max(1, Math.round(seconds * fps));
  if (count > MAX_FRAMES) throw invalid(`${where} "${name}" takes ${count} frames. A script has at most ${MAX_FRAMES}.`);
  return count;
}

function frameCount(step, fps, where, defaultFrames = null) {
  const hasSeconds = step.seconds !== undefined;
  const hasFrames = step.frames !== undefined;
  if (hasSeconds && hasFrames) throw invalid(`${where} cannot set both "seconds" and "frames".`, 'Specify either "seconds" or "frames".');
  if (hasFrames) {
    if (!Number.isInteger(step.frames) || step.frames < 1 || step.frames > MAX_FRAMES)
      throw invalid(`${where} "frames" must be a whole number from 1 to ${MAX_FRAMES}.`);
    return step.frames;
  }
  if (hasSeconds) return framesIn(step.seconds, 'seconds', fps, where);
  if (defaultFrames !== null) return defaultFrames;
  throw invalid(`${where} requires "seconds" or "frames".`);
}

function stickMask(vec, where) {
  if (!Array.isArray(vec) || vec.length !== 2 || vec.some((v) => typeof v !== 'number' || !Number.isFinite(v) || v < -1 || v > 1))
    throw invalid(`${where} "stick" must be [x, y] with numbers from -1 to 1.`);
  const [x, y] = vec;
  const dead = 0.25;
  let mask = 0;
  if (x >= dead) mask |= KEY_BITS.get('d');
  else if (x <= -dead) mask |= KEY_BITS.get('a');
  if (y >= dead) mask |= KEY_BITS.get('w');
  else if (y <= -dead) mask |= KEY_BITS.get('s');
  return mask;
}

export function loadScript(inputSpec, baseDir = process.cwd()) {
  if (typeof inputSpec !== 'string' || !inputSpec.trim())
    throw new ProblemError('RS-SHOT-SCRIPT-READ', 'Missing input script for --input.', { stage: 'shot', fix: 'Pass a JSON file path or inline JSON string to --input.' });
  const trimmed = inputSpec.trim();
  const inline = trimmed.startsWith('[') || trimmed.startsWith('{');
  let raw = trimmed, file = null;
  if (!inline) {
    file = resolve(baseDir, inputSpec);
    try {
      raw = readFileSync(file, 'utf8');
    } catch (error) {
      throw new ProblemError('RS-SHOT-SCRIPT-READ', `Cannot read input script ${file}: ${error.message}`, {
        stage: 'shot', file, fix: 'Check the --input file path or pass inline JSON.',
      });
    }
  }
  try {
    return { data: JSON.parse(raw), file };
  } catch (error) {
    throw new ProblemError('RS-SHOT-SCRIPT-READ', `Input script${file ? ` (${file})` : ''} is not valid JSON: ${error.message}`, {
      stage: 'shot', file: file ?? undefined, fix: 'Fix the JSON syntax in the input script.',
    });
  }
}

/** Make the folder of every film and take out the pictures of an earlier run, which may have been longer. */
export function prepareFilms(films, outDir) {
  for (const { name } of films) {
    const folder = resolve(outDir, name);
    mkdirSync(folder, { recursive: true });
    for (const file of readdirSync(folder)) if (/^\d{5,}\.png$/.test(file)) rmSync(resolve(folder, file));
  }
}
/** What a report says about each film. The command is for ffmpeg, which is not part of this project. */
export const filmReport = ({ films, fps }, outDir) => films.map(({ name, pictures }) => {
  const folder = resolve(outDir, name);
  return { name, folder, pictures, fps, seconds: Math.round(pictures / fps * 1000) / 1000,
    video: `ffmpeg -framerate ${fps} -i "${folder}/%05d.png" -c:v libx264 -crf 16 -pix_fmt yuv420p "${folder}.mp4"` };
});

export function compileScript(rawData, overrides = {}) {
  let fps = DEFAULT_FPS, width = 1280, height = 720, quality = 'high', steps;
  if (Array.isArray(rawData)) {
    steps = rawData;
  } else if (rawData && typeof rawData === 'object') {
    const allowed = ['fps', 'size', 'quality', 'steps'];
    const extra = Object.keys(rawData).find((k) => !allowed.includes(k));
    if (extra !== undefined) throw invalid(`Input script has unknown setting "${extra}".`, `Allowed top-level keys: ${allowed.join(', ')}.`);
    if (rawData.fps !== undefined) {
      if (typeof rawData.fps !== 'number' || !Number.isFinite(rawData.fps) || rawData.fps < 1 || rawData.fps > 240)
        throw invalid('Input script "fps" must be a number from 1 to 240.');
      fps = rawData.fps;
    }
    if (rawData.size !== undefined) {
      if (!Array.isArray(rawData.size) || rawData.size.length !== 2 ||
          rawData.size.some((n) => !Number.isInteger(n) || n < 16 || n > 8192))
        throw invalid('Input script "size" must be [width, height] with integers from 16 to 8192.');
      [width, height] = rawData.size;
    }
    if (rawData.quality !== undefined) {
      if (!QUALITIES.includes(rawData.quality))
        throw invalid(`Input script "quality" must be one of ${QUALITIES.join(', ')}.`);
      quality = rawData.quality;
    }
    if (!Array.isArray(rawData.steps)) throw invalid('Input script must contain a "steps" array.');
    steps = rawData.steps;
  } else {
    throw invalid('Input script must be a JSON array of steps or an object with a "steps" array.');
  }

  if (overrides.width && overrides.height) { width = overrides.width; height = overrides.height; }
  if (overrides.quality) {
    if (!QUALITIES.includes(overrides.quality))
      throw invalid(`Quality must be one of ${QUALITIES.join(', ')}.`);
    quality = overrides.quality;
  }
  if (!steps.length) throw invalid('Input script must contain at least one step.');

  const frames = [];
  const shotNames = [];
  const films = [];
  let film = null; // The one that takes a picture of every frame now.
  const usedShots = new Set();
  const pushFrame = (held, edges, lx = 0, ly = 0) => {
    if (frames.length >= MAX_FRAMES) throw invalid(`Input script has more than ${MAX_FRAMES} frames.`, 'Split it into several scripts.');
    const picture = film ? `${film.name}/${String(++film.pictures).padStart(5, '0')}` : null;
    frames.push({ held, edges, look: [lx, ly], shots: [], picture });
  };
  const claim = (name, where, action) => {
    if (typeof name !== 'string' || !SHOT_NAME.test(name) || name === '.' || name === '..')
      throw invalid(`${where} "${action}" name ${JSON.stringify(name)} must match ${SHOT_NAME} (letters, digits, ., _, -).`);
    if (usedShots.has(name))
      throw invalid(`${where} duplicates ${action} name "${name}".`, `Give each ${action} a distinct name.`);
    usedShots.add(name);
  };

  const play = (steps, outer = '') => { for (let i = 0; i < steps.length; ++i) {
    const step = steps[i], where = `${outer}Step ${i + 1}`;
    if (!step || typeof step !== 'object' || Array.isArray(step))
      throw invalid(`${where} must be a JSON object.`);
    const actions = ['hold', 'press', 'wait', 'stick', 'look', 'pointer', 'shot', 'record'].filter((k) => step[k] !== undefined);
    if (actions.length !== 1)
      throw invalid(`${where} must specify exactly one action of hold, press, wait, stick, look, pointer, shot or record.`);
    const action = actions[0];
    const allowedKeys = action === 'shot' ? ['shot']
      : action === 'wait' ? ['wait', 'frames']
      : action === 'record' ? ['record', 'seconds', 'frames', 'steps']
      : [action, 'seconds', 'frames'];
    const extraKey = Object.keys(step).find((k) => !allowedKeys.includes(k));
    if (extraKey !== undefined)
      throw invalid(`${where} ("${action}") has unknown key "${extraKey}".`, `Allowed keys for "${action}": ${allowedKeys.join(', ')}.`);

    if (action === 'hold') {
      const mask = keyMask(step.hold, `${where} "hold"`);
      const count = frameCount(step, fps, where);
      for (let f = 0; f < count; ++f) pushFrame(mask, f === 0 ? mask : 0);
    } else if (action === 'press') {
      const mask = keyMask(step.press, `${where} "press"`);
      const count = frameCount(step, fps, where, 1);
      for (let f = 0; f < count; ++f) pushFrame(mask, f === 0 ? mask : 0);
    } else if (action === 'wait') {
      let count;
      if (step.frames !== undefined) {
        if (step.wait !== 0 && step.wait !== null && step.wait !== true)
          throw invalid(`${where} cannot set nonzero "wait" together with "frames".`);
        count = frameCount({ frames: step.frames }, fps, where);
      } else {
        count = framesIn(step.wait, 'wait', fps, where);
      }
      for (let f = 0; f < count; ++f) pushFrame(0, 0);
    } else if (action === 'stick') {
      const mask = stickMask(step.stick, where);
      const count = frameCount(step, fps, where);
      for (let f = 0; f < count; ++f) pushFrame(mask, f === 0 ? mask : 0);
    } else if (action === 'look' || action === 'pointer') {
      const vec = step[action];
      if (!Array.isArray(vec) || vec.length !== 2 || vec.some((v) => typeof v !== 'number' || !Number.isFinite(v) || Math.abs(v) > 1000))
        throw invalid(`${where} "${action}" must be [dx, dy] finite numbers in radians.`);
      const count = frameCount(step, fps, where, 1);
      const dx = vec[0] / count, dy = vec[1] / count;
      for (let f = 0; f < count; ++f) pushFrame(0, 0, dx, dy);
    } else if (action === 'shot') {
      const name = step.shot;
      claim(name, where, 'shot');
      shotNames.push(name);
      // If shot is the very first step, draw one idle frame so there is a rendered image to capture.
      if (!frames.length) pushFrame(0, 0);
      frames.at(-1).shots.push(name);
    } else if (action === 'record') {
      if (film) throw invalid(`${where} records inside another recording.`, 'End the first one, then start the next.');
      claim(step.record, where, 'record');
      const inner = step.steps;
      if (inner !== undefined && (!Array.isArray(inner) || !inner.length || step.seconds !== undefined || step.frames !== undefined))
        throw invalid(`${where} "record" takes "seconds", "frames" or a list of "steps" to play meanwhile.`);
      film = { name: step.record, pictures: 0 };
      if (inner) play(inner, `${where}, `);
      else for (let f = frameCount(step, fps, where); f > 0; --f) pushFrame(0, 0);
      if (!film.pictures) throw invalid(`${where} "record" has no frames.`, 'Add a step that takes time, such as {"wait": 5}.');
      films.push(film);
      film = null;
    }
  } };
  play(steps);

  // Version 2 has pictures of a film, with a + before their name. They come without a state file.
  const lines = [`script ${films.length ? 2 : 1} ${fps} ${width} ${height}`];
  for (const frame of frames) {
    const parts = [frame.held, frame.edges, Number(frame.look[0].toFixed(6)), Number(frame.look[1].toFixed(6)), ...frame.shots, ...(frame.picture ? ['+' + frame.picture] : [])];
    lines.push(parts.join(' '));
  }
  return {
    fps,
    width,
    height,
    quality,
    frames,
    shotNames,
    films,
    scheduleText: lines.join('\n') + '\n',
  };
}
