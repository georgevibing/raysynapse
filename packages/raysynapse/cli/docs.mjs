// SPDX-License-Identifier: MIT
// npx raysynapse docs: the guides that came with this version, a short piece at a time.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join, relative, resolve } from 'node:path';
import { Trouble } from './browser.mjs';

const root = resolve(import.meta.dirname, '../docs'), most = 6500;
const shown = (file) => { const path = relative('.', file).replaceAll('\\', '/'); return path.startsWith('../..') ? file : path; };

/** Every page cut at its headings. Settings are cut at each type, guides at each task. */
export function read(folder = root) {
  if (!existsSync(folder)) throw new Trouble('This copy of the package has no docs folder.', 'Install raysynapse again.');
  const files = readdirSync(folder, { recursive: true }).map(String).filter((file) => file.endsWith('.md') && file !== 'index.md').sort();
  return files.map((file) => {
    const text = readFileSync(join(folder, file), 'utf8'), title = text.match(/^# (.+)$/m)?.[1] ?? file, sections = [];
    let code = false, head = title, lines = [];
    const end = () => { if (lines.join('').trim()) sections.push({ title: head, text: lines.join('\n').trim() }); lines = []; };
    for (const line of text.split('\n')) {
      if (line.startsWith('```')) code = !code;
      const next = !code && line.match(/^###? (.+)$/)?.[1];
      if (next) { end(); head = next; }
      if (!/^# /.test(line) || code) lines.push(line);
    }
    end();
    return { id: file.replaceAll('\\', '/').replace(/\.md$/, ''), file: join(folder, file), title, sections, settings: /^settings[\\/]/.test(file) };
  });
}

// Words that people use for a section whose text says it otherwise.
export const also = {
  'Find the way': 'enemy npc monster chase follow patrol path ai navmesh',
  'Let things fall, collide and break': 'collision collider gravity jump wall rigid body ragdoll car vehicle explosion',
  'Hear keys, gamepads and fingers': 'keyboard mouse controls touch joystick button',
  'Follow, blend and film': 'third person orbit cutscene cinematic zoom',
  "See through the player's eyes": 'fps first person shooter gun pointer lock',
  'Put words, menus and labels over the picture': 'hud ui text score health bar pause title',
  'Click, highlight and collect things': 'select hover raycast pickup outline inventory',
  'Make shapes and textures in code': 'mesh geometry procedural building house tree',
  'Place many copies': 'instancing instance forest crowd grass scatter',
  'Wet ground, puddles and mirrors': 'reflection rain floor water',
  'Make signs, windows and screens glow': 'neon emissive light bloom',
  'Glass, car paint, cloth and skin': 'material metal gold transparent fabric',
  'Find what makes a frame slow': 'performance fps profile optimise lag',
  'Load models and place copies': 'gltf glb fbx obj import asset',
  'Play sound': 'audio music effect volume',
  'Add fire, rain and sparks': 'particle smoke explosion weather snow magic',
  'Write your own surface': 'custom shader material slang hlsl wgsl glsl effect',
  'Compile and use it': 'custom shader material slang wgsl glsl compile',
  'Look behind the surface': 'depth foam refraction haze',
  'Move the surface': 'vertex waves wind flag grass sway wobble',
  'Dissolve, scan and shimmer': 'burn appear disappear teleport hologram shield custom shader effect',
  'Water that shows its ground': 'lake sea river pond waves shader',
  'Looks to start from': 'mood lighting sunset night fog snow time of day',
};
const bare = (text) => text.toLowerCase().replace(/[^\p{L}\p{N}]+/gu, ' ').trim();
const cut = (text, room) => (text.length <= room ? text : text.slice(0, text.lastIndexOf('\n', room)) + '\n…');

/** The best answer to some words: a page, a type, one method or setting, or the sections that say most about them. */
export function find(pages, words) {
  const asked = words.join(' ').trim(), page = pages.find(({ id }) => [id, id.replace('settings/', '')].includes(asked.toLowerCase()));
  if (page && page.sections.reduce((sum, { text }) => sum + text.length, 0) <= most) return { pieces: page.sections.map((section) => ({ page, ...section })), more: [] };
  if (page) return { pieces: [{ page, title: page.title, text: `${page.sections[0].title === page.title ? cut(page.sections[0].text, 1500) + '\n\n' : ''}Too long to print whole. Ask for one of these, or read the file:\n${page.sections.filter(({ title }) => title !== page.title).map(({ title }) => `- ${title}`).join('\n')}` }], more: [] };
  // A name as it stands in code: Exposure, renderer.addLight, addLight( or effects.fog.
  const name = /^[\w$.#]+\(?\)?$/.test(asked) ? asked.replace(/[()]/g, '').split('.').at(-1) : null, pieces = [], add = (piece) => { if (!pieces.some((other) => other.text.includes(piece.text))) pieces.push(piece); };
  if (name) {
    for (const page of pages.filter(({ settings }) => settings)) for (const { title, text } of page.sections) if (title.match(/^\w+/)?.[0].toLowerCase() === name.toLowerCase()) add({ page, title, text });
    if (!pieces.length || asked.includes('.') || /^[a-z]/.test(name)) {
      for (const page of pages.filter(({ settings }) => settings)) for (const { title, text } of page.sections) {
        const lines = text.split('\n').filter((line) => new RegExp(`^- (?:type )?\`(?:static |get |async )?${name.replace('$', '\\$')}\\b`, 'i').test(line));
        if (lines.length) add({ page, title: `${title}, ${name}`, text: lines.join('\n') });
      }
    }
  }
  // Then what the guides say about it.
  const terms = [...new Set(bare(asked.replace(/([a-z])([A-Z])/g, '$1 $2')).split(' '))].filter((term) => term.length > 1 && !['the', 'and', 'for', 'how', 'to', 'with', 'of', 'in', 'an', 'do', 'can', 'my', 'is'].includes(term)), all = pages.flatMap((page) => page.sections.map((section) => ({ page, ...section })));
  const stems = terms.map((term) => term.replace(/(?:ing|ers|er|es|s)$/, '')).filter((stem) => stem.length > 1), rare = stems.map((stem) => Math.log(1 + all.length / (1 + all.filter(({ title, text }) => bare(title + ' ' + text).includes(stem)).length)));
  const scored = all.map((section) => {
    const title = bare(`${section.title} ${also[section.title] ?? ''}`), text = bare(section.text);
    let score = 0, met = 0;
    stems.forEach((stem, i) => { const inTitle = title.split(' ').some((word) => word.startsWith(stem)), often = text.split(stem).length - 1; if (inTitle || often) ++met; score += rare[i] * ((inTitle ? 6 : 0) + Math.min(4, often) * (400 / (400 + text.length) + 0.5)); });
    return { ...section, score: (score * met) / (stems.length || 1) * (section.page.settings ? 0.6 : 1) };
  }).filter(({ score }) => score > 0).sort((a, b) => b.score - a.score);
  const best = scored.filter(({ score }) => score > scored[0].score * 0.35);
  // One plain word, such as smoke, is more often a wish than a name.
  if (pieces.length && /^[a-z]+$/.test(asked) && best[0] && !best[0].page.settings && bare(`${best[0].title} ${also[best[0].title] ?? ''}`).includes(stems[0])) pieces.unshift(best.shift());
  for (const section of best.slice(0, pieces.length ? 1 : 3)) add(section);
  return { pieces, more: scored.filter((section) => !pieces.some(({ title, page }) => title === section.title && page === section.page)).slice(0, 6) };
}

export function answer(words, { all = false } = {}) {
  if (!words.length) return { ok: true, text: readFileSync(join(root, 'index.md'), 'utf8').trim(), data: read().map(({ id, title, sections }) => ({ id, title, sections: sections.map((section) => section.title) })) };
  const pages = read(), { pieces, more } = find(pages, words);
  if (!pieces.length) throw new Trouble(`Nothing here is about ${words.join(' ')}.`, 'Run npx raysynapse docs for the list. The feature guides at https://raysynapse.com/docs/features/ say more.');
  let room = all ? Infinity : most;
  const lines = [];
  for (const { page, title, text } of pieces) {
    if (room < 300) { more.unshift({ page, title }); continue; }
    const part = cut(text.replace(/^###? .+\n+/, ''), room);
    room -= part.length;
    lines.push(`## ${title}  (${shown(page.file)})`, part, '');
  }
  if (more.length) lines.push(`More: ${more.slice(0, 6).map(({ title, page }) => `${title} (${page.id})`).join(' · ')}`);
  return { ok: true, text: lines.join('\n').trim(), data: { pieces: pieces.map(({ page, title, text }) => ({ page: page.id, title, text })), more: more.map(({ page, title }) => ({ page: page.id, title })) } };
}
