// README.md is the project's front page. Its outline, length and image set are fixed here on purpose.
// docs/engineering/documentation.md has the rule, and docs/engineering/decisions.md the decision behind it. The maintainers
// decide about the outline. When a section is full, move detail into a guide and leave its limit here as it is.
import assert from 'node:assert/strict';
import { existsSync, readFileSync, statSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replace(/\r\n/g, '\n');
const readme = read('README.md');
const lines = readme.split('\n');

const where = 'Put new material in a guide under docs/ or in an example README and link it from the Documentation table. ' +
              'See docs/engineering/documentation.md, "README".';

// Section title and the most lines it may hold, blank lines included.
const outline = [
  ['Why RaySynapse', 18],
  ['Quick start', 18],
  ['Features', 16],
  ['Gallery', 20],
  ['Documentation', 14],
  ['Platforms', 12],
  ['Project status', 5],
  ['Contributing', 5],
  ['Licence', 4],
];
const maxLines = 135;
const maxLead = 34;         // title, badges, navigation and the hero image
const featureRows = ['Light', 'Image', 'Materials', 'Characters', 'World', 'Game kit'];
const images = [
  'docs/media/choir.webp',
  'examples/meridian/windows.png',
  'examples/meridian/web.png',
  'docs/media/heliopause.webp',
  'docs/media/meridian.webp',
  'docs/media/last-coal.webp',
  'examples/game/salute.png',
  'docs/media/tidal-relay.webp',
  'examples/model-viewer/cosmos.png',
];
const remote = /^(https?:|mailto:)/;

const sections = () => {
  const found = [];
  lines.forEach((line, i) => { if (/^## /.test(line)) found.push({ title: line.slice(3).trim(), start: i }); });
  found.forEach((s, i) => { s.end = i + 1 < found.length ? found[i + 1].start : lines.length; s.body = lines.slice(s.start + 1, s.end).join('\n'); });
  return found;
};

// The anchor GitHub gives a heading.
const slug = heading => heading.trim().toLowerCase().replace(/[^\p{L}\p{N} _-]/gu, '').replace(/ /g, '-');
const anchors = markdown => new Set(markdown.split('\n').filter(l => /^#{1,6} /.test(l)).map(l => slug(l.replace(/^#+ /, ''))));

test('the README keeps its fixed outline', () => {
  assert.deepEqual(sections().map(s => s.title), outline.map(([title]) => title),
    'README sections were added, removed, renamed or reordered. ' + where);
  assert.equal(lines.filter(l => /^#{3,6} /.test(l)).length, 0, 'README sections do not nest. ' + where);
  assert.equal((readme.match(/<h1\b/g) ?? []).length + lines.filter(l => /^# /.test(l)).length, 1, 'README has one title');
});

test('the README stays short', () => {
  const count = readme.endsWith('\n') ? lines.length - 1 : lines.length;
  assert.ok(count <= maxLines, `README is ${count} lines, limit ${maxLines}. ` + where);
  const all = sections();
  assert.ok(all[0].start <= maxLead, `README opening is ${all[0].start} lines, limit ${maxLead}. ` + where);
  for (const [i, [title, limit]] of outline.entries()) {
    const length = all[i].end - all[i].start;
    assert.ok(length <= limit, `"${title}" is ${length} lines, limit ${limit}. ` + where);
  }
  for (const [i, line] of lines.entries())
    if (!line.includes('<img') && !line.startsWith('|') && !line.includes('<td'))
      assert.ok(line.length <= 420, `README line ${i + 1} is a wall of text (${line.length} characters). ` + where);
});

test('the README has one code block: the commands that start a game', () => {
  const fences = lines.filter(l => l.startsWith('```'));
  assert.deepEqual(fences, ['```sh', '```'], 'README holds exactly one shell block. API examples belong in guides. ' + where);
  const block = readme.slice(readme.indexOf('```sh\n') + 6, readme.lastIndexOf('```'));
  assert.ok(block.includes('./dev new ../my-game\ncd ../my-game\n./dev\n'), 'the three starting commands changed');
  assert.ok(block.trim().split('\n').length <= 5, 'the starting commands grew past five lines');
  const quick = sections().find(s => s.title === 'Quick start');
  assert.ok(quick.body.includes('```sh'), 'the commands belong in Quick start');
  const setup = quick.body.split('```sh')[0];
  assert.match(setup, /\]\(docs\/distribution\.md[^)]*\)/, 'show native consumers the SDK before the starter');
  assert.match(setup, /without Node[\s\S]*starter[\s\S]*Node\.js 24[\s\S]*Git/i);
});

test('the README shows the pinned set of real captures, each described', () => {
  const tags = [...readme.matchAll(/<img\b[^>]*>/g)].map(([tag]) => ({
    src: /\bsrc="([^"]*)"/.exec(tag)?.[1] ?? '', alt: /\balt="([^"]*)"/.exec(tag)?.[1] ?? '' }));
  const marks = [...readme.matchAll(/!\[([^\]]*)\]\(([^)\s]+)\)/g)].map(([, alt, src]) => ({ src, alt }));
  const local = [...tags, ...marks].filter(image => !remote.test(image.src));
  assert.deepEqual(local.map(image => image.src).sort(), [...images].sort(),
    'README images changed. Replace a capture only with a better one of the same kind, and update this list in the same commit. ' + where);
  for (const image of [...tags, ...marks]) assert.ok(image.alt.trim().length >= 3, `image ${image.src} needs alt text`);
  for (const src of images) {
    assert.ok(existsSync(resolve(root, src)), `README image ${src} is missing`);
    assert.ok(statSync(resolve(root, src)).size <= 2 * 1024 * 1024, `README image ${src} is over 2 MiB`);
  }
  const badges = tags.filter(image => remote.test(image.src));
  assert.ok(badges.length <= 8, `README has ${badges.length} badges, limit 8`);
  const gallery = sections().find(s => s.title === 'Gallery').body;
  assert.match(gallery, /custom passes/, 'the gallery labels examples that add their own passes');
  assert.match(gallery, /experimental/, 'the gallery labels experimental examples');
});

test('every README link and anchor leads somewhere', () => {
  const targets = [...readme.matchAll(/\]\(([^)\s]+)\)/g), ...readme.matchAll(/\bhref="([^"]+)"/g)].map(([, url]) => url);
  assert.ok(targets.length > 20);
  const own = anchors(readme);
  for (const url of targets) {
    if (remote.test(url)) continue;
    const [file, anchor] = url.split('#');
    if (!file) { assert.ok(own.has(anchor), `README links to missing section #${anchor}`); continue; }
    const target = resolve(root, file);
    assert.ok(existsSync(target), `README links to missing ${file}`);
    if (anchor && file.endsWith('.md')) assert.ok(anchors(read(file)).has(anchor), `README links to missing ${url}`);
  }
});

test('the feature table keeps six rows and links each guide', () => {
  const features = sections().find(s => s.title === 'Features').body;
  const rows = features.split('\n').filter(l => /^\| \*\*/.test(l));
  assert.deepEqual(rows.map(r => /^\| \*\*([^*]+)\*\*/.exec(r)[1]), featureRows,
    'the feature table has six fixed rows. Add a capability as a few linked words in a row, and list it in docs/features.md. ' + where);
  for (const row of rows) assert.ok(row.length <= 520, `feature row "${row.slice(2, 30)}…" is too long. ` + where);
  assert.ok(features.includes('](docs/features.md)'), 'Features links the full feature matrix');
  for (const [, url] of features.matchAll(/\]\(([^)\s]+)\)/g)) assert.match(url, /^docs\/[a-z-]+\.md(#[a-z0-9-]+)?$/, `feature link ${url} must point to a guide in docs/`);
});

test('the README carries no logs, measurements or other backends', () => {
  const prose = readme.replace(/<img\b[^>]*>/g, '').replace(/\]\([^)]*\)/g, ']').replace(/\bhref="[^"]*"/g, '');
  const banned = [
    [/\bWebGL\b/i, 'browser rendering is WebGPU only'],
    [/\b\d+(\.\d+)?\s?(ms|fps|MiB|MB|GB)\b/, 'measurements belong in the guide that owns them'],
    [/\b\d{1,2} (January|February|March|April|May|June|July|August|September|October|November|December)\b|\b20\d\d-\d\d-\d\d\b/, 'dated notes belong in the changelog'],
    [/\b[PSTGXDO]\d\.\d\b|\b(alpha|beta)\.\d\b/i, 'task and version numbers go stale here'],
    [/\b(TODO|FIXME|WIP|coming soon)\b/i, 'unfinished notes do not belong on the front page'],
    [/\b(?=[0-9a-f]*\d)(?=[0-9a-f]*[a-f])[0-9a-f]{7,40}\b/, 'commit hashes belong in the test log'],
  ];
  for (const [pattern, why] of banned) {
    const hit = pattern.exec(prose);
    assert.equal(hit, null, `README contains "${hit?.[0]}": ${why}. ` + where);
  }
});

test('the contributor guidance states the same outline', () => {
  const page = 'docs/engineering/documentation.md', guidance = read(page);
  assert.ok(guidance.includes('\n## README\n'), page + ' explains the README rule');
  const rule = guidance.split('\n## README\n')[1].split('\n## ')[0];
  const listed = /come these sections: ([^.]+)\./.exec(rule)?.[1].split(', ');
  assert.deepEqual(listed, outline.map(([title]) => title), page + ' lists the README sections in order');
  assert.ok(rule.includes('tools/readme.test.mjs'), page + ' names this test');
  assert.ok(rule.includes('](decisions.md#the-readme-is-the-front-page)'), page + ' links the decision');
  assert.ok(read('docs/engineering/decisions.md').includes('\n## The README is the front page\n'), 'The decision is on record');
  assert.ok(read('AGENTS.md').includes(`](${page})`), 'AGENTS.md leads to ' + page);
});

test('the README states platform support accurately', () => {
  const platforms = sections().find(s => s.title === 'Platforms').body;
  assert.match(platforms, /Direct3D 12/);
  assert.match(platforms, /WebGPU/);
  assert.match(platforms, /Native Vulkan \| Supported/);
  assert.ok(platforms.includes('docs/devices.md#where-it-runs'), 'Platforms links device coverage');
  assert.doesNotMatch(readme, /experimental.{0,25}vulkan|vulkan.{0,25}experimental/i,
    'README must not label Vulkan as experimental');
});
