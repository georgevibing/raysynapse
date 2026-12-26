// SPDX-License-Identifier: MIT
// npx raysynapse shot: play a page without a window, take pictures and say in words and numbers what is there.
import { mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { join, relative, resolve } from 'node:path';
import { launch, Trouble } from './browser.mjs';
import { judge, lightOf } from './judge.mjs';
import { locate, serve, written } from './serve.mjs';
import { projectAround, refresh } from './shaders.mjs';

export const views = ['top', 'front', 'back', 'left', 'right', 'corner'];
const keys = { up: 'ArrowUp', down: 'ArrowDown', left: 'ArrowLeft', right: 'ArrowRight', space: 'Space', enter: 'Enter', escape: 'Escape', esc: 'Escape', tab: 'Tab', shift: 'ShiftLeft', ctrl: 'ControlLeft', control: 'ControlLeft', alt: 'AltLeft', backtick: 'Backquote', backspace: 'Backspace' };
const codes = { ArrowUp: 38, ArrowDown: 40, ArrowLeft: 37, ArrowRight: 39, Space: 32, Enter: 13, Escape: 27, Tab: 9, ShiftLeft: 16, ControlLeft: 17, AltLeft: 18, Backquote: 192, Backspace: 8 };
const texts = { Space: ' ', Enter: 'Enter', Escape: 'Escape', Tab: 'Tab', ShiftLeft: 'Shift', ControlLeft: 'Control', AltLeft: 'Alt', Backquote: '`' };

/** A key by its letter, its number, a common name or its name in KeyboardEvent.code. */
export function keyOf(name) {
  const code = /^[a-z]$/i.test(name) ? `Key${name.toUpperCase()}` : /^\d$/.test(name) ? `Digit${name}` : keys[name.toLowerCase()] ?? name;
  if (!/^(Key[A-Z]|Digit\d|F\d{1,2})$/.test(code) && !(code in codes)) throw new Trouble(`No key is called ${name}.`, `Use a letter, a digit, ${Object.keys(keys).join(', ')}, or a KeyboardEvent.code.`);
  const letter = code.match(/^(?:Key|Digit)(.)$/)?.[1];
  return { code, key: letter?.toLowerCase() ?? texts[code] ?? code, windowsVirtualKeyCode: letter?.charCodeAt(0) ?? codes[code] ?? 111 + Number(code.slice(1)) };
}

const seconds = (text, step, fallback) => {
  if (text === undefined && fallback !== undefined) return fallback;
  const value = Number(text);
  if (!(value > 0 && value <= 600)) throw new Trouble(`${step} needs seconds above 0.`, 'For example hold:w:2 or wait:0.5.');
  return value;
};
const numbers = (text, count, step) => {
  const values = String(text ?? '').split(',').map(Number);
  if (values.length !== count || !values.every(Number.isFinite)) throw new Trouble(`${step} needs ${count} numbers with commas between them.`);
  return values;
};

/** Read steps such as `hold:w:2`, `press:space`, `shot:moved` and `top`. */
export function parseSteps(words) {
  let unnamed = 0;
  return words.map((word) => {
    const [kind, ...rest] = word.split(':'), all = rest.join(':');
    if (views.includes(word)) return { do: 'shot', name: word, view: word };
    switch (kind) {
      case 'shot': return { do: 'shot', name: all || `picture-${++unnamed}`, view: null };
      case 'view': {
        if (views.includes(rest[0])) return { do: 'shot', name: rest[1] ?? rest[0], view: rest[0] };
        return { do: 'shot', name: rest[2] ?? `view-${++unnamed}`, view: { position: numbers(rest[0], 3, 'view'), target: numbers(rest[1], 3, 'view') } };
      }
      case 'hold': return { do: 'hold', keys: (rest[0] ?? '').split('+').map(keyOf), seconds: seconds(rest[1], word) };
      case 'press': return { do: 'hold', keys: (rest[0] ?? '').split('+').map(keyOf), seconds: seconds(rest[1], word, 1 / 30) };
      case 'wait': return { do: 'wait', seconds: seconds(rest[0], word) };
      case 'drag': return { do: 'drag', by: numbers(rest[0], 2, 'drag'), seconds: seconds(rest[1], word, 0.3) };
      case 'click': return { do: 'click', at: numbers(rest[0], 2, 'click') };
      case 'pick': return { do: 'pick', at: numbers(rest[0], 2, 'pick') };
      case 'until': case 'eval': if (all) return { do: kind, code: all };
    }
    throw new Trouble(`No step is called ${word}.`, `Steps are shot:name, ${views.join(', ')}, view:x,y,z:x,y,z, hold:w:2, press:space, drag:200,0, click:640,360, wait:1, until:code, eval:code and pick:640,360.`);
  });
}

const measure = `async (data) => {
  const image = await createImageBitmap(await (await fetch('data:image/png;base64,' + data)).blob()), canvas = new OffscreenCanvas(320, Math.round(320 * image.height / image.width)), context = canvas.getContext('2d', { willReadFrequently: true });
  context.drawImage(image, 0, 0, canvas.width, canvas.height);
  return (${lightOf})(context.getImageData(0, 0, canvas.width, canvas.height).data);
}`;
const drawLabels = `async (data, labels) => {
  const image = await createImageBitmap(await (await fetch('data:image/png;base64,' + data)).blob()), canvas = document.createElement('canvas'), context = canvas.getContext('2d');
  [canvas.width, canvas.height] = [image.width, image.height];
  context.drawImage(image, 0, 0);
  context.font = '600 13px system-ui, sans-serif';
  context.textBaseline = 'middle';
  for (const { name, x, y } of labels) {
    const wide = context.measureText(name).width + 8, left = Math.max(0, Math.min(canvas.width - wide, x - wide / 2));
    context.fillStyle = 'rgba(0,0,0,.72)';
    context.fillRect(left, y - 9, wide, 18);
    context.fillStyle = '#fff';
    context.fillText(name, left + 4, y);
  }
  return canvas.toDataURL('image/png').split(',')[1];
}`;

/** Play the page and report. Prints nothing. */
export async function shoot({ target = '.', steps, out = 'out/shots', width = 1280, height = 720, small = 768, labels = false, profile = false, quality = null, timeout = 60, fps = 60, warm = 45 }) {
  const started = Date.now(), spentOn = [], mark = (what) => { if (process.env.RAYSYNAPSE_TIMES) spentOn.push(`${what} ${Date.now() - started}`); }, end = started + timeout * 1000, left = () => Math.max(1, end - Date.now());
  const place = locate(target), folder = resolve(out);
  // A picture of an old shader would mislead. This is before the time starts, because the compiler may have to come first.
  if (place.folder) { const again = await refresh(place.project ?? projectAround(place.folder), (line) => console.error(line)); if (again) console.error(again); }
  mkdirSync(folder, { recursive: true });
  const script = readFileSync(join(import.meta.dirname, 'page.js'), 'utf8');
  let served = null, browser = null, timer = null, late = false, doing = 'the start of the page', frames = 0, spent = 0;
  const close = async () => { clearTimeout(timer); await Promise.all([browser?.close(), served?.close()]); };
  const interrupted = () => void close().finally(() => process.exit(130));
  process.once('SIGINT', interrupted).once('SIGTERM', interrupted);
  const report = { ok: false, pictures: [], answers: [], errors: [], console: [], scene: null, notes: [], frameMs: null, how: '' };
  try {
    timer = setTimeout(() => { late = true; void browser?.close(); }, left());
    // Both have to end before one can fail, or a browser stays behind.
    const both = await Promise.allSettled([serve(place, { timeout: Math.min(30000, left()) }), launch({ timeout: Math.min(20000, left()) })]);
    [served, browser] = both.map(({ value = null }) => value);
    for (const { reason } of both) if (reason) throw reason;
    report.how = served.how;
    mark('started');
    const page = await browser.page({ width, height, script });
    report.errors = page.wrong;
    report.console = page.said;
    const inside = (name, ...values) => page.run(`__raysynapse.${name}(${values.map((value) => JSON.stringify(value ?? null)).join(',')})`);
    await page.go(served.url);
    // Until the renderer draws and nothing more is on its way.
    let state = null;
    for (let calm = 0, since = Date.now(), failed = 0; calm < 3; await new Promise((done) => setTimeout(done, 80))) {
      state = await inside('state', quality).catch(() => null); // Null while the page loads.
      calm = state && !state.busy ? calm + 1 : 0;
      if (left() < Math.min(10000, timeout * 250) || (!state?.renderer && Date.now() - since > 20000)) break;
      // A page that failed does not get further by waiting.
      if (page.wrong.length && Date.now() - (failed ||= Date.now()) > 3000) break;
    }
    mark('loaded');
    if (!state?.renderer) {
      const data = await page.picture();
      writeFileSync(join(folder, 'page.png'), data);
      report.pictures.push({ name: 'page', file: join(folder, 'page.png') });
      report.notes.push(`No renderer started.${state?.canvas ? '' : ' The page has no canvas.'}${state?.text ? ` The page says: ${state.text.replace(/\s+/g, ' ')}` : ''}`);
      return report;
    }
    // Nothing was drawn yet, because of an error or because it takes long. More pictures of nothing would only hide it.
    if (state.busy && (page.wrong.length || !state.begun)) {
      const data = await page.picture();
      writeFileSync(join(folder, 'page.png'), marked(data));
      report.pictures.push({ name: 'page', file: join(folder, 'page.png') });
      report.notes.push(page.wrong.length ? 'The page stopped before its first frame, so no step was played'
        : `Still loading after ${Math.round((Date.now() - started) / 1000)} s, so no step was played. Give it more time with --timeout ${timeout * 2}`);
      return report;
    }
    if (state.busy) report.notes.push('Something was still loading when the pictures were taken');
    await page.run('__raysynapse.hold()');
    // In pieces, so that a run without enough time can say how far it came.
    const play = async (time, full = 24) => {
      let count = Math.max(1, Math.round(time * fps)), draws = true;
      while (count > 0) {
        const piece = count > 90 ? 60 : count, done = await inside('step', piece, 1 / fps, piece === count ? full : 0);
        frames += done.drawn;
        spent += done.ms;
        count -= piece;
        ({ draws } = done);
      }
      if (!draws && !report.notes.some((note) => note.startsWith('The page draws'))) report.notes.push('The page draws no frames by itself. Call renderer.start, or renderer.render in your own requestAnimationFrame loop');
    };
    await play(warm / fps, warm);
    // Only pictures of an earlier run go. Files of somebody else in this folder stay.
    for (const file of readdirSync(folder)) if (/\.png$/.test(file)) { if (readFileSync(join(folder, file)).includes('raysynapse shot')) rmSync(join(folder, file)); }
    mark('warm');
    for (const step of steps) {
      doing = `step ${steps.indexOf(step) + 1} of ${steps.length}`;
      mark(step.name ?? step.do);
      switch (step.do) {
        case 'wait': await play(step.seconds); break;
        case 'hold':
          for (const key of step.keys) await page.call('Input.dispatchKeyEvent', { type: 'keyDown', ...key, ...(key.key.length === 1 && { text: key.key }) });
          await play(step.seconds);
          for (const key of step.keys) await page.call('Input.dispatchKeyEvent', { type: 'keyUp', ...key });
          await play(1 / fps);
          break;
        case 'drag': {
          const count = Math.max(2, Math.round(step.seconds * fps)), at = (share) => ({ x: width / 2 + step.by[0] * share, y: height / 2 + step.by[1] * share });
          await page.call('Input.dispatchMouseEvent', { type: 'mousePressed', button: 'left', buttons: 1, clickCount: 1, ...at(0) });
          for (let i = 1; i <= count; ++i) {
            await page.call('Input.dispatchMouseEvent', { type: 'mouseMoved', button: 'left', buttons: 1, ...at(i / count) });
            await play(1 / fps);
          }
          await page.call('Input.dispatchMouseEvent', { type: 'mouseReleased', button: 'left', clickCount: 1, ...at(1) });
          await play(1 / fps);
          break;
        }
        case 'click': {
          const at = { x: step.at[0], y: step.at[1], button: 'left', clickCount: 1 };
          await page.call('Input.dispatchMouseEvent', { type: 'mouseMoved', x: at.x, y: at.y });
          await page.call('Input.dispatchMouseEvent', { type: 'mousePressed', buttons: 1, ...at });
          await play(2 / fps);
          await page.call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
          await play(2 / fps);
          break;
        }
        case 'eval': {
          let done = null;
          await page.run(`__raysynapse.begin(async (renderer) => (${step.code}))`, { user: true }).catch((error) => { done = { error: error.message }; });
          for (const since = Date.now(); !done && Date.now() - since < 20000;) if (!(done = await inside('settled'))) { await play(2 / fps); await new Promise((next) => setTimeout(next, 15)); }
          const value = done?.value ?? null;
          if (done?.error || !done) report.errors.push(`eval ${step.code}: ${done?.error ?? 'has no answer after 20 s'}`);
          report.answers.push({ code: step.code, value });
          await play(1 / fps);
          break;
        }
        case 'until': {
          let met = false, waited = 0;
          for (; waited < 60 && Date.now() < end - 3000; waited += 0.25) {
            if ((met = !!(await page.run(`(async (renderer) => !!(${step.code}))(__raysynapse.renderer())`).catch(() => false)))) break;
            await play(0.25, 0);
          }
          await inside('step', 16, 0); // The moment stands still while the picture settles.
          report.answers.push({ code: `until ${step.code}`, value: met ? `after ${waited} s` : 'never' });
          if (!met) report.errors.push(`${step.code} did not come true in ${waited} s of play`);
          break;
        }
        case 'pick': report.answers.push({ code: `pick ${step.at}`, value: await inside('pick', ...step.at) }); break;
        case 'shot': {
          const own = step.view === null, size = own ? [width, height] : [small, Math.round((small * height) / width)];
          if (!own) {
            await page.call('Emulation.setDeviceMetricsOverride', { width: size[0], height: size[1], deviceScaleFactor: 1, mobile: false });
            await inside('look', step.view);
            await new Promise((done) => setTimeout(done, 60)); // The canvas takes its new size.
            await inside('step', 24, 0); // Time stands still while the picture settles.
          }
          let data = (await page.picture()).toString('base64');
          const name = step.name.replace(/[^\w.-]+/g, '-'), file = join(folder, `${name}.png`), numbers = await page.run(`(${measure})('${data}')`);
          if (labels) data = await page.run(`(${drawLabels})('${data}', ${JSON.stringify(await inside('labels'))})`);
          writeFileSync(file, marked(Buffer.from(data, 'base64')));
          report.pictures.push({ name, file, size, light: numbers, hints: own ? judge(numbers) : [] });
          if (own) report.scene = await inside('inspect');
          else {
            await inside('look', null);
            await page.call('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
            await new Promise((done) => setTimeout(done, 60));
            await inside('step', 2, 0);
          }
        }
      }
    }
    report.scene ??= await inside('inspect');
    report.frameMs = frames ? Math.round((spent / frames) * 10) / 10 : null;
    if (profile) report.profile = await page.run('__raysynapse.profile(2000)').catch(() => null);
    report.notes.push(...report.scene.notes);
    delete report.scene.notes;
    report.ok = !report.errors.length;
    return report;
  } catch (error) {
    if (late) {
      const slow = frames ? ` ${frames} frames took ${Math.round(spent / frames)} ms each.${spent / frames > 60 ? ' That is slow: the scene is heavy, or other programs use the graphics card. --profile names the longest passes.' : ''}` : '';
      const said = `This took longer than ${timeout} s, at ${doing}.${slow}`, help = `Give it more time with --timeout ${timeout * 2}, or play fewer seconds.`;
      if (!report.pictures.length) throw new Trouble(said, `${help}${report.errors.length ? ` The page said: ${report.errors[0]}` : ''}`);
      report.errors.push(`${said} ${help} The pictures before it are good`);
      return report;
    }
    if (error instanceof Trouble && report.errors.length) error.message += ` The page said: ${report.errors[0]}`;
    throw error;
  } finally {
    process.off('SIGINT', interrupted).off('SIGTERM', interrupted);
    report.seconds = Math.round((Date.now() - started) / 100) / 10;
    if (served) report.errors.splice(0, Infinity, ...await Promise.all(report.errors.map((error) => written(error, served.url))));
    mark('closing');
    await close();
    mark('closed');
    if (spentOn.length) console.error(spentOn.join('\n'));
    if (report.pictures.length) writeFileSync(join(folder, 'report.json'), JSON.stringify(report, null, 1) + '\n');
  }
}

// A note inside our own pictures, so that a later run knows which it may replace.
function marked(png) {
  const text = Buffer.from('tEXtSoftware\0raysynapse shot'), chunk = Buffer.alloc(text.length + 8);
  chunk.writeUInt32BE(text.length - 4, 0);
  text.copy(chunk, 4);
  let crc = ~0;
  for (const byte of text) { crc ^= byte; for (let bit = 0; bit < 8; ++bit) crc = (crc >>> 1) ^ (crc & 1 ? 0xedb88320 : 0); }
  chunk.writeUInt32BE(~crc >>> 0, text.length + 4);
  return Buffer.concat([png.subarray(0, 33), chunk, png.subarray(33)]);
}

/** The report as a few lines. The verdict comes first. */
export function describe(report) {
  const { scene, pictures, errors, notes, answers } = report, lines = [], path = (file) => relative('.', file).replaceAll('\\', '/');
  lines.push(errors.length ? `FAILED: ${errors.length} error${errors.length > 1 ? 's' : ''}` : scene ? 'ok' : 'FAILED: nothing was drawn');
  for (const error of errors.slice(0, 10)) lines.push(`  error: ${error}`);
  if (errors.length > 10) lines.push(`  ${errors.length - 10} more in report.json`);
  for (const { code, value } of answers) lines.push(`${code} = ${JSON.stringify(value)}`);
  lines.push('', 'Pictures, look at them:');
  for (const { file, light, hints = [] } of pictures) lines.push(`  ${path(file)}${light ? `  brightness ${light.dark} to ${light.bright}, middle ${light.middle}, ${light.black}% black, ${light.white}% white` : ''}`, ...hints.map((hint) => `    ${hint}`));
  if (scene) {
    const { camera: { position, target, fov } } = scene;
    lines.push('', `Camera at [${position}] to [${target}], fov ${fov}. Quality ${scene.quality}, ${report.frameMs} ms a frame here at ${scene.size.join('x')}.`);
    lines.push(`Scene: ${scene.copies} copies of ${scene.models.length} models, ${scene.inView} in view, ${scene.lights?.lights ?? 0} lamps. Name, copies, size in metres, nearest one:`);
    for (const { name, copies, size, at, clip } of scene.models.slice(0, 20)) lines.push(`  ${name}${copies > 1 ? ` x${copies}` : ''}  ${size.join(' x ')}  at [${at}]${clip ? `  plays ${clip}` : ''}`);
    if (scene.models.length > 20) lines.push(`  ${scene.models.length - 20} more in report.json`);
  }
  if (notes.length) lines.push('', 'Worth a look:', ...notes.map((note) => `  ${note}`));
  const { profile } = report;
  if (profile?.medianMs) lines.push('', `In real time: ${profile.medianMs.toFixed(1)} ms a frame (median), limited by ${profile.limit === 'unknown' ? 'nothing it can name' : `the ${profile.limit}`}. Longest passes in ms: ${[...profile.graphics].sort((a, b) => b.ownMs - a.ownMs).slice(0, 5).map(({ name, ownMs }) => `${name} ${ownMs.toFixed(1)}`).join(', ')}`);
  if (report.console.length) lines.push('', 'Console:', ...report.console.slice(-8).map((line) => `  ${line.slice(0, 200)}`));
  return lines.join('\n');
}
