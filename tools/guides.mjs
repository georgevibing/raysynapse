// SPDX-License-Identifier: MIT
// The shape of a feature guide. docs/engineering/documentation.md has the rule: what you get, how to turn it
// on, what it costs, where it stops and what to do when it fails.
//   node tools/guides.mjs sun-shadows meshes     check guides by their id in docs/map.mjs
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

export const parts = [['Turn it on', 'Use it'], ['Cost'], ['Limits'], ['When it fails']];
// Pages under Features that are a table or a list, not a guide to one feature.
export const tables = ['features', 'choose', 'import-support'];
const words = text => text.split(/\s+/).filter(Boolean).length;
const prose = md => md.replace(/^```[^]*?^```/gm, '');

// The paragraph a guide shares with docs/choose.md: the lines that turn the feature on in a new game.
export function activation(md, choose) {
  const part = md.split(/\n## (?:Turn it on|Use it)\n/)[1]?.split('\n## ')[0] ?? '';
  return [...part.split('\n\n'), md.split('\n\n')[1] ?? ''].find(p => p.includes('raster.hpp') && choose.includes(p)) ?? '';
}

export function shape(md) {
  const problems = [], text = prose(md);
  const heads = [...text.matchAll(/^## (.+)$/gm)].map(m => m[1]);
  if (heads.length !== parts.length || !heads.every((h, i) => parts[i].includes(h)))
    problems.push(`sections are "${heads.join(' | ')}". Use "${parts.map(p => p.join('" or "')).join(' | ')}"`);
  if (/^#{4,} /m.test(text)) problems.push('no heading below ###');
  const intro = text.split('\n## ')[0].split('\n\n').slice(1).map(p => p.trim()).filter(p => p && !/^(?:!\[|\[!\[|<)/.test(p));
  if (intro.length !== 1 || words(intro[0]) < 10 || words(intro[0]) > 60)
    problems.push(`say what you get in one paragraph of 10 to 60 words before the first section (found ${intro.length} paragraphs, ${words(intro.join(' '))} words)`);
  const count = words(text.replace(/^\|.*$/gm, ''));
  if (count > 1400) problems.push(`${count} words outside code and tables. Keep it under 1400 and move the rest to the engineering record`);
  return problems;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { pages } = await import('../docs/map.mjs');
  let failed = false;
  const choose = readFileSync('docs/choose.md', 'utf8').replaceAll('\r\n', '\n');
  for (const id of process.argv.slice(2)) {
    const file = pages.find(page => page[1] === id)?.[3];
    if (!file) { console.log(id + ': no such guide'); failed = true; continue; }
    const now = readFileSync(file, 'utf8').replaceAll('\r\n', '\n');
    let old = '';
    try { old = execFileSync('git', ['show', 'HEAD:' + file], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).replaceAll('\r\n', '\n'); } catch {}
    const before = words(old), problems = shape(now);
    // tools/manual.test.mjs compares these paragraphs with the settings guide.
    for (const paragraph of old.split('\n\n'))
      if (paragraph.length > 80 && !paragraph.startsWith('Medium and High already give you') && choose.includes(paragraph) && !now.includes(paragraph))
        problems.push('a paragraph shared with docs/choose.md changed or went missing: "' + paragraph.slice(0, 70) + '..."');
    failed ||= problems.length > 0;
    console.log(`${id}: ${before} -> ${words(now)} words${problems.length ? '' : ', ok'}`);
    for (const problem of problems) console.log('  ' + problem);
  }
  process.exit(failed ? 1 : 0);
}
