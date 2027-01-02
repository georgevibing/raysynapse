// SPDX-License-Identifier: MIT
// An agent loads AGENTS.md in every session and follows what it says. So the file has a fixed outline and a limit, its links
// lead to a page and a section, and its commands exist and are the same as on the page that explains them.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { posix, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const read = file => readFileSync(resolve(root, file), 'utf8').replaceAll('\r\n', '\n');
const exists = file => existsSync(resolve(root, file));
const words = text => text.trim().split(/\s+/).length;
const withoutCode = text => text.replace(/^ *```[^]*?^ *```/gm, '');
const agents = read('AGENTS.md'), decisions = read('docs/engineering/decisions.md');

const belongs = 'A decision belongs in docs/engineering/decisions.md, a rule about code in docs/engineering/conventions.md, ' +
  'a procedure in CONTRIBUTING.md and a fact about one subsystem on its own page. AGENTS.md links them.';
const outline = ['# RaySynapse', '## Rules', '## Build and test', '## Where to look', '## Done'];
const mostRules = 7;

// Every file that an agent loads by itself, with the most words it may have. A CLAUDE.md only names the AGENTS.md beside it.
const guidance = {
  'AGENTS.md': 600,
  'examples/starter/template/AGENTS.md': 1200,
  'examples/starter/template/CLAUDE.md': 1,
  'packages/raysynapse/AGENTS.md': 850,
  'packages/raysynapse/template/AGENTS.md': 250,
  'packages/raysynapse/template/CLAUDE.md': 1,
};
const loaded = file => /(?:^|\/)(?:(?:AGENTS?|CLAUDE|GEMINI|QWEN|WARP|SKILL)(?:\.[\w-]+)*\.md|copilot-instructions\.md|[\w.-]+\.(?:instructions\.md|mdc)|\.(?:cursor|windsurf|cline)rules|\.goosehints)$/.test(file) ||
  /(?:^|\/)\.(?:agents?|claude|clinerules|codex|continue|cursor|gemini|junie|kiro|roo|windsurf)\//.test(file);

