// SPDX-License-Identifier: MIT
// Called by the generated project's build after all model imports succeed.
import { createHash } from 'node:crypto';
import { copyFileSync, createReadStream, existsSync, lstatSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { extname, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { isModel } from '../../raysynapse/assets/convert.mjs';
import { coded } from './errors.mjs';
import { GAME_RULES } from './game-schema.mjs';
import { failure, ImportError, importForGame, importLevelForGame, levelReport, pagesBeside, PLAYER_KEY_FILE, readGame, report } from './import.mjs';

// Each line names a pack. The installed list can add the player's actions after tabs.
function roster(folder) {
  const names = readFileSync(join(folder, 'list.txt'), 'utf8').split(/\r?\n/).filter(Boolean).map((line) => line.split('\t')[0]);
  for (const name of names)
    if (!/^[^/\\:\r\n\t]+\.pack$/u.test(name)) throw Error(`Invalid model name in ${folder}/list.txt: ${name}`);
  return names;
}

// robot.glb becomes robot.pack, and tree.fbx becomes tree.fbx.pack, so both can be there.
const packOf = (file) => file.replace(/\.glb$/i, '') + '.pack';
const modelOf = (pack) => pack.replace(/\.pack$/, '').replace(/^.*$/, (name) => (isModel(name) ? name : name + '.glb'));
const levelOf = (file) => file.replace(/\.glb$/i, '.level');

// The models a build takes, by the same rule as the project's CMakeLists.txt. Projects made before
// MODEL_KINDS take .glb only. hero.fbx beside hero.glb is its source.
export function modelsOf(project) {
  const file = join(project, 'CMakeLists.txt'), names = readdirSync(join(project, 'models')).sort();
  const kinds = (existsSync(file) && /^set\(MODEL_KINDS ([^)]*)\)/m.exec(readFileSync(file, 'utf8'))?.[1].trim().split(/\s+/)) || ['glb'];
  return names.filter((name) => isModel(name) && kinds.includes(extname(name).slice(1).toLowerCase()) && (/\.glb$/i.test(name) || !names.includes(name.replace(/\.\w+$/, '.glb'))));
}

// What the project's CMakeLists.txt asks of every import.
export function settingsOf(project) {
  const file = join(project, 'CMakeLists.txt'), text = existsSync(file) ? readFileSync(file, 'utf8') : '';
  const on = (name, usual) => ({ ON: true, OFF: false })[new RegExp(`^set\\(${name} (ON|OFF)\\)`, 'm').exec(text)?.[1]] ?? usual;
  return { stream: on('GAME_STREAM_MODELS', false), ...(on('GAME_VIRTUAL_GEOMETRY', true) ? {} : { virtualGeometry: false }), ...(on('GAME_KEEP_SKELETONS', false) && { animated: true }) };
}

// levels.txt names each imported level. Projects made before levels have none.
function levelRoster(folder) {
  const file = join(folder, 'levels.txt');
  if (!existsSync(file)) return [];
  const names = readFileSync(file, 'utf8').split(/\r?\n/).filter(Boolean);
  for (const name of names)
    if (!/^[^/\\:\r\n\t]+\.level$/u.test(name)) throw Error(`Invalid level name in ${folder}/levels.txt: ${name}`);
  return names;
}

// What the game reads at start and again when ./dev sends a change. One line each, with tabs
// between the numbers and the names. The player is the first model.
//   scene 1
//   sky     r g b
//   sun     x y z r g b                      toward the sun, then its light
//   model   size x y z turn | pack | action=clip ...
//   material mask r g b a roughness metallic r g b | pack | name | wetting
//                                            mask 1 colour, 2 roughness, 4 metallic, 8 glow. The wetting is a number
//                                            of raysynapse::render::Wetting, left out when game.json has none
//   text    when x y size | words            when 0 always, 1 wide, 2 narrow
//   level   | file                             the level game.json names, from levels/
export function describeScene(names, stage, game, levels = []) {
  const have = names.map(modelOf);
  const missing = (file, where) => {
    const near = have.find((name) => name.toLowerCase() === file.toLowerCase());
    return coded(new ImportError(`game.json names ${file} ${where}, but models/ ${have.length ? `holds ${have.join(', ')}` : 'is empty'}.`,
      near ? `File names are case sensitive. Use "${near}".` : 'Use one of them, or add the file.'), 'RS-IMPORT-MODEL-MISSING', { stage: 'import', file: 'game.json' });
  };
  const { player, scene, materials, text } = game;
  if (!have.includes(player.model)) throw missing(player.model, 'as the player');
  const sidecar = (file) => JSON.parse(readFileSync(join(stage, packOf(file) + '.json'), 'utf8'));
  const row = (kind, values, ...words) => [kind, values.map((x) => +x.toFixed(6)).join(' '), ...words].join('\t');
  const lines = ['scene 1', row('sky', scene.sky), row('sun', [...scene.sun.toward, ...scene.sun.light]),
    row('model', [player.size, 0, 0, 0, 0], packOf(player.model), ...Object.entries(sidecar(player.model).actions ?? {}).map(([action, clip]) => `${action}=${clip}`))];
  for (const object of scene.objects) {
    if (!have.includes(object.model)) throw missing(object.model, 'in "scene.objects"');
    lines.push(row('model', [object.size, ...object.at, object.turn * Math.PI / 180], packOf(object.model)));
  }
  // Models without a position stand behind the player, alternating left and right.
  const placed = new Set([player.model, ...scene.objects.map((object) => object.model)]);
  have.filter((file) => !placed.has(file)).forEach((file, i) =>
    lines.push(row('model', [1.6, Math.ceil((i + 1) / 2) * (i % 2 ? -2.4 : 2.4), 0, -2, 0], packOf(file))));
  for (const material of materials) {
    if (!have.includes(material.model)) throw missing(material.model, 'under "materials"');
    const known = sidecar(material.model).materials ?? [];
    if (!known.includes(material.name)) {
      const near = known.find((name) => name.toLowerCase() === material.name.toLowerCase());
      throw coded(new ImportError(`${material.model} has no material named "${material.name}", which game.json changes.`,
        known.length ? `Its materials are ${known.map((name) => `"${name}"`).join(', ')}.` : 'It has no materials.',
        near ? `Names are case sensitive. Use "${near}".` : 'Use the material name from Blender.'), 'RS-IMPORT-MATERIAL-MISSING', { stage: 'import', file: 'game.json' });
    }
    const { colour = [1, 1, 1, 1], roughness = 0, metallic = 0, glow = [0, 0, 0] } = material;
    const mask = (material.colour ? 1 : 0) | (material.roughness !== undefined ? 2 : 0) | (material.metallic !== undefined ? 4 : 0) | (material.glow ? 8 : 0);
    lines.push(row('material', [mask, ...colour, ...(colour.length === 3 ? [1] : []), roughness, metallic, ...glow], packOf(material.model), material.name,
      ...(material.wetting ? [GAME_RULES.wetting.indexOf(material.wetting)] : [])));
  }
  for (const line of text) lines.push(row('text', [['always', 'wide', 'narrow'].indexOf(line.when), ...line.at, line.size], line.words));
  if (game.level) {
    const file = levelOf(game.level), held = levels.map((name) => name.replace(/\.level$/, '.glb'));
    if (!levels.includes(file)) {
      const near = held.find((name) => name.toLowerCase() === game.level.toLowerCase());
      throw coded(new ImportError(`game.json names ${game.level} as its level, but levels/ ${held.length ? `holds ${held.join(', ')}` : 'is empty'}.`,
        near ? `File names are case sensitive. Use "${near}".` : 'Export the level into levels/, or change "level" in game.json.'), 'RS-LEVEL-MISSING', { stage: 'import', file: 'game.json' });
    }
    lines.push(row('level', [], file));
  }
  return lines.join('\n') + '\n';
}

// The installed list names every pack, the player first with the clip number of each action,
// for example "robot.pack<tab>idle=0<tab>walk=1".
export function gameList(names, stage, game) {
  const wanted = packOf(game.player.model);
  if (!names.includes(wanted)) describeScene(names, stage, game); // Throws with the files that exist.
  const { actions } = JSON.parse(readFileSync(join(stage, wanted + '.json'), 'utf8'));
  const first = [wanted, ...Object.entries(actions ?? {}).map(([action, clip]) => `${action}=${clip}`)].join('\t');
  return [first, ...names.filter((name) => name !== wanted)].join('\n') + '\n';
}

// Edit distance, to tell a typing mistake from another word.
function distance(a, b) {
  let row = Array.from({ length: b.length + 1 }, (_, i) => i);
  for (let i = 1; i <= a.length; ++i) {
    const next = [i];
    for (let j = 1; j <= b.length; ++j)
      next.push(Math.min(row[j] + 1, next[j - 1] + 1, row[j - 1] + (a[i - 1] !== b[j - 1])));
    row = next;
  }
  return row[b.length];
}

// The game's code plays some actions on the player by name. GAME_ACTIONS in the project's
// CMakeLists.txt lists them. An animated player needs every one of them in game.json, or the
// game would stop the first time it asked. A player without clips stands still and needs none.
// game.json can hold more actions than the list. sidecar is model.pack.json of the player.
export function requireActions(game, sidecar, required = []) {
  const have = Object.keys(sidecar.actions ?? {}), missing = required.filter((action) => !have.includes(action));
  if (!sidecar.clips?.length || !missing.length) return;
  const quoted = (names) => names.map((name) => `"${name}"`).join(', ');
  const spare = have.filter((action) => !required.includes(action));
  const steps = missing.map((action) => {
    const near = spare.find((other) => Math.abs(other.length - action.length) <= 2 && distance(other.toLowerCase(), action.toLowerCase()) <= Math.min(2, action.length - 1));
    return near ? `"${near}" looks like a typing mistake. Rename it to "${action}".` : `Add "${action}": "<clip>" with one of its clips, ${quoted(sidecar.clips)}.`;
  });
  throw coded(new ImportError(`The game plays ${quoted(missing)} on ${game.player.model}, but "player.actions" in game.json has ${have.length ? `only ${quoted(have)}` : 'no actions'}.`,
    ...steps, 'The actions the game needs are listed as GAME_ACTIONS in CMakeLists.txt. Change that list together with main.cpp.'), 'RS-IMPORT-ACTION-MISSING', { stage: 'import', file: 'game.json' });
}

// The watcher supplies the exact changed paths. Also notice files replaced between
// batches, including backdated copies. Never retain the source bytes in the watcher.
function stamp(path) {
  const s = lstatSync(path, { bigint: true, throwIfNoEntry: false });
  if (s?.isFile()) return [s.dev, s.ino, s.size, s.ctimeNs, s.mtimeNs].join('/');
  return null;
}

// Used only for live saves in a generated project. Leave the build's inputs and link
// dependencies alone. A later build or package still performs the normal CMake checks.
export async function refreshModels(project, stage, output, actions, cache, log, dirty) {
  let importing = '';
  try {
    const { player } = readGame(project);
    const models = join(project, 'models');
    const names = modelsOf(project), settings = settingsOf(project);
    // The pictures and material files that a model can name. A .glb holds its own.
    const others = readdirSync(models, { recursive: true }).map(String).filter((name) => !isModel(name)).sort().map((name) => [name, stamp(join(models, name))]).filter(([, at]) => at);
    mkdirSync(stage, { recursive: true });
    const retained = new Set(), next = new Map();
    let readBytes = 0;
    for (const name of names) {
      importing = 'models/' + name;
      const source = join(models, name), file = packOf(name), pack = join(stage, file);
      const old = cache.get(name), input = stamp(source);
      const binding = (name === player.model ? JSON.stringify(player.actions) : '') + (/\.glb$/i.test(name) ? '' : JSON.stringify(others));
      let hash = old?.hash;
      if (!input || input !== old?.input || !dirty || dirty.has(importing)) {
        const digest = createHash('sha256');
        for await (const chunk of createReadStream(source)) {
          digest.update(chunk);
          readBytes += chunk.length;
        }
        hash = digest.digest('hex');
      }
      const sidecar = pack + '.json';
      if (hash === old?.hash && binding === old.binding && old.pack && old.pack === stamp(pack) &&
          old.sidecar && old.sidecar === stamp(sidecar)) {
        if (old.installed && old.installed === stamp(join(output, file))) retained.add(file);
      } else {
        // Invalidate any CMake player-key stamp in a shared stage before mutating a model sidecar
        // so a later Ninja build after an offline revert cannot skip re-import via restat.
        rmSync(join(stage, PLAYER_KEY_FILE), { force: true });
        const result = await importForGame(source, pack, project, settings);
        for (const line of report(importing, result)) log(line);
      }
      if (input !== stamp(source)) throw coded(new ImportError('The source changed during import. Save it again.'), 'RS-IMPORT-PUBLISH', { stage: 'import', file: importing });
      next.set(name, { input, hash, binding, pack: stamp(pack), sidecar: stamp(sidecar), file });
    }
    // Levels are imported the same way. A level that cannot be used stops the batch, so the
    // game keeps the last level that worked.
    const levelFolder = join(project, 'levels');
    const levels = existsSync(levelFolder) ? readdirSync(levelFolder).filter((name) => /\.glb$/i.test(name)).sort() : [];
    for (const name of levels) {
      importing = 'levels/' + name;
      const source = join(levelFolder, name), file = levelOf(name), level = join(stage, file);
      const old = cache.get(importing), input = stamp(source);
      let hash = old?.hash;
      if (!input || input !== old?.input || !dirty || dirty.has(importing)) {
        const digest = createHash('sha256');
        for await (const chunk of createReadStream(source)) {
          digest.update(chunk);
          readBytes += chunk.length;
        }
        hash = digest.digest('hex');
      }
      if (hash === old?.hash && old.pack && old.pack === stamp(level)) {
        if (old.installed && old.installed === stamp(join(output, file))) retained.add(file);
      } else {
        for (const line of levelReport(importing, await importLevelForGame(source, level, settings))) log(line);
      }
      if (input !== stamp(source)) throw coded(new ImportError('The source changed during import. Save it again.'), 'RS-IMPORT-PUBLISH', { stage: 'import', file: importing });
      next.set(importing, { input, hash, pack: stamp(level), file });
    }
    importing = '';
    if (levels.length || existsSync(join(stage, 'levels.txt'))) writeFileSync(join(stage, 'levels.txt'), levels.map((name) => levelOf(name) + '\n').join(''));
    writeFileSync(join(stage, 'list.txt'), names.map(packOf).join('\n') + '\n');
    publishModels(stage, output, project, actions.split(',').filter(Boolean), retained);
    // Only the installed set is authoritative. Failed batches cannot bless partial imports.
    cache.clear();
    for (const [name, entry] of next) {
      entry.installed = stamp(join(output, entry.file));
      cache.set(name, entry);
    }
    return { ok: true, readBytes, copiedPacks: names.length + levels.length - retained.size };
  } catch (error) {
    const lines = importing.startsWith('levels/') ? [`${importing} was not imported. ${error.message}`, ...(error.steps ?? [])]
      : importing ? failure(importing, error) : [`game.json cannot be used. ${error.message}`, ...(error.steps ?? [])];
    return { ok: false, output: lines.join('\n') };
  }
}

// project is the game folder. Projects made before game.json pass none and keep name order.
// required is what GAME_ACTIONS holds. Projects made before it pass none and are not checked.
export function publishModels(stage, output, project, required, retained = new Set()) {
  const names = roster(stage), levels = levelRoster(stage);
  const game = project && readGame(project);
  const list = game ? gameList(names, stage, game) : readFileSync(join(stage, 'list.txt'));
  if (game && required?.length) requireActions(game, JSON.parse(readFileSync(join(stage, packOf(game.player.model) + '.json'), 'utf8')), required);
  const extra = game ? { 'scene.txt': describeScene(names, stage, game, levels) } : {};
  // Projects made before levels have no levels.txt and get none.
  if (existsSync(join(stage, 'levels.txt'))) extra['levels.txt'] = levels.map((name) => name + '\n').join('');
  // Include the streamed detail of the models that have some.
  const updates = [...names, ...levels].filter(name => !retained.has(name))
    .flatMap((name) => (existsSync(join(stage, pagesBeside(name))) ? [name, pagesBeside(name)] : [name]));
  const old = [...(existsSync(join(output, 'list.txt')) ? roster(output) : []), ...levelRoster(output)];
  mkdirSync(output, { recursive: true });
  const pending = mkdtempSync(join(output, '.pending-'));
  const backup = join(pending, 'previous');
  const moved = [], installed = [];
  let keepBackup = false;
  try {
    // Finish copying before touching the player. A missing pack or a full disk
    // must not install a mix of old and new models. Refresh the link dependency
    // even if only the contents of a model changed.
    for (const name of updates) copyFileSync(join(stage, name), join(pending, name));
    writeFileSync(join(pending, 'list.txt'), list);
    for (const [name, text] of Object.entries(extra)) writeFileSync(join(pending, name), text);
    mkdirSync(backup);
    // Keep the last working files until the list is installed. Ignore files
    // outside the old and new sets, including any user-created directories.
    const models = [...new Set([...old, ...names, ...levels])].filter((name) => !retained.has(name));
    for (const name of [...models, ...models.map(pagesBeside), 'list.txt', 'scene.txt', 'levels.txt']) {
      const file = join(output, name);
      const info = lstatSync(file, { throwIfNoEntry: false });
      if (!info) continue;
      if (!info.isFile()) throw Error(`Cannot replace ${file}. Move it outside the model folder.`);
      renameSync(file, join(backup, name));
      moved.push(name);
    }
    for (const name of [...updates, ...Object.keys(extra), 'list.txt']) {
      renameSync(join(pending, name), join(output, name));
      installed.push(name);
    }
  } catch (error) {
    try {
      for (const name of installed) renameSync(join(output, name), join(pending, name));
      for (const name of moved) renameSync(join(backup, name), join(output, name));
    } catch (rollback) {
      keepBackup = true;
      throw new AggregateError([error, rollback], `Could not restore every model. Recover remaining files from ${backup}.`);
    }
    throw error;
  } finally {
    if (!keepBackup) rmSync(pending, { recursive: true, force: true });
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    // node publish.mjs <imports> <player models> [project] [--actions idle,walk]
    const args = process.argv.slice(2), at = args.indexOf('--actions');
    const required = at < 0 ? undefined : args.splice(at, 2)[1]?.split(',').filter(Boolean) ?? [];
    const odd = required?.find((action) => !/^[\w-]{1,32}$/.test(action));
    if (odd !== undefined) throw coded(new ImportError(`GAME_ACTIONS in CMakeLists.txt holds "${odd}". Actions use letters, digits, - and _.`), 'RS-IMPORT-PUBLISH', { stage: 'import', file: 'CMakeLists.txt' });
    publishModels(args[0], args[1], args[2], required);
  } catch (error) {
    if (!(error instanceof ImportError)) throw error;
    console.error('\n' + [`game.json cannot be used. ${error.message}`, ...error.steps].join('\n') + '\nThe last working player was kept.\n');
    console.error('RS_PROBLEM ' + JSON.stringify({
      code: error.code ?? 'RS-IMPORT-PUBLISH',
      stage: 'import',
      file: error.file ?? 'game.json',
      message: error.message,
      ...(error.steps?.length ? { fix: error.steps.join(' ') } : {}),
    }));
    process.exitCode = 1;
  }
}
