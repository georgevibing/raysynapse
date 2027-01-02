// SPDX-License-Identifier: MIT
// Plays the test page in real browsers and listens to what leaves the mixer. No GPU and no speakers needed.
//   emcmake cmake -S . -B out/sound-web -DRAYSYNAPSE_BUILD_SOUND=ON -DBUILD_TESTING=ON && cmake --build out/sound-web
//   PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_SOUND_PAGE=out/sound-web/raysynapse/sound node --test raysynapse/sound/web/page.test.mjs
// RAYSYNAPSE_SOUND_BROWSERS names others than chromium. RAYSYNAPSE_SOUND_WEBKIT is a WebKit that Playwright does not find.
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { extname, join, resolve } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';

const { PLAYWRIGHT_PATH, RAYSYNAPSE_SOUND_PAGE, RAYSYNAPSE_SOUND_BROWSERS = 'chromium', RAYSYNAPSE_SOUND_WEBKIT } = process.env;
const skip = !PLAYWRIGHT_PATH || !RAYSYNAPSE_SOUND_PAGE ? 'Set PLAYWRIGHT_PATH and RAYSYNAPSE_SOUND_PAGE' : false;
const types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };
const options = {
  // Autoplay policy: no sound before a click or a key.
  chromium: { channel: 'chromium', args: ['--autoplay-policy=document-user-activation-required'], ignoreDefaultArgs: ['--mute-audio'] },
  webkit: RAYSYNAPSE_SOUND_WEBKIT ? { executablePath: RAYSYNAPSE_SOUND_WEBKIT } : {},
};

