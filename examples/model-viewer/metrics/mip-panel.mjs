import { NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';
import { writeFileSync, readFileSync, mkdirSync } from 'node:fs';
import { join } from 'node:path';
import assert from 'node:assert/strict';
import { makePanel } from '../light-panel.mjs';
import { compileScene } from '../../../raysynapse/assets/gltf.mjs';

// Repeat one non-square map across equal-width tiles. An independent pinhole
// calculation uses the physical tile width and camera, never GPU derivatives.
const cycles = [0.125, 1, 4, 16, 64, 256, 16, null];
const poses = [1, .5, .25, .5, 1].map((zoom, tick) => ({ tick, yaw: 0, pitch: 0, zoom, light: .62, cut: true }));
async function build(dir) {
  mkdirSync(dir);
  const io = new NodeIO();
  const data = Uint8Array.from(cycles.flatMap((_, i) => [i+1, 0, 0, 255]));
  const doc = await io.readBinary((await makePanel({ width: cycles.length, height: 1, data })).bytes);
  const root = doc.getRoot();
  const png = new PNG({ width: 256, height: 128 });
  png.data.fill(255);
  const ink = doc.createTexture().setMimeType('image/png').setImage(PNG.sync.write(png));
  for (const [i, prim] of root.listMeshes()[0].listPrimitives().entries()) {
    const mat = prim.getMaterial().setEmissiveFactor([0,0,0]).setBaseColorFactor([1,1,1,1]);
    if (cycles[i] === null) continue;
    mat.setBaseColorTexture(ink);
    if (i === 6) mat.setAlphaMode('MASK').setAlphaCutoff(.5);
    const pos = prim.getAttribute('POSITION');
    const uv = new Float32Array(pos.getCount()*2);
    for (let j = 0; j < pos.getCount(); ++j) {
      const [x,y] = pos.getElement(j, []);
      uv.set([x*cycles.length*cycles[i], y*cycles.length*cycles[i]], j*2);
    }
    prim.setAttribute('TEXCOORD_0', doc.createAccessor().setBuffer(root.listBuffers()[0])
      .setType('VEC2').setArray(uv));
  }
  await io.write(join(dir, 'panel.glb'), doc);
  await compileScene(join(dir, 'panel.glb'), join(dir, 'panel.pack'));
  writeFileSync(join(dir, 'poses.json'), JSON.stringify(poses));
}

function check(dir, api) {
  const base = join(dir, api+'-debug7-capture');
  const { rows } = JSON.parse(readFileSync(join(base, 'frames.json')));
  const colors = [[0,1,1], [0,1,0], [1,1,0], [1,0,0], [1,0,1]];
  for (let f = 0; f < poses.length; ++f) {
    const image = PNG.sync.read(readFileSync(join(base, f+'.png')));
    const v = rows[f].view;
    const distance = Math.hypot(...v.eye.map((a,i) => a-v.center[i]));
    const pitch = .5*image.height/Math.tan(v.fovY*.5)/distance/cycles.length;
    const values = cycles.map((n,i) => {
      const x = Math.floor(image.width*.5 + pitch*(i - (cycles.length-1)*.5));
      assert(x >= 0 && x < image.width, 'A tile left the camera');
      const index = 4*(Math.floor(image.height*.5)*image.width + x);
      const measured = [...image.data.subarray(index,index+3)];
      const level = Math.min(8, Math.max(0, Math.log2(256*n/pitch)));
      const lo = Math.min(3, Math.floor(level/2));
      const expected = colors[lo].map((channel,k) =>
        channel+(colors[lo+1][k]-channel)*(level/2-lo));
      if (n === null) expected.fill(.5);
      // The stock viewer uses pixel-frequency masks at both sample counts.
      if (i === 6 && process.argv[4] === '--sample-cutouts') expected.splice(0,3,...colors[0]);
      const error = Math.max(...measured.map((a,k) => Math.abs(a-255*expected[k])));
      assert(error <= 1, `${api} frame ${f} tile ${i} measured ${measured}, expected ${expected}`);
      return measured.join('/');
    });
    console.log(api, f, values.join(' '));
  }
}

const [action, dir] = process.argv.slice(2);
if (action === 'build' && dir) await build(dir);
else if (action === 'check' && dir) for (const api of ['native', 'web']) check(dir, api);
else throw Error('Pass build NEW_PANEL_FOLDER or check CAPTURE_FOLDER');