const headings = text => withoutCode(text).match(/^#+ .+$/gm) ?? [];
const section = (text, title) => text.split(`\n${title}\n`)[1]?.split(/\n#+ /)[0].trim() ?? '';
// The lines under "Rules" that are not a rule of one line, or come after the last that fits.
function surplusRules(text) {
  const lines = section(text, '## Rules').split('\n'), rules = lines.filter(line => line.startsWith('- '));
  return [...lines.filter(line => !line.startsWith('- ')), ...rules.slice(mostRules)];
}
// A digit outside the names of the tools and graphics APIs is a date, a task, a commit, a version or a measurement.
function events(text) {
  const prose = withoutCode(text).replace(/\]\([^)]*\)/g, ']').replace(/\bC\+\+\d\d\b|\bNode \d\d\b|\bDirect3D 1\d\b|\bD3D1\d\b|\b3D\b/g, '');
  return prose.match(/\bowner(?:'s|’s)? decision\b|[^\s|]*\d[^\s|]*/gi) ?? [];
}
// Each decision is one paragraph that starts with its date. The last section is a table with one row for each.
const related = 'Decisions that stand with their feature', mostInDecision = 120, mostInRow = 40;
function longDecisions(text) {
  return text.split('\n## ').slice(1).flatMap(part => {
    const [title, ...lines] = part.split('\n'), body = lines.join('\n').trim();
    if (title === related) return body.split('\n').filter(row => !row.startsWith('|') || words(row) > mostInRow);
    return body.includes('\n') || !/^\*\*\d{1,2} \p{L}+ \d{4}[.*]/u.test(body) || words(body) > mostInDecision ? [title] : [];
  });
}

// The address of a heading, as GitHub makes it.
const slug = text => text.replace(/\[([^\]]*)\]\([^)]*\)/g, '$1').toLowerCase().replace(/[^\p{Letter}\p{Number} _-]/gu, '').replaceAll(' ', '-');
const anchors = file => headings(read(file)).map(line => slug(line.replace(/^#+ /, '')));
function brokenLinks(text, page) {
  const links = [...withoutCode(text).matchAll(/\]\(([^)\s]+)\)/g)].map(match => match[1]).filter(link => !/^[a-z]+:/.test(link));
  return links.filter(link => {
    const [path, anchor] = link.split('#'), file = path ? posix.join(posix.dirname(page), path) : page;
    return !exists(file) || anchor && !anchors(file).includes(anchor);
  });
}

const cmake = ['CMakeLists.txt', 'raysynapse/CMakeLists.txt', 'raysynapse/cmake/vulkan.cmake', 'raysynapse/device/CMakeLists.txt', 'raysynapse/device/webgpu/profiles/profiles.cmake']
  .map(read).join('\n');
const targets = new Set([
  ...[...cmake.matchAll(/\badd_(?:executable|library|custom_target)\(([\w-]+)[\s)]/g)].map(match => match[1]),
  ...[...cmake.matchAll(/\b_raysynapse_compare_pipeline\(([\w-]+) /g)].map(match => 'raysynapse-vulkan-' + match[1]),
  ...[...cmake.matchAll(/foreach\(family IN ITEMS ([^)]+)\)/g)].flatMap(match => match[1].trim().split(/\s+/)).map(name => `raysynapse-${name}-schedule-tests`),
]);
const known = name => /^(?:CMAKE_BUILD_TYPE|BUILD_TESTING)$/.test(name) || new RegExp(String.raw`\b(?:option|set)\(${name}\b`).test(cmake);

// What a command names and the repository does not have.
function missing(line) {
  const [program, ...rest] = line.split(/\s+/).filter(word => word !== 'emcmake');
  if (program === 'pnpm') return rest[0] === 'install' || JSON.parse(read('package.json')).scripts[rest[0]] ? [] : [rest[0]];
  if (program === 'make') return new RegExp(`^${rest[0]}:`, 'm').test(read('Makefile')) ? [] : [rest[0]];
  if (program === 'node') return rest.filter(word => word.endsWith('.mjs') && !exists(word));
  if (program === 'ctest') return [];
  if (program !== 'cmake') return [program];
  const after = flag => rest.includes(flag) ? [rest[rest.indexOf(flag) + 1]] : [];
  return [
    ...after('-S').filter(folder => !exists(posix.join(folder, 'CMakeLists.txt'))),
    ...after('--target').filter(target => !targets.has(target)),
    ...rest.flatMap(word => /^-D(\w+)=/.exec(word)?.[1] ?? []).filter(name => !known(name)),
  ];
}
// The commands in a block, and those in a sentence or a table.
const commandsIn = text => [
  ...[...text.matchAll(/^```sh\n([^]*?)^```/gm)].flatMap(match => match[1].split('\n')).map(line => line.replace(/(?:^|\s+)# ?.*$/, '')).filter(Boolean),
  ...[...withoutCode(text).matchAll(/`((?:pnpm|make|node|emcmake|cmake|ctest) [^`]+)`/g)].map(match => match[1]),
];

test('AGENTS.md keeps its outline and stays short', () => {
  assert.deepEqual(headings(agents), outline, 'AGENTS.md has these sections and no other. ' + belongs);
  assert.ok(words(agents) <= guidance['AGENTS.md'], `AGENTS.md has ${words(agents)} words and may have ${guidance['AGENTS.md']}. ${belongs}`);
  assert.deepEqual(surplusRules(agents), [], `"Rules" has at most ${mostRules} rules of one line each. ${belongs}`);
  assert.doesNotMatch(agents, /(?:^|\s)@[\w./]/m, 'AGENTS.md loads no other file. It links them');
  const rules = count => `# RaySynapse\n\n## Rules\n\n${'- A rule.\n'.repeat(count)}\n## Done\n`;
  assert.deepEqual(surplusRules(rules(mostRules)), []);
  assert.deepEqual(surplusRules(rules(mostRules + 1)), ['- A rule.']);
  assert.deepEqual(surplusRules(rules(1).replace('\n\n## Done', '\n  - More of it.\n\n## Done')), ['  - More of it.']);
  assert.notDeepEqual(headings(agents + '\n### More\n'), outline);
});

test('AGENTS.md states what holds, not what happened', () => {
  assert.deepEqual(events(agents), [], 'AGENTS.md has no dates, task IDs, commits, versions of ours or measurements. ' + belongs);
  for (const [line, found] of [
    ['Build 3D games with Node 24 and C++23, on D3D12 too.', []],
    ['Direct3D 12 follows [the rule](ARCHITECTURE.md#arc-05--portable-operations-and-exceptions).', []],
    ['Ask for a project decision.', []],
    ['An owner decision.', ['owner decision']],
    ['Since 20 December 2026.', ['20', '2026.']],
    ['Finish P1.3 first.', ['P1.3']],
    ['Repaired in 82a33265.', ['82a33265.']],
    ['New in v0.1.0-alpha.14.', ['v0.1.0-alpha.14.']],
    ['The pass takes 6.5 ms.', ['6.5']],
  ]) assert.deepEqual(events(line), found, line);
});

test('no other file gives rules to every agent', t => {
  for (const [file, most] of Object.entries(guidance)) assert.ok(words(read(file)) <= most, `${file} has ${words(read(file))} words and may have ${most}`);
  for (const file of Object.keys(guidance).filter(file => file.endsWith('CLAUDE.md'))) assert.equal(read(file).trim(), '@AGENTS.md', file);
  assert.deepEqual(['GEMINI.md', 'raysynapse/AGENTS.override.md', '.claude/rules/style.md', '.cursor/rules/style.mdc', '.github/copilot-instructions.md', 'docs/agents.md', 'docs/agent-json.md']
    .filter(file => !loaded(file)), ['docs/agents.md', 'docs/agent-json.md']);
  let files;
  try {
    files = execFileSync('git', ['ls-files', '-z'], { cwd: root, encoding: 'utf8', maxBuffer: 1 << 26 }).split('\0').filter(Boolean);
  } catch {
    return t.skip('This copy of the source has no Git history');
  }
  assert.ok(files.length > 100);
  assert.deepEqual(files.filter(loaded).sort(), Object.keys(guidance).sort(), 'Agents load these files by themselves. ' + belongs);
});

test('a project decision is one short paragraph', () => {
  assert.ok(decisions.includes(`\n## ${related}\n`));
  assert.deepEqual(longDecisions(decisions), [], `A decision is one paragraph of at most ${mostInDecision} words that starts with its date. The rules that follow from it belong to the page that owns them`);
  const entry = text => `# Project decisions\n\n## One way\n\n${text}\n`;
  assert.deepEqual(longDecisions(entry('**1 January 2027.** There is one way.')), []);
  for (const text of ['There is one way.', '**1 January 2027.** There is one way.\n\n**2 January 2027.** There are two.', '**1 January 2027.** ' + 'word '.repeat(mostInDecision)])
    assert.deepEqual(longDecisions(entry(text)), ['One way'], text.slice(0, 80));
});

test('the links of AGENTS.md lead to a page and a section', () => {
  assert.ok((agents.match(/\]\(/g) ?? []).length > 8);
  assert.deepEqual(brokenLinks(agents, 'AGENTS.md'), []);
  assert.deepEqual(brokenLinks('[a](nowhere.md) [b](ARCHITECTURE.md#gone) [c](ARCHITECTURE.md#find-a-fault)', 'AGENTS.md'), ['nowhere.md', 'ARCHITECTURE.md#gone']);
});

test('the commands of AGENTS.md exist, and the page that explains them has the same', () => {
  const commands = commandsIn(agents);
  for (const line of ['pnpm lint', 'make check', 'make portable']) assert.ok(commands.includes(line), line);
  assert.deepEqual(commandsIn('Run `make gone`.\n\n```sh\npnpm lint # Quick\n```\n'), ['pnpm lint', 'make gone']);
  assert.deepEqual(commands.flatMap(missing), []);
  const pages = ['CONTRIBUTING.md', 'ARCHITECTURE.md'].map(read).join('\n');
  assert.deepEqual(commands.filter(line => !pages.includes(line)), []);
  for (const [line, name] of [['pnpm gone', 'gone'], ['make gone', 'gone'], ['node --test tools/gone.test.mjs', 'tools/gone.test.mjs'], ['cmake -S gone -B out/x', 'gone'],
    ['cmake --build out/x --target raysynapse-gone', 'raysynapse-gone'], ['emcmake cmake -S raysynapse -B out/x -DRAYSYNAPSE_GONE=ON', 'RAYSYNAPSE_GONE'], ['gone', 'gone']])
    assert.deepEqual(missing(line), [name], line);
});

test('the files and tasks that AGENTS.md names in its text exist', () => {
  const prose = withoutCode(agents);
  const files = [...prose.matchAll(/`([\w./-]+\/[\w.-]+\.\w+|[\w./-]+\/)`/g)].map(match => match[1]);
  assert.ok(files.length > 2);
  assert.deepEqual(files.filter(file => file !== 'out/' && !exists(file)), []);
  assert.match(prose, /`\.\/dev list` \(`dev\.cmd list` on Windows\)/);
  assert.ok(exists('dev') && exists('dev.cmd') && /const COMMANDS = \[[^\]]*"list"/.test(read('tools/dev.mjs')));
});
