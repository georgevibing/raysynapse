// SPDX-License-Identifier: MIT
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { receivers, trace } from './indirect-reference.mjs';

const width = 257, height = 145;
export async function capture(serve, player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
    await open(page, '?indirect');
    console.log('indirect', JSON.stringify(await page.evaluate(() => window.ready)));
    const names = await page.evaluate(() => window.indirectNames());
    for (const [i, name] of names.entries()) {
      await page.evaluate((id) => window.draw(id), i);
      writeFileSync(join(out, name + '.png'), await page.locator('#view').screenshot());
    }
    const errors = await page.evaluate(() => window.errors);
    if (errors.length) throw Error(errors.join('\n'));
    console.log(names.length, 'shots, 0 validation errors');
  } finally { await close(); }
}

const norm = (v) => Math.hypot(...v);
const difference = (a,b) => norm(a.map((x,i) => x-b[i]));
const chroma = (a) => a.map(x => x/a.reduce((s,v) => s+v,0));
const code = new DataView(new ArrayBuffer(4));
function decode(image, offset) {
  code.setUint32(0, (image[offset]<<24) | (image[offset+1]<<16) | (image[offset+2]<<8));
  const result = code.getFloat32(0);
  if (!Number.isFinite(result) || result < 0) throw Error('bad exposed readback');
  return result;
}
const index = (x,y) => 4*(x+y*width);

export function check(out) {
  const cache = new Map(), failures = [];
  function image(name) {
    if (!cache.has(name)) {
      const png = PNG.sync.read(readFileSync(join(out,name+'.png')));
      if (png.width !== width || png.height !== height) throw Error(name+' dimensions');
      cache.set(name,png.data);
    }
    return cache.get(name);
  }
  function test(label, value, limit, control) {
    const ok = Number.isFinite(value) && value <= limit && Number.isFinite(control) && control > limit;
    console.log(ok ? 'ok' : 'FAIL', label, value, 'limit', limit, 'negative', control);
    if (!ok) failures.push(label);
  }
  function estimate(f, name=f, sealed=false, base=f+'-off') {
    const samples = receivers(f,sealed);
    return [0,1,2].map(c => {
      const a = image(name+c), b = image(base+c);
      let sum = 0;
      for (const {x,y} of samples) {
        const i = index(x,y);
        sum += decode(a,i)-decode(b,i);
      }
      return Math.PI*sum/samples.length;
    });
  }
  for (const f of ['sun','spot','point','panel','rooms']) {
    const ref = trace(f,128), coarse = trace(f,64), result = estimate(f);
    console.log(f,'reference',ref,'measured',result);
    const error = a => difference(a,ref)/norm(ref);
    const missing = estimate(f,f+'-off');
    test(f+' convergence',error(coarse),.01,error(missing));
    test(f+' energy',error(result),f === 'sun' ? .30 : .40,error(missing));
    if (f === 'sun')
      test('chromaticity',difference(chroma(result),chroma(ref)),.03,difference(chroma(result.toReversed()),chroma(ref)));
    if (f === 'panel') test('4x',error(estimate(f,'four')),.4,error(missing));
  }
  const ratio = (name, base) => norm(estimate('rooms',name,true,base))/norm(estimate('rooms',name,false,base));
  test('sealed reference',norm(trace('rooms',128,true)),0,norm(trace('rooms',128)));
  test('leak',ratio('rooms'),.02,ratio('opening'));
  console.log('legacy leak',ratio('legacy','legacy-off'),'lit',estimate('rooms','legacy',false,'legacy-off'));
  const series = Array.from({length:126},(_,k)=>image('move'+k)), fresh = image('fresh');
  let worst = 0, trail = 0, stuck = 0;
  for (let i = 0; i < fresh.length; i++) {
    if (i%4 === 3) continue;
    let sum = 0, sum2 = 0;
    for (let k=30;k<120;k++) {
      const v = series[k][i];
      sum += v;
      sum2 += v*v;
    }
    worst = Math.max(worst,Math.sqrt(Math.max(0,sum2/90-(sum/90)**2)));
    trail = Math.max(trail,Math.abs(series[125][i]-fresh[i]));
    stuck = Math.max(stuck,Math.abs(series[119][i]-fresh[i]));
  }
  test('static sigma',worst,1.5,stuck/2); // Alternating lit and unlit frames.
  test('trail',trail,3,stuck);
  const center = index(128,72);
  let step = 0;
  for (let k=1;k<=36;k++)
    for (let c=0;c<3;c++)
      step = Math.max(step,Math.abs(image('turn'+k)[center+c]-image('turn'+(k-1))[center+c]));
  test('offscreen step',step,4,Math.abs(image('turn36')[center]-image('turnOff')[center]));
  const peak = (a,b) => a.reduce((m,x,i) => Math.max(m,Math.abs(x-b[i])),0);
  test('target',peak(image('alone'),image('interleaved')),0,peak(image('alone'),image('other')));
  // Compare fractional reductions on the same white floor with either ambient or bounce.
  let mismatch = 0, omitted = 0;
  for (let y=56;y<90;y++) for (let x=96;x<=160;x++) {
    const i = index(x,y);
    const strength = decode(image('bare'),i);
    if (strength < .01) continue;
    const visibility = decode(image('ambientAo'),i)/decode(image('ambient'),i);
    mismatch = Math.max(mismatch,Math.abs(visibility-decode(image('ao'),i)/strength));
    omitted = Math.max(omitted,Math.abs(visibility-1));
  }
  test('single AO factor',mismatch,.005,omitted);
  // The same white floor and sunlit red wall. Look below the wall, after a fresh cut
  // and seven history frames. Each effect must still add light with the other enabled.
  for (const samples of [1,4]) {
    const red = [0,1,2,3,4,5].map(mask => {
      const shot = image('gloss'+samples+'-'+mask);
      let sum = 0;
      for (let y=68;y<=76;y++)
        for (let x=120;x<=136;x++) sum += shot[index(x,y)];
      return sum/(9*17);
    });
    console.log(samples+'x floor red (neither, bounce, reflection, both, no proxy, cold)',red);
    for (const [effect,bit,minimum] of [['bounce',1,30],['reflection',2,1]]) {
      const other = 3-bit;
      const gain = Math.min(red[bit]-red[0],red[3]-red[other]);
      // Same two strengths. Removing the proxy loses diffuse, cutting history loses specular.
      const missing = red[bit === 1 ? 4 : 5]-red[other];
      test(samples+'x '+effect+' deficit',minimum-gain,0,minimum-missing);
    }
  }
  if (failures.length) throw Error('indirect: '+failures.join(', '));
}