for (const name of skip ? ['no browser'] : RAYSYNAPSE_SOUND_BROWSERS.split(',')) describe(name, { skip }, () => {
  let server, browser, page;
  const logs = [];
  const state = () => page.evaluate(() => JSON.parse(Module.ccall('json', 'string', [], [])));
  const until = async (what, done) => {
    let now;
    for (let i = 0; i < 100; ++i) {
      now = await state();
      if (done(now)) return now;
      await new Promise((wake) => setTimeout(wake, 100));
    }
    assert.fail(`${what} did not happen in 10 seconds: ${JSON.stringify(now)}\n${logs.join('\n')}`);
  };
  // The last 0.6 seconds that left the mixer: its level and the largest bend between neighbours.
  // A smooth wave bends little. A gap or a click bends a lot.
  // `call` names a function of the page and its argument. It runs in the middle of that time.
  const listen = (call) => page.evaluate(async (call) => {
    const { context, node } = Module.raysynapseSound[0];
    const ear = new AnalyserNode(context, { fftSize: 32768 });
    node.connect(ear);
    if (call) setTimeout(() => Module[call[0]](call[1]), 600);
    await new Promise((wake) => setTimeout(wake, 1000));
    const heard = new Float32Array(32768);
    ear.getFloatTimeDomainData(heard);
    node.disconnect(ear);
    let sum = 0, bend = 0;
    for (let i = 2; i < heard.length; ++i) {
      sum += heard[i] ** 2;
      bend = Math.max(bend, Math.abs(heard[i] - 2 * heard[i - 1] + heard[i - 2]));
    }
    return { level: Math.sqrt(sum / heard.length), bend, rate: context.sampleRate };
  }, call);
  // The level of each channel that leaves the mixer.
  const levels = () => page.evaluate(async () => {
    const { context, node, channels } = Module.raysynapseSound[0];
    const split = new ChannelSplitterNode(context, { numberOfOutputs: channels });
    const ears = Array.from({ length: channels }, (_, i) => { const ear = new AnalyserNode(context, { fftSize: 8192 }); split.connect(ear, i); return ear; });
    node.connect(split);
    await new Promise((wake) => setTimeout(wake, 400));
    const heard = ears.map((ear) => { const x = new Float32Array(8192); ear.getFloatTimeDomainData(x); return Math.hypot(...x) / Math.sqrt(8192); });
    node.disconnect(split);
    return heard;
  });
  const smoothHum = ({ level, bend, rate }, label) => {
    const amplitude = 9000 / 32768;
    // The analyser folds both speakers into one. A mono sound has the same samples in both, 3 dB down.
    assert(Math.abs(level / (amplitude / Math.SQRT2 * Math.SQRT1_2) - 1) < .02, `${label}: level ${level}`);
    const smooth = amplitude * Math.SQRT1_2 * (2 * Math.PI * 220 / rate) ** 2;
    assert(bend < smooth * 1.5 + 2e-4, `${label}: a gap or a click, bend ${bend} of ${smooth}`);
  };

  before(async () => {
    // From a folder below the root and without special headers, as a plain web host serves a game.
    server = createServer((request, response) => {
      const file = join(resolve(RAYSYNAPSE_SOUND_PAGE), new URL(request.url, 'http://x').pathname.replace(/^\/games\/sound\//, ''));
      if (!types[extname(file)] || !existsSync(file)) return response.writeHead(404).end();
      response.writeHead(200, { 'content-type': types[extname(file)] }).end(readFileSync(file));
    });
    await new Promise((ready) => server.listen(0, '127.0.0.1', ready));
    const playwright = await import(pathToFileURL(join(PLAYWRIGHT_PATH, 'index.mjs')).href);
    browser = await playwright[name].launch({ headless: true, ...options[name] });
    page = await browser.newPage();
    page.on('console', (message) => logs.push(message.text()));
    page.on('pageerror', (error) => logs.push('page error: ' + error.message));
  });
  after(async () => { await browser?.close(); server?.close(); });

  test('waits for the first click, says so and then plays', async () => {
    // The page itself writes down what it sees. A script from outside counts as a click.
    await page.addInitScript(() => {
      window.seen = [];
      setInterval(() => { if (window.Module?.raysynapseSound) window.seen.push(JSON.parse(Module.ccall('json', 'string', [], [])).status); }, 50);
    });
    await page.goto(`http://127.0.0.1:${server.address().port}/games/sound/raysynapse-sound-page.html`);
    await new Promise((wake) => setTimeout(wake, 1000));
    await page.mouse.click(300, 300);
    const now = await until('sound after the click', (s) => s.status === 'playing' && s.heard === 1 && !s.loading);
    const seen = await page.evaluate(() => window.seen);
    if (name === 'chromium') assert(seen.includes('blocked'), `seen: ${[...new Set(seen)]}`);
    assert.equal(now.playing, 1, 'the loop plays and the beep from before the click is over');
    assert(now.voices.length === 1 && now.voices[0].heard && now.voices[0].db < 0, JSON.stringify(now.voices));
    assert(now.latency > 0 && now.latency < .2, `latency ${now.latency}`);
    assert.deepEqual(now.problems.map((problem) => problem.sound).sort(), ['bad', 'nothing']);
    assert(!logs.some((line) => line.startsWith('page error')), logs.join('\n'));
  });
  test('a loop has no gap and no click', async () => smoothHum(await listen(), 'hum'));
  test('a place is heard on its side, and with headphones in both ears', async () => {
    const loud = 9000 / 32768 / Math.SQRT2;
    await page.evaluate(() => Module._place(1, 0));
    const [left, right] = await levels();
    assert(left < loud * .01 && Math.abs(right / loud - 1) < .02, `on the right: ${left} ${right}`);
    await page.evaluate(() => Module._headphones(1));
    await until('headphones', (s) => s.headphones);
    const [far, near] = await levels();
    assert(far > loud * .2 && near > far, `with headphones: ${far} ${near}`);
    await page.evaluate(() => { Module._headphones(0); Module._place(0, 1); });
    await until('speakers', (s) => !s.headphones);
    smoothHum(await listen(), 'in front');
  });
  // The beep lasts only 100 ms. Observe the mixer on animation frames so
  // a polling interval the length of the entire sound cannot miss it.
  const hearBeep = () => page.evaluate(() => new Promise((resolve, reject) => {
    const timeout = setTimeout(() => {
      cancelAnimationFrame(frame);
      reject(new Error('The mixer did not report two sounds in 10 seconds'));
    }, 10_000);
    const check = () => {
      if (JSON.parse(Module.ccall('json', 'string', [], [])).heard === 2) {
        clearTimeout(timeout);
        resolve();
      } else frame = requestAnimationFrame(check);
    };
    Module._beep();
    let frame = requestAnimationFrame(check);
  }));
  test('a short sound starts, is counted and ends', async () => {
    await hearBeep();
    await until('its end', (s) => s.playing === 1);
  });
  test('music is read while it plays, also while a level loads', async () => {
    await page.evaluate(() => { Module._hush(1); Module._music(1); });
    const first = await until('music', (s) => s.music === 'long' && s.musicTime > 1);
    assert.equal(first.voices.find((voice) => !voice.heard)?.why, 'It is paused');
    assert(first.bytes < 9e6, `long files are not kept as samples of their own: ${first.bytes}`);
    await page.evaluate(() => Module._music(2));
    await until('the next piece', (s) => s.music === 'longer');
    await page.evaluate(() => Module._music(2));
    smoothHum(await listen(), 'music while files load');
    const now = await until('all files', (s) => !s.loading);
    assert.equal(now.stalls, 0);
    smoothHum(await listen(), 'music after that');
    await page.evaluate(() => { Module._music(0); Module._hush(0); });
    await until('the end of the music', (s) => !s.music && s.playing === 1);
  });
  test('the sound rests when the game stops and comes back', async () => {
    await page.evaluate(() => Module._freeze());
    await new Promise((wake) => setTimeout(wake, 1500));
    assert((await listen()).level < 1e-6, 'silent while nobody calls update()');
    await page.evaluate(() => Module._go());
    await until('sound again', (s) => s.status === 'playing' && s.peak > .1);
    smoothHum(await listen(), 'after the rest');
  });
  const reopen = async () => {
    const previous = await page.evaluate(() => {
      const session = Module.raysynapseSound[0].session;
      Module._restart();
      return session;
    });
    // The last frame can still report a playing loop while the new context
    // loads its worklet. Only attach an analyser to the replacement node.
    await page.waitForFunction((previous) => {
      const { session, context, node, ready } = Module.raysynapseSound[0];
      return session > previous && ready && node?.context === context;
    }, previous, { timeout: 10_000 });
    // The test page must also have advanced its main loop on that context.
    const clock = await page.evaluate(() => Module.raysynapseSound[0].context.currentTime);
    await page.waitForFunction((clock) => Module.raysynapseSound[0].seen > clock, clock, { timeout: 10_000 });
    await until('sound after a restart', (s) => s.status === 'playing' && s.heard === 1 && s.peak > .05);
  };
  test('opening the output again keeps the loop and every file', async () => {
    await page.evaluate(() => Module._replace());
    await reopen();
    assert.equal(await page.evaluate(() => Module._humming()), 1);
    smoothHum(await listen(), 'after the restart');
    await hearBeep();
    await until('the end of the beep', (s) => s.playing === 1);
  });
  test('100 groups are held while a tone plays, and again after a restart', async () => {
    // The tables of the mixer grow in the middle of the tone.
    smoothHum(await listen(['_hold', 100]), 'while the mixer grows');
    const held = async (label) => {
      await until(label, (s) => s.status === 'playing' && s.heard === 1 && s.voices.some((voice) => voice.heard && voice.group === 'held 99'));
      await new Promise((wake) => setTimeout(wake, 300));
      // The group is held at a peak of .1. Without that the tone has .19 on each side.
      for (const level of await levels()) assert(Math.abs(level / (.1 * Math.SQRT1_2) - 1) < .05, `${label}: level ${level}`);
    };
    await page.evaluate(() => { Module._hush(1); Module._last(100); });
    await held('a tone in the last group');
    await reopen();
    await held('the same after a restart');
    await page.evaluate(() => { Module._last(0); Module._hush(0); });
    await until('the first tone alone', (s) => s.playing === 1 && s.heard === 1);
    smoothHum(await listen(), 'after the held tone');
  });
  test('more streams than the sound module has memory for are refused on the page', async () => {
    const { said, mixers } = await page.evaluate(() => ({ said: Module.ccall('refusal', 'string', ['number'], [9000]), mixers: Module.raysynapseSound.length }));
    assert.match(said, /^Config::streams is 9000\. .* 512 MB\. With 512 voices that is up to 4\d{3} streams$/);
    assert.equal(mixers, 1, 'no second mixer was opened');
  });
  test('six speakers get six channels', async () => {
    // Test computers have two. The destination only says that it has more, and the mixer does the rest.
    await page.addInitScript(() => {
      const { prototype } = AudioDestinationNode, count = Object.getOwnPropertyDescriptor(AudioNode.prototype, 'channelCount');
      Object.defineProperty(prototype, 'maxChannelCount', { get: () => 6 });
      Object.defineProperty(prototype, 'channelCount', { get() { return count.get.call(this); }, set() {} });
    });
    await page.reload();
    await new Promise((wake) => setTimeout(wake, 500));
    await page.mouse.click(300, 300);
    await until('sound in 5.1', (s) => s.status === 'playing' && s.channels === 6 && s.heard === 1 && !s.loading);
    await page.evaluate(() => Module._place(Math.sin(110 * Math.PI / 180), Math.cos(110 * Math.PI / 180)));
    const heard = await levels();
    heard.forEach((level, i) => assert(i === 5 ? level > .15 : level < .005, `behind on the right: ${heard}`));
  });
});
