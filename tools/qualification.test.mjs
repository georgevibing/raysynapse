// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import {execFileSync, spawnSync} from 'node:child_process';
import {hash} from 'node:crypto';
import {mkdtempDisposableSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import test from 'node:test';
import {verify} from './qualification.mjs';

const base = '1'.repeat(40), candidate = '4'.repeat(40), adapter = 'NVIDIA GeForce RTX 4090';
const sha256 = value => hash('sha256', value);
const input = sha256('scene');
const site = {path:'raysynapse/old.cpp', text:'copies.submitted(ticket);'};
const code = 'void finish() {\n  ' + site.text + '\n}\n';
const at = seconds => new Date(Date.UTC(2026, 0, 1, 0, 0, seconds)).toISOString();

function fixture(t, history = [base, '2'.repeat(40), '3'.repeat(40), candidate]) {
  const [original, mixed, removed, accepted] = history;
  const temp = mkdtempDisposableSync(join(tmpdir(), 'qualification-'));
  t.after(() => temp.remove());
  // The old file per revision. It loses the text on removal and is deleted later.
  const old = {[original]:code, [mixed]:code, [removed + '^']:code, [removed]:'void finish();\n'};
  const file = name => join(temp.path, name);
  function save(path, data) {
    const bytes = JSON.stringify(data);
    writeFileSync(file(path), bytes);
    return {path, sha256: sha256(bytes)};
  }
  const route = {configuration:'HD', workload:'walk', backend:'vulkan', control:'on',
    kind:'final', input, adapter, requested:'layers', active:'layers'};
  const cases = [
    {...route, id:'native', review:true, artifacts:['clip'], limits:{error:{min:0,max:1}}},
    {...route, id:'fallback', backend:'webgpu', requested:'queries', active:'pages', sequence:['off','pages']},
    {...route, id:'ray', backend:'webgpu', requested:'queries', active:'queries',
      exclusion:{rule:'Browser lacks ray queries',controls:['fallback']}},
    ...['baseline','candidate'].map(control => ({...route, id:control, backend:'d3d12', control, timing:'pair'})),
    {...route, id:'mixed', kind:'transition'},
    {...route, id:'exercise', kind:'exercise'}
  ];
  const matrix = {version:1, base:original, cases};
  const digest = save('matrix.json', matrix).sha256;
  const records = [];
  for (const cell of cases.filter(c => !c.exclusion)) {
    const {id,backend,configuration,workload,requested,active,control,kind} = cell;
    for (let trial = 1; trial <= (cell.timing ? 3 : 1); ++trial) {
      const sha = kind === 'transition' ? mixed : control === 'baseline' ? original : accepted;
      const row = {id, trial, backend, configuration, workload, requested, active, control, input,
        adapter, sha, status:'passed', at:at(trial * 2 + Number(control === 'candidate')),
        command:'run', operator:'operator', build:sha256('build'), script:sha256('runner')};
      const name = id + trial;
      const artifacts = {};
      if (cell.review) artifacts.clip = save('clip', name);
      if (kind === 'transition')
        artifacts.deletion = save('deletion', {id, sha, candidate:accepted, removed, absent:true, command:'check',
          sites:[site]});
      if (kind === 'exercise') artifacts.patch = save('patch', name);
      const raw = {...row, sequence:cell.sequence, software:false, metrics:{error:0}, reason:'capability',
        isolated:true, unchanged:true, base:accepted, patch:artifacts.patch?.sha256,
        edges:['old-to-new', 'new-to-old'].map(direction => ({direction, ...site}))};
      if (cell.timing) Object.assign(raw, {warmup:60, cpuMs:Array(360).fill(4), gpuMs:Array(360).fill(16.67),
        payloadBytes:1000});
      artifacts.raw = save(name + '.json', raw);
      if (kind !== 'final' || cell.review)
        artifacts.review = save(name + '.review', {id, trial, sha, candidate:accepted, raw:artifacts.raw.sha256,
          hashes:Object.fromEntries(Object.entries(artifacts).map(([k,v])=>[k,v.sha256])),
          reviewer:'peer', at:at(30), verdict:'passed', open:0});
      records.push({...row, artifacts});
    }
  }
  const results = {version:1, candidate:accepted, records};
  const edit = (id, name, change, trial = 1) => {
    const {artifacts} = records.find(r=>r.id===id && r.trial===trial);
    const {path} = artifacts[name];
    const doc = JSON.parse(readFileSync(file(path)));
    change(doc);
    artifacts[name] = save(path, doc);
    // Review the edit too, so a stale review cannot hide a missing check.
    if (name !== 'review' && artifacts.review) edit(id, 'review', review => {
      review.hashes[name] = artifacts[name].sha256;
      review.raw = artifacts.raw.sha256;
    }, trial);
  };
  const run = () => {
    save('matrix.json', matrix);
    save('results.json', results);
    return verify(file('matrix.json'), file('results.json'), {candidate:accepted, digest,
      ancestor:(a,b) => a <= b, source:(revision, path) => path === site.path ? old[revision] ?? null : null});
  };
  return {file,save,digest,run,matrix,results,records,edit,old};
}

test('complete hardware, transition and independent exercise evidence passes', async t => {
  const {run} = fixture(t);
  assert.equal((await run()).trials, 10);
});

test('rejects gaps, stale records and unsupported substitutions', async t => {
  const {run, records, results} = fixture(t);
  const [native, web, baseline] = records;
  for (const broken of [[native], records.filter(r=>r!==web), [...records, baseline]]) {
    results.records = broken;
    await assert.rejects(run);
  }
  results.records = records;
  for (const [row, changes] of [[native,{sha:base}], [web,{input:sha256('edited')}],
    [web,{adapter:'Software'}], [web,{active:'queries'}], [native,{status:'pending'}],
    [native,{backend:'other'}], [baseline,{trial:4}], [native,{trial:0}]]) {
    const original = {...row};
    Object.assign(row, changes);
    await assert.rejects(run);
    Object.assign(row, original);
  }
});

test('shortening both lists cannot replace the independent pin', async t => {
  const {matrix, results, run} = fixture(t);
  matrix.cases.shift();
  results.records.shift();
  await assert.rejects(run,/digest/);
});

test('a revised matrix still needs both timing controls and a real fallback', async t => {
  const {matrix, file, save} = fixture(t);
  const validate = () => verify(file('matrix.json'), null,
    {matrixOnly:true, digest:save('matrix.json', matrix).sha256});
  const excluded = matrix.cases[2];
  excluded.exclusion.controls = ['fallback', excluded.id];
  await assert.rejects(validate, /fallback/);
  excluded.exclusion.controls = ['fallback', 'missing-refusal'];
  await assert.rejects(validate, /missing-refusal/);
  excluded.exclusion.controls = ['fallback'];
  const fallback = matrix.cases[1];
  for (const [field, value] of Object.entries({
    active:'queries', requested:'unrelated', configuration:'SD', input:sha256('other'), adapter:'other'
  })) {
    const saved = fallback[field];
    fallback[field] = value;
    if (field === 'active') fallback.sequence[1] = value;
    await assert.rejects(validate, /fallback/);
    fallback[field] = saved;
    if (field === 'active') fallback.sequence[1] = saved;
  }
  await validate();
  for (const field of ['requested', 'active']) {
    matrix.cases[3][field] = 'compact';
    await assert.rejects(validate, new RegExp('mismatched ' + field));
    matrix.cases[3][field] = 'layers';
  }
  matrix.cases[3].adapter = 'unknown';
  await assert.rejects(validate, /adapter/);
  matrix.cases[3].adapter = adapter;
  matrix.cases.splice(3, 1);
  await assert.rejects(validate, /both timing controls/);
});

test('pinned per-case limits apply to observations, missing metrics fail', async t => {
  const {run,edit} = fixture(t);
  for (const metrics of [{error:-1}, {error:1.01}, {}, {error:'0.3'}]) {
    edit('native','raw', raw => { raw.metrics = metrics; });
    await assert.rejects(run,/error must satisfy/);
  }
});

test('CLI validates a pinned matrix in isolation and never infers its digest', t => {
  const {file,digest} = fixture(t);
  const cli = (...args) => spawnSync(process.execPath, [join(import.meta.dirname,'qualification.mjs'),
    file('matrix.json'), '--matrix-only', '--json', ...args], {encoding:'utf8'});
  const valid = cli('--digest',digest);
  assert.equal(valid.status,0,valid.stderr);
  assert.equal(JSON.parse(valid.stdout).cases,7);
  assert.notEqual(cli().status,0);
  assert.notEqual(cli('--digest',input).status,0);
});

test('two slower pairs outside the baseline spread fail even inside the absolute budget', async t => {
  const {run,edit} = fixture(t);
  for (const trial of [1,2,3])
    edit('baseline','raw', raw => { raw.cpuMs.fill(1); }, trial);
  edit('candidate','raw', raw => { raw.cpuMs.fill(1); }, 3);
  await assert.rejects(run, /repeated cpuP95 regression/);
  edit('candidate','raw', raw => { raw.cpuMs.fill(1); }, 2);
  await run();
});

test('one missed timing bound or one short trial fails the whole result', async t => {
  const {run,edit,records} = fixture(t);
  for (const [field, value] of [
    ['cpuMs', Array(360).fill(4.001)], ['cpuMs', Array(360).fill(4).fill(8.001, 356)],
    ['gpuMs', Array(360).fill(16.671)], ['gpuMs', Array(360).fill(15).fill(20, 356)],
    ['gpuMs', Array(359).fill(12)], ['gpuMs', Array(360).fill(null)],
    ['warmup', 59], ['payloadBytes', 2 ** 30], ['software', true]
  ]) {
    let before;
    edit('candidate','raw', raw => { before = raw[field]; raw[field] = value; });
    await assert.rejects(run,/candidate trial 1/);
    edit('candidate','raw', raw => { raw[field] = before; });
  }
  edit('candidate','raw', raw => {raw.at = at(12);});
  const row = records.find(r => r.id === 'candidate');
  row.at = at(12);
  await assert.rejects(run,/alternating/);
});

for (const [id, file, changes, message] of [
  ['native','review',{at:at(1)},/review/],
  ['native','review',{reviewer:'Operator'},/review/],
  ['native','review',{open:1},/review/],
  ['native','review',{raw:input},/review/],
  ['native','review',{candidate:base},/review/],
  ['mixed','deletion',{removed:base},/lineage/],
  ['mixed','deletion',{absent:false},/lineage/],
  ['exercise','raw',{base},/exercise/],
  ['exercise','raw',{isolated:false},/exercise/],
  ['fallback','raw',{sequence:['pages']},/recovery sequence/],
  ['fallback','raw',{reason:''},/fallback reason/]
]) {
  test('rejects ' + id + ' ' + file + ' with ' + JSON.stringify(changes), async t => {
    const {run, edit} = fixture(t);
    edit(id,file, doc => Object.assign(doc,changes));
    await assert.rejects(run,message);
  });
}

const mixed = '2'.repeat(40), removed = '3'.repeat(40);
for (const [name, revision, content] of [
  ['an unrelated cleanup commit', removed, code],
  ['text restored on the candidate', candidate, code],
  ['text never present at the tested revision', mixed, 'void finish();\n'],
  ['a file missing at the tested revision', mixed, null],
  ['text already gone before the removal', removed + '^', null]
]) {
  test('rejects ' + name + ' as deletion proof', async t => {
    const {run, old} = fixture(t);
    old[revision] = content;
    await assert.rejects(run, error => error.message.includes(site.path + ' at ' + revision));
  });
}

test('rejects the base as a mixed revision', async t => {
  const {run} = fixture(t, [base, base, removed, candidate]);
  await assert.rejects(run,/mixed trial 1: .*after the base/);
});

test('deletion proof names exact text in repository files', async t => {
  const {run, edit} = fixture(t);
  const {path, text} = site;
  for (const sites of [undefined, [], {...site}, [null], [{path}], [{text}], [site, {path, text:' \n'.repeat(20)}],
    [{path, text:'}'}], [{path, text:'}        // end'}], ...['../old.cpp', 'raysynapse/../raysynapse/old.cpp', './raysynapse/old.cpp',
      '/raysynapse/old.cpp', 'raysynapse//old.cpp', 'raysynapse/', 'raysynapse\\old.cpp',
      import.meta.dirname.replaceAll('\\', '/')].map(path => [{path, text}])]) {
    edit('mixed','deletion', proof => { proof.sites = sites; });
    await assert.rejects(run,/at least one removed site|removed site needs/, JSON.stringify(sites));
  }
});

test('a transition crosses its removed sites in both directions', async t => {
  const {run, edit} = fixture(t);
  const [forward, back] = ['old-to-new', 'new-to-old'].map(direction => ({direction, ...site}));
  for (const [edges, message] of [
    [undefined, /both directions/], [[], /both directions/], [[forward], /both directions/],
    [[back, back], /both directions/], [[forward, {...back, direction:'old-to-old'}], /both directions/],
    [[forward, {...back, text:'copies.finished(ticket);'}], /unknown removed site/],
    [[{...forward, path:'raysynapse/new.cpp'}, back], /unknown removed site/],
    [[forward, back, {...site, direction:'old-to-old'}], /unknown removed site/],
    [[forward, back, null], /unknown removed site/]
  ]) {
    edit('mixed','raw', raw => { raw.edges = edges; });
    await assert.rejects(run, message, JSON.stringify(edges));
  }
});

test('required artifacts are present, hashed, and reviewed together', async t => {
  const {run, records, save} = fixture(t);
  const {artifacts} = records[0], {review, clip} = artifacts;
  delete artifacts.review;
  await assert.rejects(run,/missing artifact review/);
  artifacts.review = review;
  artifacts.clip = {...clip,path:'missing'};
  await assert.rejects(run,/ENOENT/);
  artifacts.clip = clip;
  const replacement = save(clip.path, 'new');
  await assert.rejects(run,/changed artifact clip/);
  artifacts.clip = replacement;
  await assert.rejects(run,/review/);
});

test('CLI checks transition and removal commits in Git order', t => {
  const temp = mkdtempDisposableSync(join(tmpdir(), 'qualification-git-'));
  t.after(() => temp.remove());
  const env = {...process.env};
  for (const name of Object.keys(env)) if (/^GIT_/i.test(name)) delete env[name];
  const options = {cwd:temp.path, env, encoding:'utf8', input:''};
  const feed = (input, ...args) => execFileSync('git', ['-c','user.name=Test','-c','user.email=test@example.org',
    '-c','commit.gpgsign=false',...args], {...options, input}).trim();
  const git = (...args) => feed('', ...args);
  git('init','--quiet','--object-format=sha1');
  const blob = content => feed(content,'hash-object','-w','--stdin');
  const tree = id => feed('040000 tree ' + feed('100644 blob ' + id + '\told.cpp\n','mktree') + '\traysynapse\n','mktree');
  const stub = blob('void finish();\n');
  const without = tree(stub), full = tree(blob(code));
  // The text goes first, then the file. The mixed revision is not the parent of the removal.
  const chain = [];
  for (const [i, files] of [full, full, full, without, git('mktree')].entries())
    chain.push(git('commit-tree',files,'-m','test ' + i,...(i ? ['-p',chain[i-1]] : [])));
  const [original, between, , gone, accepted] = chain;
  const {file,digest,results,save,edit} = fixture(t,[original, between, gone, accepted]);
  const cli = () => {
    save('results.json',results);
    return spawnSync(process.execPath, [join(import.meta.dirname,'qualification.mjs'),
      file('matrix.json'), file('results.json'), '--digest',digest, '--candidate',accepted], options);
  };
  const good = cli();
  assert.equal(good.status,0,good.stderr);
  const remove = commit => edit('mixed','deletion', proof => { proof.removed = commit; });
  remove(git('commit-tree',without,'-p',between,'-m','unmerged'));
  assert.match(cli().stderr,/lineage/);
  remove(chain[2]);
  assert.match(cli().stderr,new RegExp('old.cpp at ' + chain[2]));
  // An unreadable object is an error. It never counts as a deleted file.
  remove(gone);
  rmSync(join(temp.path,'.git','objects',stub.slice(0,2),stub.slice(2)),{force:true});
  assert.match(cli().stderr,/cannot read/);
});
