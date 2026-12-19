// What the menu offers. Players come from TARGETS in dev.mjs, so a player added
// there appears here. Every plan is a preview. Only run() starts anything.
import { readdirSync } from 'node:fs';
import { createProject } from '../../examples/starter/create.mjs';
import { DEFAULT_PORT, TARGETS, createContext, doctor, execute, formatCommand, formatDoctor, planRun } from '../dev.mjs';
import { projects, remember } from '../projects.mjs';

export const groups = ['Play', 'Tools'];
export const fieldNames = { player: 'Player', renderer: 'Renderer', preset: 'Preset' };
const labels = { native: 'Windows · D3D12', web: 'Browser · WebGPU', full: 'Full', plain: 'Plain' };
export const label = (value) => labels[value] ?? value;

// Games first. Anything missing here follows in the order dev lists it.
const order = ['game', 'crossing', 'orbit', 'fire', 'night-line', 'cosmos', 'particles', 'relay', 'viewer'];
const tags = {
  game: 'First-person station game', orbit: 'Top-down reef rescue', fire: 'Wood fire, smoke and water',
  'night-line': 'Railway hall from Blender', cosmos: 'Planet built from C++ shapes', particles: 'Particle graph editor',
  relay: 'Animated telegraph keys', viewer: 'Materials and quality presets',
};
const keys = {
  game: 'WASD  Walk    E  Use    `  Free flight',
  crossing: 'A/D  Lane    Space  Suit    1/2  Scale    `  Free flight',
  orbit: 'WASD  Steer    `  Free flight',
  fire: 'Drag  Orbit    `  Free flight',
};

export function selections(item, saved = {}) {
  return Object.fromEntries(Object.entries(item.fields ?? {}).map(([name, choices]) =>
    [name, choices.includes(saved?.[name]) ? saved[name] : choices[0]]));
}

async function port(host) {
  return host.reservePort(DEFAULT_PORT).then(() => DEFAULT_PORT, () => 0);
}

function player(name, host, context) {
  const target = TARGETS[name];
  const modes = ['native', 'web'].filter((mode) => target[mode] && (mode === 'web' || host.platform === 'win32'));
  const fields = { player: modes };
  for (const [field, choices] of Object.entries(target.choices ?? {})) fields[field] = Object.keys(choices);
  if (modes.some((mode) => target[mode].preset)) fields.preset = ['full', 'plain'];
  const request = (values) => ({
    target: name, native: values.player === 'native', web: values.player === 'web', port: undefined,
    noBuild: false, dryRun: true, plain: values.preset === 'plain',
    extra: Object.entries(target.choices ?? {}).flatMap(([field, choices]) => choices[values[field]] ?? []),
  });
  return {
    id: name, group: 0, title: target.title, subtitle: tags[name] ?? target.summary, detail: target.summary, art: name, fields, hint: keys[name],
    plan(values) {
      const plan = planRun(request(values), host, context());
      const built = plan.steps.every((step) => step.produces.every((file) => host.isFile(file)));
      return {
        state: !plan.ready ? 'setup' : built ? 'ready' : 'build',
        windowed: plan.mode === 'native',
        missing: plan.missing.map((gap) => gap.label),
        advice: plan.missing.flatMap((gap) => gap.hint),
        notes: plan.notes,
        commands: [...plan.steps.map((step) => step.command), plan.run.command].filter(Boolean).map((command) => formatCommand(command, host))
          .concat(plan.run.url ? `Open ${plan.run.url}` : []),
        async run(session) {
          await session.prepare?.({ download: true, log: session.out });
          const real = { ...request(values), dryRun: false };
          if (values.player === 'web') real.port = await port(session);
          return execute(planRun(real, session), session);
        },
      };
    },
  };
}

function project({ title, folder, name, trusted, entry = 'run.mjs' }, host) {
  return {
    id: 'project:' + name, group: 0, title, subtitle: `${trusted ? 'Your project' : 'Found'} in ${name}`, detail: folder, art: 'project',
    fields: { player: host.platform === 'win32' ? ['native', 'web'] : ['web'] },
    hint: 'WASD  Move    1 2 3  Look    `  Free flight',
    plan(values) {
      const web = values.player === 'web';
      // A project made before the program was called playtest.exe builds game.exe.
      const built = (name) => host.path.join(folder, 'out', web ? 'web/player/index.html' : 'windows/player/' + name);
      const out = web || host.isFile(built('playtest.exe')) ? built('playtest.exe') : built('game.exe');
      const command = [host.execPath, host.path.join(folder, entry), ...(web ? ['--web'] : [])];
      return {
        state: host.isFile(out) ? 'ready' : 'build', windowed: !web, missing: [], advice: [], confirm: !trusted,
        notes: trusted ? [] : ['This folder was not created here. Continue only if you trust it. It runs its own code.'],
        commands: [formatCommand(command, host)],
        async run(session) {
          remember(host, folder);
          const args = web ? ['--port', String(await port(session))] : [];
          return (await session.run({ file: command[0], args: [...command.slice(1), ...args], cwd: folder })).code;
        },
      };
    },
  };
}

