// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, statSync } from 'node:fs';
import { posix as path } from 'node:path';
import { Marked } from 'marked';
import { pages } from '../website/docs.mjs';
import { featureMatrix, update } from './features.mjs';
import { rules, pipeline } from './raster-options.mjs';

const read = f => readFileSync(f, 'utf8').replaceAll('\r\n','\n');
const parser = new Marked();
const slug = text => text.toLowerCase().replace(/<[^>]+>/g, '').replace(/[^\p{Letter}\p{Number} _-]/gu, '').replaceAll(' ', '-');
function contents(md) {
  const anchors = new Set(), urls = [];
  parser.walkTokens(parser.lexer(md), token => {
    if (token.type === 'heading') {
      const label = parser.parseInline(token.text).replace(/<[^>]+>/g,'').replace(/&amp;/g,'&').replaceAll('&#39;',"'");
      const base = slug(label);
      let unique = base;
      for (let n=1; anchors.has(unique); ++n) unique = base+'-'+n;
      anchors.add(unique);
    }
    if (token.type === 'link' || token.type === 'image') urls.push(token.href);
    if (token.type === 'html') {
      for (const [,id] of token.text.matchAll(/\b(?:id|name)="([^"]+)"/g)) anchors.add(id);
      for (const [,href] of token.text.matchAll(/\b(?:href|src)="([^"]+)"/g)) urls.push(href);
    }
  });
  return {anchors, urls};
}
function issues(files) {
  const result=[];
  for(const [f,{urls}] of files) for (const url of urls) {
    if(!url || /^(?:[a-z]+:|\/\/)/i.test(url)) continue;
    const [where, anchor] = url.split('#');
    let target = where ? path.join(path.dirname(f),decodeURIComponent(where.split('?')[0])) : f;
    if (!files.has(target) && !existsSync(target)) { result.push(f+' → '+url); continue; }
    if (!files.has(target) && statSync(target).isDirectory()) target = path.join(target,'README.md');
    if (anchor && files.has(target) && !files.get(target).anchors.has(decodeURIComponent(anchor))) result.push(f+' → '+url);
  }
  return result;
}
test('all tracked Markdown links and section anchors resolve, including moved notes', () => {
  const paths=execFileSync('git',['ls-files','-z','*.md'],{encoding:'utf8'}).split('\0').filter(Boolean);
  assert(paths.length>100);
  const files=new Map(paths.map(f=>[f,contents(read(f))]));
  assert.deepEqual(issues(files),[]);
  assert.equal(issues(new Map([['bad.md',contents('[bad](#gone) [absent](missing-page.md)')]])).length,2);
});
test('preserve the site addresses of moved pages', () => {
  const moved = { 'phase-review':'phase-review', 'last-coal-plan':'fire-research', 'quality-plan':'quality-plan',
    'viewer-review':'review', 'finish-oracle':'finish-oracle', 'motion-review':'motion-review',
    'import-report':'import', 'lens-reference':'lens-reference' };
  const routes=new Map(pages.map(([group,id,,f])=>[f,[group,id]]));
  for (const [file,id] of Object.entries(moved))
    assert.deepEqual(routes.get('docs/engineering/'+file+'.md'),['Engineering record',id]);
  assert.equal(new Set(pages.map(p=>p[1])).size,pages.length);
  assert(read('website/static/docs.mjs').includes("location.replace('tour/' + location.hash)"));
});
const guides = 'ambient-occlusion animation-graph cameras controls culling display draw-tools drawing exposure finish fog forward frame-stats fx-events fx-runtime fx game-optics gameplay hdr-display indirect-light levels lighting-motion loading local-probes lod many-lights meridian meshes night-shift optics particle-batch paths pipeline-cache playback primitives reach reflections shaders skin-ranges skinning stage-recovery stage streaming sun-shadows terrain text trails weather'.split(' ');
function checkGuide(s) {
  for(const name of ['Cost','Limits']) assert.equal(s.split('\n## '+name+'\n').length,2,name);
  assert.match(s,/\[Compiled example\]\([^)]+\)/);
  assert.equal(s.split('[How this was measured]').length,2);
  const md = s.split('\n## Limits\n')[0].replace(/^```[^]*?^```/gm,'').replace(/\]\([^)]+\)/g,']').replace(/`[^`\n]+`/g,'');
  assert.doesNotMatch(md,/\b(review|round|parked)\b|\b20\d\d-\d\d-\d\d|\d+ \w+ 20\d\d ·/i);
  for (const tok of parser.lexer(s)) if (tok.type === 'table' && /(?:\bms\b|p99|frames per second)/i.test(tok.header.map(h=>h.text).join(' ')))
    assert(tok.rows.length<=6,'Move the timing table to engineering');
}
test('task guides expose cost, limits, compiled code and measurement context', () => {
  for (const name of guides) {
    try { checkGuide(read('docs/'+name+'.md')); }
    catch (e) { throw Error(name+' '+e.message.slice(0,200)); }
  }
  const clean=read('docs/meridian.md');
  for(const bad of ['Review round 3','2026-01-01','parked','| ms |\n|---|\n'+'| 1 |\n'.repeat(7)])
    assert.throws(()=>checkGuide(bad+'\n\n'+clean));
  assert.throws(()=>checkGuide(clean.replace('## Limits','## Other')));
});
test('the feature matrix accounts for every switch and the actual starter tiers', () => {
  const { current, expected } = update();
  assert.equal(current,expected);
  assert.throws(()=>featureMatrix(rules+'\nRS_OPTION(Pipeline, mystery, false, "unknown")\n'),/Missing feature row/);
  assert.throws(()=>featureMatrix(rules,pipeline.replace('struct Quality {','struct Quality {\n    bool mystery = false;')),/Missing option/);
  assert.throws(()=>featureMatrix(rules,pipeline,read('examples/starter/template/raster.hpp').replace('1024, 80','1024, 81')),/tiers changed/);
  const choose=read('docs/choose.md');
  for (const name of ['fog','ambient-occlusion','reflections','indirect-light','meshes','terrain','shaders']) {
    const top=read('docs/'+name+'.md').split('\n\n')[1];
    assert(top.includes('raster.hpp') && choose.includes(top),name);
  }
});
test('every opt-in links to activation instructions shared with the settings guide', () => {
  const choose = read('docs/choose.md');
  const pages = new Set();
  for (const row of read('docs/features.md').split('\n')) {
    if (!row.includes('| Opt-in |')) continue;
    const guide = row.match(/\]\(([-a-z]+\.md)(?:#[^)]*)?\)/)?.[1];
    assert(guide, row);
    pages.add(guide);
    const intro = read('docs/' + guide).split('\n## ')[0].split('\n\n');
    assert(intro[1].includes('raster.hpp') && choose.includes(intro[1]), guide);
    assert(intro.some(p => p.startsWith('Medium and High already give you sun cascades')), guide);
  }
  assert(pages.size >= 14);
  for (const [guide, key] of [['meshes', 'q.materialMaps'], ['game-api', 'q.sceneSamples']]) {
    const paragraph = read('docs/' + guide + '.md').split('\n\n').find(p => p.includes(key));
    assert(paragraph && choose.includes(paragraph), guide);
  }
});
test('the engineering record keeps its trial entries', () => {
  const count = text => (text.match(/^## /gm)||[]).length;
  assert(count(read('docs/progress.md'))>=107);
  assert.equal(count(read('docs/engineering/measurements.md')),27);
});
