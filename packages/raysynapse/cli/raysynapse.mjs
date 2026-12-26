#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// The command line of the package. Every command answers with the verdict first, in few words, and `--json` gives the same as data.
import { parseArgs } from 'node:util';
import { Trouble } from './browser.mjs';

const help = `npx raysynapse <command>

  docs [words]           Guides, recipes and every setting, offline. Without words it lists them
  shot [page] [steps]    Play the page without a window, take pictures, check the scene
  model <file>           Size, clips, joints and materials of a model, and what it looks like
  shaders [files]        Compile your own surface shaders (.slang) into public/shaders.json. --watch does it at each change
  new <folder>           A small game to change, with sky, light, a character and controls
  init                   Tell AI agents in this project where the guides are (AGENTS.md)

shot plays the folder you are in, or an address. Time moves only with the steps, so every run is the same:
  npx raysynapse shot start hold:w:2 moved top
  npx raysynapse shot http://localhost:5173 press:space until:"game.won" won --timeout 120
  Steps   shot:name or a name    a picture as the player sees it
          top front back left right corner    the same scene from outside
          view:0,5,9:0,1,0       a picture from a place to a point
          hold:w:2  press:space  drag:200,0  click:640,360  wait:1    keys, mouse and seconds
          until:code  eval:code  pick:640,360    play until it is true, print a value, name a thing
  Options --out folder  --size 1280x720  --quality low  --labels  --profile  --timeout 60  --json`;

const commands = {
  async shot({ positionals, values }) {
    const { parseSteps, shoot, describe, views } = await import('./shot.mjs');
    const [first] = positionals, page = first !== undefined && (/^https?:|[\\/]|^\.{1,2}$|\.html?(\?|$)/.test(first)) ? positionals.shift() : '.';
    // A plain word is the name of a picture.
    const words = (positionals.length ? positionals : ['game', 'corner', 'top']).map((word) => (/^[\w.-]+$/.test(word) && !views.includes(word) ? `shot:${word}` : word)), steps = parseSteps(words);
    if (!steps.some((step) => step.do === 'shot')) steps.push(...parseSteps(['shot:end']));
    const [width, height] = (values.size ?? '1280x720').split('x').map(Number), timeout = Number(values.timeout ?? 60);
    if (!(width >= 64 && height >= 64 && width <= 4096 && height <= 4096)) throw new Trouble('--size takes pixels, such as 1280x720.');
    if (!(timeout > 0)) throw new Trouble('--timeout takes seconds.');
    if (!['low', 'medium', 'high', undefined].includes(values.quality)) throw new Trouble('--quality takes low, medium or high.');
    const report = await shoot({ target: page, steps, out: values.out, width, height, labels: values.labels, profile: values.profile, quality: values.quality, timeout });
    return { ok: report.ok && !!report.scene, text: describe(report), data: report };
  },
  async docs({ positionals, values }) {
    const { answer } = await import('./docs.mjs');
    return answer(positionals, values);
  },
  async model({ positionals, values }) {
    const { inspectModel } = await import('./model.mjs');
    return inspectModel(positionals[0], values);
  },
  async shaders({ positionals, values }) {
    const { shaders } = await import('./shaders.mjs');
    return shaders(positionals, values);
  },
  async new({ positionals, values }) {
    const { create } = await import('./project.mjs');
    return create(positionals[0], values);
  },
  async init({ values }) {
    const { tellAgents } = await import('./project.mjs');
    return tellAgents('.', values);
  },
};

const [name, ...rest] = process.argv.slice(2);
if (!name || ['help', '--help', '-h'].includes(name)) {
  console.log(help);
} else {
  let json = rest.includes('--json');
  try {
    if (!Object.hasOwn(commands, name)) throw new Trouble(`No command is called ${name}.`, `Commands are ${Object.keys(commands).join(', ')}.`);
    if (rest.includes('--help') || rest.includes('-h')) { console.log(help); process.exit(); }
    let given;
    try {
      given = parseArgs({ args: rest, allowPositionals: true, options: { out: { type: 'string' }, size: { type: 'string' }, timeout: { type: 'string' }, quality: { type: 'string' }, labels: { type: 'boolean' }, profile: { type: 'boolean' }, all: { type: 'boolean' }, watch: { type: 'boolean' }, json: { type: 'boolean' } } });
    } catch (error) {
      throw new Trouble(error.message.split('. ')[0] + '.', 'npx raysynapse help lists the options.');
    }
    json = given.values.json ?? false;
    const { ok, text, data } = await commands[name](given);
    console.log(json ? JSON.stringify(data) : text);
    process.exitCode = ok ? 0 : 1;
  } catch (error) {
    const known = error instanceof Trouble;
    if (json) console.log(JSON.stringify({ ok: false, error: error.message, fix: error.fix || undefined }));
    else console.error(`FAILED: ${known ? error.message : error.stack}${known && error.fix ? `\nTo fix it: ${error.fix}` : ''}`);
    process.exitCode = 1;
  }
}
// Nothing should be left, but a command that has answered must end.
if (name) setTimeout(() => process.exit(), 3000).unref();
