// SPDX-License-Identifier: MIT
// Capture through the public commands. Never reuse a directory containing a previous take.
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import assert from 'node:assert/strict';

const [project, destination, ...requested] = process.argv.slice(2);
const out = resolve(destination);
mkdirSync(out);
const views = ['ridge','doorway','armillary','basalt','keeper'];
const results = [];
function dev(label,...args) {
  const cmd = ['dev.mjs',...args,'--json'];
  const run = spawnSync(process.execPath,cmd,{cwd:resolve(project),encoding:'utf8',timeout:780000,maxBuffer:64000000});
  writeFileSync(join(out,label+'.log'),cmd.join(' ')+'\n'+run.stderr);
  writeFileSync(join(out,label+'.json'),run.stdout);
  if (!run.stdout) throw run.error || Error(label+' did not produce JSON');
  const data = JSON.parse(run.stdout);
  if (args[0]!=='compare') assert(data.ok,label+' '+JSON.stringify(data.problems).slice(0,700));
  return data;
}
// Report the entire fixed view, including any characters still walking through it.
function jitter(files) {
  const imgs=files.map(f=>PNG.sync.read(readFileSync(f)));
  const {width:w,height:h}=imgs[0];
  let max=0,over=0,sum=0,n=0;
  for(let p=0;p<w*h*4;p++) {
    if(p%4===3)continue;
    let a=0,b=0;
    for(const im of imgs) {
      const v=im.data[p];
      a+=v;b+=v*v;
    }
    const sd=Math.sqrt(Math.max(0,b/imgs.length-(a/imgs.length)**2));
    max=Math.max(max,sd);
    if(sd>1)over++;
    sum+=sd*sd;n++;
  }
  return {rms:Math.sqrt(sum/n),max,over,n};
}
for(const tier of (requested.length?requested:['high','medium','low'])) {
  const steps=[{wait:true,frames:90},{shot:'entry'}];
  for(const name of views) {
    steps.push({press:'c'},{wait:true,frames:tier==='high'?255:135},{shot:name});
    if(tier==='high')for(let k=1;k<12;k++)steps.push({wait:true,frames:1},{shot:name+'-'+k});
  }
  const input=join(out,tier+'.input.json');
  writeFileSync(input,JSON.stringify({fps:60,steps}));
  for(const api of ['windows','web']) {
    const id=tier+'-'+api;
    dev(id,'shot','--'+api,'--quality',tier,'--input',input,'--out',join(out,id),'--timeout','720');
    console.log(id,'finished');
  }
  for(const name of ['entry',...views]) {
    const files=['windows','web'].map(t=>join(out,tier+'-'+t,name+'.png'));
    const record=dev(tier+'-'+name,'compare',...files,'--threshold','2','--max-percent','0.5',
                     '--out',join(out,tier+'-'+name+'.png'));
    const row={tier,name,passed:record.ok,comparison:record.comparison??record};
    if(tier==='high'&&name!=='entry')
      row.temporal=files.map(f=>jitter(Array.from({length:12},(_,i)=>i?f.replace('.png','-'+i+'.png'):f)));
    console.log(JSON.stringify(row));
    results.push(row);
    writeFileSync(join(out,'results.json'),JSON.stringify(results,null,2));
  }
}
if(!results.every(x=>x.passed))process.exitCode=1;