function freeFolder(host) {
  const p = host.path, parent = p.dirname(host.root);
  const taken = new Set(readdirSync(parent).map((name) => name.toLowerCase()));
  let name = 'my-game';
  for (let i = 2; taken.has(name); ++i) name = `my-game-${i}`;
  return p.join(parent, name);
}

const creation = (host) => ({
  id: 'new', group: 0, title: 'New game', subtitle: 'Start from a small template', art: 'project', fields: {},
  detail: 'A project of your own beside this checkout, with a moving character, sunlight, text and two surface shaders.',
  hint: 'Pick your own folder with ./dev new ../name',
  plan() {
    const folder = freeFolder(host);
    return {
      state: 'ready', missing: [], advice: [], notes: [], verb: 'Create', confirm: true, commands: [`Create ${folder}`],
      run(session) {
        createProject(folder);
        remember(host, folder);
        session.out(`Created ${folder}`);
        session.out('Press Esc, then open it from the Play list.');
        session.out('Edit main.cpp. Put .glb models in models/ and name the player in game.json.');
        return 0;
      },
    };
  },
});

function make(target, title, subtitle, detail, host, context, tools = []) {
  return {
    id: target, group: 1, title, subtitle, detail, art: 'tool', fields: {},
    plan() {
      const { probe, makeTargets } = context();
      const missing = ['make', ...tools].filter((name) => !probe[name].ok);
      return {
        state: missing.length ? 'setup' : 'tool', missing: missing.map((name) => probe[name].label), advice: ['Run Check this computer for the full list.'], notes: [],
        verb: 'Run', confirm: true, commands: [`make ${target}`],
        async run(session) {
          await session.prepare?.({ download: true, log: session.out });
          if (!makeTargets.has(target)) throw Error(`The Makefile has no ${target} target.`);
          return session.command([probe.make.path, target]);
        },
      };
    },
  };
}

export function library(host) {
  let current;
  const context = () => (current ??= createContext(host));
  const names = [...order.filter((name) => TARGETS[name]), ...Object.keys(TARGETS).filter((name) => !order.includes(name))];
  const found = projects(host);
  const listed = (trusted) => found.filter((entry) => entry.trusted === trusted).map((entry) => project(entry, host));
  const items = [
    ...listed(true),
    ...names.map((name) => player(name, host, context)),
    ...listed(false),
    creation(host),
    {
      id: 'doctor', group: 1, title: 'Check this computer', subtitle: 'Compilers, port and players', art: 'tool', fields: {},
      detail: 'Show which tools were found, where they are and what each missing one blocks.',
      plan: () => ({
        state: 'tool', missing: [], advice: [], notes: [], verb: 'Run', commands: ['node tools/dev.mjs doctor'],
        async run(session) {
          await session.prepare?.();
          session.out(formatDoctor(await doctor(session), session));
          return 0;
        },
      }),
    },
    make('test', 'Quick tests', 'Node tests, under a minute', 'Run the tool, example and release tests. No compiler or GPU.', host, context),
    make('check', 'Full check', 'What a contribution must pass', 'Build the CPU core and examples, then run every test. No GPU.', host, context, ['cmake', 'ninja', 'msvc'].filter((tool) => tool !== 'msvc' || host.platform === 'win32')),
    make('lint', 'Lint', 'Scripts and documentation links', 'Check every script and each local link in the guides.', host, context),
    make('setup', 'Install packages', 'Importer and documentation', 'Install the locked Node packages with pnpm. They import models and build the site.', host, context),
    make('docs', 'Documentation site', 'Guides and live demos', 'Build every browser player and guide, then serve them. The first build is long.', host, context, ['cmake', 'ninja', 'emcmake', 'slangc']),
  ];
  return { items, reset: () => { current = undefined; } };
}
