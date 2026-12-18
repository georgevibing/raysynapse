import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {test} from 'node:test';
import {createParticleBatch} from '../engine/device/webgpu/particles.mjs';

globalThis.GPUBufferUsage = {STORAGE: 1, COPY_DST: 2, COPY_SRC: 4, UNIFORM: 8, INDIRECT: 16};
globalThis.GPUShaderStage = {COMPUTE: 4};
const loadShader = name => name;
const create = (d, config = {}) => createParticleBatch(d, {capacity: 129, loadShader, ...config});

// Keep bytes at queue write time and inspect the snapshot seen by each dispatch.
// The optional hardware test below checks the actual sorting and simulation.
function mock() {
  const buffers = [], writes = [], commands = [], names = [];
  const loss = Promise.withResolvers();
  let scopes = 0;
  return {
    limits: {minUniformBufferOffsetAlignment: 256, maxStorageBufferBindingSize: 1 << 27},
    lost: loss.promise, lose: loss.resolve, buffers, writes, commands, names,
    get scopes() { return scopes; },
    pushErrorScope() { scopes++; },
    async popErrorScope() { scopes--; return null; },
    createBuffer(info) {
      const buffer = {...info, data: new ArrayBuffer(info.size), destroys: 0,
        destroy() { this.destroys++; }};
      buffers.push(buffer);
      return buffer;
    },
    createBindGroupLayout: x => x, createBindGroup: x => x, createPipelineLayout: x => x,
    createShaderModule: x => x,
    async createComputePipelineAsync({compute}) {
      assert.equal(compute.module.code, compute.entryPoint);
      names.push(compute.entryPoint);
      return compute.entryPoint;
    },
    createCommandEncoder() {
      const work = [];
      let kernel, offset, uniform;
      const pass = {
        setPipeline(name) { kernel = name; },
        setBindGroup(index, {entries}, offsets, start, count) {
          const slots = entries.length === 7 ? [0, 1, 3, 4, 6, 2, 5] : [0, 1, 3, 4, 6];
          assert.deepEqual([index, count, entries.map(e => e.binding)], [0, 1, slots]);
          uniform = entries[0].resource.buffer;
          assert.equal(entries[0].resource.size, 320);
          offset = offsets[start];
          assert.equal(offset % 256, 0);
        },
        dispatchWorkgroups(groups) { work.push({kernel, groups, offset, uniform}); },
        end() {},
      };
      return {beginComputePass: () => pass, finish: () => work};
    },
    queue: {
      writeBuffer(buffer, target, data, offset, size) {
        const bytes = data instanceof ArrayBuffer ? new Uint8Array(data, offset, size) :
          new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        new Uint8Array(buffer.data).set(bytes, target);
        writes.push(bytes.length);
      },
      submit([commandsForFrame]) {
        commands.push(commandsForFrame.map(({kernel, groups, offset, uniform}) =>
          [kernel, groups, new Float32Array(uniform.data.slice(offset, offset + 320))]));
      },
    },
  };
}

test('129 slots, final partial block, eight distinct step snapshots and one stable sort', async () => {
  const d = mock();
  const b = await create(d, {dt: .125});
  assert.equal(d.scopes, 0);
  assert.equal(b.pool.size, 129 * 64);
  assert.equal(b.order.size, (129 * 2 + 2 * 16) * 8);
  assert.equal(b.args.usage & GPUBufferUsage.INDIRECT, 16);
  assert.equal(b.bytes, b.pool.size + b.order.size + 16 + 16 + 15 * 512);
  assert.equal(d.names.length, 6);
  b.run({steps: 8, active: 125, rate: 3, seed: 51, center: [4, 5, 6], radius: .5,
    spread: [1, 2, 3], lifetime: 7, velocity: [-1, 1, 0], drag: .25,
    variation: [4, 5, 6], style: [1, 2, 3, 4], acceleration: [4, -7, 3],
    wind: [1, 2, -3], floor: -2, restitution: .5, flowGain: 0,
    forward: [0, 2, 0], eye: [3, 6, 9], near: .25, far: 50, vertices: 3});
  const [work] = d.commands;
  assert.equal(work.length, 33);
  for (let i = 0; i < 8; i++) {
    const [kernel, groups, u] = work[i];
    assert.deepEqual([kernel, groups, u[8], u[76]], ['particleStep', 2, (i + 1) / 8, 0]);
    assert.deepEqual([...u.slice(7, 32)], [.125, (i + 1) / 8, 3, 1, 51, 4, 5, 6, .5,
      1, 2, 3, 7, -1, 1, 0, .25, 4, 5, 6, 0, 1, 2, 3, 4]);
    assert.deepEqual([...u.slice(36, 40)], [4, 3, 2, .5]);
    assert.deepEqual([...u.slice(64)], [0, 1, 0, 6, 129, 125, 0, 12, -7, -2, -3, 0, 0, .25, 50, 3]);
    const start = 8 + 3 * i;
    assert.deepEqual(work.slice(start, start + 3).map(([k, n, p]) => [k, n, p[8], p[76]]),
      [['particleHistogram', 2, 1, i], ['particlePrefix', 1, 1, i], ['particleScatter', 2, 1, i]]);
  }
  assert.deepEqual(work.at(-1).slice(0, 2), ['particleIndirect', 1]);
  b.run({steps: 0, forward: [0, -1, 0]});
  assert.equal(d.commands[1].length, 26);
  assert.equal(d.commands[1][0][0], 'particleKeys');
  assert.deepEqual([...d.commands[1][0][2].slice(64)], [0, -1, 0, 0, 129, 129, 0, 0, 0, 0, 0, 1, 0, 0, 0, 6]);
  assert.equal(b.tick, 8);
  assert.deepEqual(d.writes, [15 * 512, 8 * 512]);
  assert.equal(d.buffers.length, 5);
  assert.equal(d.names.length, 6);
  b.draw({drawIndirect(buffer, at) { assert.equal(buffer, b.args); assert.equal(at, 0); }});
  b.dispose();
});

test('load fills inactive tail, reset clears draw and guards paused views', async () => {
  const d = mock();
  const b = await create(d, {capacity: 2, dt: .5});
  b.run({steps: 0});
  assert.equal(d.commands.length, 0);
  const input = new Float32Array([1, 2, 3, .25, 4, 5, 6, .75, 1, 2, 3, .5, 8, 7, 6, 5]);
  b.load(input);
  const actual = new Float32Array(b.pool.data);
  assert.deepEqual(actual.slice(0, 16), input);
  assert.equal(actual[19], -1);
  b.run();
  assert.equal(d.commands[0][0][2][8], 1);
  new Uint32Array(b.args.data).fill(91);
  b.reset();
  b.run({steps: 0});
  assert.equal(b.tick, 0);
  assert.deepEqual([...new Uint32Array(b.args.data)], [0, 0, 0, 0]);
  assert.equal(d.commands.length, 1);
  b.run();
  assert.equal(d.commands[1][0][2][8], .5);
  b.dispose();
});

test('refuse invalid data before upload or submission, retry with neutral settings', async () => {
  const d = mock();
  for (const capacity of [-1, .5, 65537, NaN]) await assert.rejects(create(d, {capacity}), /capacity/);
  for (const dt of [-1, 0, 1e-49, Infinity, 2]) await assert.rejects(create(d, {dt}), /dt/);
  assert.equal(d.buffers.length, 0);
  const b = await create(d);
  for (const invalid of [{steps: 9}, {steps: -.5}, {active: 130}, {seed: 2 ** 24}, {rate: -1},
    {velocity: [1, 2]}, {wind: 'abc'}, {center: [Infinity, 0, 0]}, {radius: 0}, {spread: [-1, 0, 0]},
    {lifetime: 1e-46}, {floor: NaN}, {style: [1, 2, 3, 1e40]}, {flowGain: -1}, {restitution: 1.1},
    {forward: [0, 0, 0]}, {eye: null}, {near: -1}, {near: 1, far: 1}, {vertices: 0}])
    assert.throws(() => b.run(invalid));
  for (const input of [[], new Float32Array(17), new Float32Array(16 * 130), new Float32Array(16),
    new Float32Array(16).fill(Infinity)]) assert.throws(() => b.load(input));
  assert.equal(b.tick, 0);
  assert.equal(d.writes.length + d.commands.length, 0);
  b.run();
  assert.equal(d.commands[0][0][2][9], 0);
  b.dispose();
});

test('empty pool, borrowed flow and idempotent cleanup through loss and reload', async () => {
  const d = mock();
  const buffer = {size: 128, usage: GPUBufferUsage.STORAGE};
  const flow = {grid: [2, 2, 2], origin: [4, 5, 6], spacing: .5, buffer};
  await assert.rejects(create(d, {flow: {...flow, grid: [2, 2, 3]}}), /storage/);
  const first = await create(d, {capacity: 0});
  first.run();
  assert.equal(d.commands.length, 0);
  first.dispose();
  first.dispose();
  assert.throws(() => first.draw({}), /disposed/);
  const second = await create(d, {flow});
  second.run();
  assert.deepEqual([...d.commands[0][0][2].slice(0, 7)], [2, 2, 2, .5, 4, 5, 6]);
  assert.equal(d.commands[0][0][2][71], 1);
  d.lose();
  await d.lost;
  assert(second.disposed);
  assert.throws(() => second.run(), /lost/);
  await assert.rejects(create(d), /lost/);
  assert(d.buffers.every(b => b.destroys === 1));
  assert.equal(buffer.destroys, undefined);
});

test('shader load and validation failures leave no live resources or open scopes', async () => {
  const d = mock();
  await assert.rejects(create(d, {loadShader() { throw Error('missing'); }}), /missing/);
  assert.equal(d.buffers.length, 0);
  d.createComputePipelineAsync = async () => { throw Error('pipeline'); };
  await assert.rejects(create(d), /pipeline/);
  assert.equal(d.scopes, 0);
  assert(d.buffers.every(b => b.destroys === 1));
  const other = mock();
  other.popErrorScope = async () => ({message: 'invalid binding'});
  await assert.rejects(create(other), /invalid binding/);
  assert(other.buffers.every(b => b.destroys === 1));
});

test('opt-in family layout, bounded inputs, disabled recovery and stale counter reset', async () => {
  const d = mock();
  const plain = await create(d);
  assert.throws(() => plain.setInteractions(), /enabled/);
  plain.dispose();
  const b = await create(d, {capacity: 11, interactions: true});
  assert.equal(b.events, null);
  assert.equal(b.roots, 11);
  const triangles = new Float32Array([-2, 0, -1, 2, 0, -1, 0, 0, 3]);
  const chain = [{trigger: 'impact', count: 2, seed: 11, velocity: [0, 2, 0], minImpactSpeed: .25,
    radius: .0625, lifetime: .125, style: [1, 0, 1, 1]}, {trigger: 'death', count: 1}];
  b.setInteractions({triangles, chain, friction: .5});
  assert.equal(b.roots, 2);
  assert.equal(b.events.size, 11 * 16);
  const table = new Float32Array(d.buffers.find(v => v.label === 'Particle interactions').data);
  assert.deepEqual([...table.slice(0, 20)], [1, 2, 11, 1, 0, 2, 0, .0625, 0, 0, 0, .125,
    1, 0, 1, 1, 0, 1, .25, 0]);
  assert.deepEqual([...table.slice(20, 24)], [2, 1, 0, 3]);
  assert.deepEqual([...table.slice(36, 38)], [1, 3]);
  assert.deepEqual([...table.slice(56, 58)], [3, 5]);
  assert.deepEqual([...table.slice(180, 192)], [-2, 0, -1, 0, 2, 0, -1, 0, 0, 0, 3, 0]);
  b.run({steps: 2, floor: 1, restitution: .75});
  const [first, second] = d.commands[0];
  assert.equal(first[0], 'particleInteract');
  assert.equal(second[0], 'particleInteract');
  assert.deepEqual([...second[2].slice(40, 46)], [2, 5, 2, 1, .5, 1]);
  assert.equal(second[2][71], 0);
  assert.equal(second[2][73], 1);
  const writes = d.writes.length;
  for (const invalid of [{triangles: [0]}, {triangles: new Float32Array(9)},
    {triangles: new Float32Array(129 * 9)}, {triangles: [0, 0, NaN, 1, 1, 0, 1, 0, 1]},
    {chain: [{trigger: 'none'}]}, {chain: [{trigger: 'impact', count: 0}]},
    {chain: [{trigger: 'impact', minImpactSpeed: -1}]}, {friction: 1.1},
    {chain: Array(9).fill(chain[1])}, {chain: Array(4).fill(chain[0])}])
    assert.throws(() => b.setInteractions(invalid));
  assert.throws(() => b.load(new Float32Array(3 * 16)), /root/);
  assert.equal(d.writes.length, writes);
  assert.equal(b.tick, 2);
  assert.equal(b.roots, 2);
  new Uint32Array(b.events.data).fill(1);
  b.load(new Float32Array(0));
  assert(new Uint32Array(b.events.data).every(v => v === 0));
  b.setInteractions();
  assert.equal(b.events, null);
  assert.equal(b.roots, 11);
  assert.equal(b.tick, 0);
  b.run();
  assert.equal(d.commands[1][0][0], 'particleStep');
  b.dispose();
  assert(d.buffers.every(v => v.destroys === 1));
});

test('threaded receiver boxes retain every triangle and escape safely at non-power-of-two boundaries', async () => {
  const d = mock();
  await assert.rejects(create(d, {interactions: true, maxTriangles: 32769}), /maxTriangles/);
  d.limits.maxStorageBuffersPerShaderStage = 5;
  await assert.rejects(create(d, {interactions: true}), /limits/);
  d.limits.maxStorageBuffersPerShaderStage = 8;
  d.limits.maxBufferSize = 2097839;
  await assert.rejects(create(d, {interactions: true, maxTriangles: 32768}), /limits/);
  d.limits.maxBufferSize = 2097840;
  const b = await create(d, {interactions: true, maxTriangles: 32768});
  const records = new Float32Array(d.buffers.find(v => v.label === 'Particle interactions').data);
  assert.equal(records.byteLength, 2097840);
  for (const n of [129, 513, 8193, 32768]) {
    const triangles = new Float32Array(n * 9);
    for (let i = 0; i < n; i++) {
      const x = (37 * i) % 512, y = (17 * i) % 9, z = (53 * i) % 128;
      triangles.set([x, y, z, x + .5, y, z, x, y + .5, z + .5], i * 9);
    }
    b.setInteractions({triangles});
    b.run();
    const nodes = d.commands.at(-1)[0][2][46];
    const boxes = 180 + n * 12;
    assert(nodes > 0 && nodes <= 16383 && boxes + 8 * nodes <= records.length);
    const seen = new Uint8Array(n);
    function checkNode(node) {
      const offset = boxes + node * 8;
      const skip = records[offset + 3], run = records[offset + 7];
      assert(skip > node && skip <= nodes);
      function contains(k) {
        for (let j = 0; j < 3; j++)
          assert(records[offset + j] <= records[k + j] && records[k + j] <= records[offset + 4 + j]);
      }
      if (run) {
        const first = run >> 3, length = run & 7;
        assert(length > 0 && length <= 4 && first + length <= n && skip === node + 1);
        for (let i = first; i < first + length; i++) {
          const v = 180 + i * 12, original = records[v + 3];
          assert(original >= 0 && original < n && !seen[original]++);
          for (let j = 0; j < 3; j++) {
            contains(v + 4 * j);
            for (let k = 0; k < 3; k++) assert.equal(records[v + j * 4 + k], triangles[9 * original + 3 * j + k]);
          }
        }
      } else {
        const right = checkNode(node + 1);
        for (const child of [node + 1, right]) {
          contains(boxes + child * 8);
          contains(boxes + child * 8 + 4);
        }
        assert.equal(checkNode(right), skip);
      }
      return skip;
    }
    assert.equal(checkNode(0), nodes);
    assert(seen.every(v => v === 1));
  }
  assert.throws(() => b.setInteractions({triangles: new Float32Array(32769 * 9)}), /maxTriangles/);
  assert.equal(b.tick, 1);
  b.dispose();
});

const url = process.env.PARTICLE_LAB_URL;
test('WebGPU readback, depth ties, reverse, load, replay and drain', {skip: !url}, async () => {
  const {chromium} = createRequire(import.meta.url)(process.env.VIEWER_PLAYWRIGHT || 'playwright');
  const browser = await chromium.launch({channel: 'chromium', headless: true,
    args: ['--enable-unsafe-webgpu', '--use-angle=d3d11', '--force-high-performance-gpu']});
  try {
    const cdp = await browser.newBrowserCDPSession();
    const active = (await cdp.send('SystemInfo.getInfo')).gpu.devices[0].deviceString;
    await cdp.detach();
    console.log(active, browser.version());
    if (process.env.PARTICLE_REQUIRE_4090) assert.match(active, /NVIDIA.*4090/i);
    const page = await browser.newPage();
    const probe = new URL('particle-probe.html', url).href;
    await page.route(probe, route => route.fulfill({contentType: 'text/html', body: '<title>Probe</title>'}));
    await page.goto(probe);
    const result = await page.evaluate(async () => {
      const {createParticleBatch} = await import('./particles.mjs');
      const adapter = await navigator.gpu?.requestAdapter({powerPreference: 'high-performance'});
      if (!adapter || adapter.info.isFallbackAdapter) throw Error('Hardware WebGPU is required');
      const device = await adapter.requestDevice();
      device.pushErrorScope('validation');
      async function read(buffer, Type) {
        const copy = device.createBuffer({size: buffer.size,
          usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ});
        const encoder = device.createCommandEncoder();
        encoder.copyBufferToBuffer(buffer, 0, copy, 0, buffer.size);
        device.queue.submit([encoder.finish()]);
        await copy.mapAsync(GPUMapMode.READ);
        const data = new Type(copy.getMappedRange().slice(0));
        copy.destroy();
        return data;
      }
      const check = (v, msg) => { if (!v) throw Error(msg); };
      async function drawPixel(b) {
        const code = `
          struct Record { p:vec4f, v:vec4f, size:vec4f, style:vec4f }
          @group(0) @binding(0) var<storage, read> pool:array<Record>;
          @group(0) @binding(1) var<storage, read> order:array<vec2u>;
          struct Out { @builtin(position) clip:vec4f, @location(0) color:vec4f }
          @vertex fn vs(@builtin(vertex_index) v:u32,@builtin(instance_index) i:u32)->Out {
            let xy = array<vec2f,3>(vec2f(-1,-1),vec2f(3,-1),vec2f(-1,3))[v];
            return Out(vec4f(xy,0,1),pool[order[i].y].style);
          }
          @fragment fn fs(p:Out)->@location(0) vec4f { return p.color; }`;
        const module = device.createShaderModule({code});
        const format = 'rgba8unorm';
        const pipeline = await device.createRenderPipelineAsync({
          layout: 'auto', vertex: {module, entryPoint: 'vs'},
          fragment: {module, entryPoint: 'fs', targets: [{format}]},
        });
        const group = device.createBindGroup({layout: pipeline.getBindGroupLayout(0),
          entries: [b.pool, b.order].map((buffer, binding) => ({binding, resource: {buffer}}))});
        const target = device.createTexture({size: [1, 1], format,
          usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC});
        const pixels = device.createBuffer({size: 256, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST});
        b.load(new Float32Array([
          0, 0, 2, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 1,
          0, 0, 7, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1,
          0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1,
        ]));
        b.run({steps: 0, vertices: 3});
        const encoder = device.createCommandEncoder();
        const pass = encoder.beginRenderPass({colorAttachments: [
          {view: target.createView(), loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 0]},
        ]});
        pass.setPipeline(pipeline);
        pass.setBindGroup(0, group);
        b.draw(pass);
        pass.end();
        encoder.copyTextureToBuffer({texture: target}, {buffer: pixels, bytesPerRow: 256}, [1, 1]);
        device.queue.submit([encoder.finish()]);
        await pixels.mapAsync(GPUMapMode.READ);
        const rgba = new Uint8Array(pixels.getMappedRange(), 0, 4);
        check(rgba.join() === '0,255,0,255', 'nearest indirect pixel');
        pixels.destroy();
        target.destroy();
      }

      async function motion() {
        const buffer = device.createBuffer({size: 128, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST});
        device.queue.writeBuffer(buffer, 0, Float32Array.from({length: 32}, (_, i) => i % 4 === 0 ? 4 : 0));
        const b = await createParticleBatch(device, {capacity: 3, dt: .125, flow: {buffer, grid: [2, 2, 2], spacing: 1}});
        b.run({steps: 2, active: 1, rate: 8, floor: .5, restitution: .5, center: [1, 1, 1],
          radius: .5, velocity: [0, -2, 0], drag: 1});
        const slots = await read(b.pool, Float32Array);
        const decay = Math.exp(-.125);
        check(Math.abs(slots[4] - 4 * (1 - decay)) < .00001 && Math.abs(slots[5] - decay) < .00001 &&
          slots[1] === 1 && slots[19] < 0 && slots[35] < 0, 'flow or floor');
        b.run({active: 0});
        check((await read(b.args, Uint32Array))[1] === 0, 'active cutoff');
        await drawPixel(b);
        b.dispose();
        buffer.destroy();
      }
      async function interactions() {
        const b = await createParticleBatch(device, {capacity: 11, dt: .125, interactions: true});
        const triangles = new Float32Array([-2, 0, -1, 2, 0, -1, 0, 0, 3,
          -2, -.25, -1, 2, -.25, -1, 0, -.25, 3]);
        const chain = [
          {trigger: 'impact', count: 2, seed: 11, velocity: [0, 2, 0], minImpactSpeed: .35,
            variation: [.5, 0, 0], radius: .0625, lifetime: .125, style: [1, 0, 1, 1]},
          {trigger: 'death', radius: .03125, lifetime: .5, style: [0, 1, 1, 1]},
        ];
        b.setInteractions({triangles, chain, friction: .5});
        const input = new Float32Array([0, 1, 1, 0, 0, -16, 0, 1, 0, 1, 1, .125, 0, 0, 0, 0,
          4, 1, 1, 0, 0, -16, 0, 1, 4, 1, 1, .125, 0, 0, 0, 0]);
        b.load(input);
        const config = {seed: 7, restitution: .5};
        b.run(config);
        const p = await read(b.pool, Float32Array);
        const hist = await read(b.events, Uint32Array);
        check(p[1] === .6875 && p[5] === 8 && p[17] === -1 && hist[1] === 1 && hist[5] === 0,
          'nearest mesh or miss');
        for (const i of [2, 4]) check(p[i * 16 + 3] === 0 && p[i * 16 + 1] === .0625 &&
          p[i * 16 + 12] === 1 && hist[i * 4] === 1, 'impact generation');
        check(p[36] !== p[68] && p[163] < 0 && (await read(b.args, Uint32Array))[1] === 4,
          'independent impact children');
        b.run(config);
        const after = await read(b.pool, Float32Array);
        const events = await read(b.events, Uint32Array);
        for (const i of [6, 8]) check(after[i * 16 + 3] === 0 && after[i * 16 + 1] === .3125 &&
          after[i * 16 + 13] === 1 && events[i * 4] === 2 && events[(i - 4) * 4 + 2] === 1, 'death chain');
        b.run({steps: 0, forward: [0, 0, -1]});
        check((await read(b.events, Uint32Array)).every((v, i) => v === events[i]), 'paused counters');
        b.load(input);
        b.run({...config, steps: 2});
        check((await read(b.pool, Float32Array)).every((v, i) => v === after[i]) &&
          (await read(b.events, Uint32Array)).every((v, i) => v === events[i]), 'interaction replay');
        b.load(input);
        b.run({active: 1});
        check((await read(b.events, Uint32Array))[3] === 2, 'bounded drops');
        b.setInteractions({triangles: [0, 0, 0, 2, 0, 0, 0, 0, 2]});
        input.set([-.0625, 1, .5]);
        input.set([-.0625, 1, -.0625], 16);
        b.load(input);
        b.run();
        const contact = await read(b.pool, Float32Array);
        check(contact[4] < 0 && contact[20] < 0 && contact[22] < 0, 'edge or vertex contact');
        const thin = input.slice();
        thin.set([-.00006, 5, .5, 0, 0, -80, 0, 1, 0, 0, 0, .0001]);
        thin.set([-.00006, 5, -.00004, 0, 0, -80, 0, 1, 0, 0, 0, .0001], 16);
        b.load(thin);
        b.run();
        const result = await read(b.pool, Float32Array);
        check(result[4] < 0 && result[22] < 0, 'thin edge and cap');
        b.setInteractions({chain: [{...chain[1], radius: .1}]});
        thin.set([0, .05, 0, 0, 1, 0, 0, 1, 0, .05, 0, .1]);
        thin.set([0, .05, 0, 0, 1, 0, 0, .125, 0, .05, 0, .05], 16);
        b.load(thin);
        b.run({floor: 0});
        const floor = await read(b.pool, Float32Array);
        const counts = await read(b.events, Uint32Array);
        check(floor[1] === thin[11] && floor[97] === thin[11] && floor[105] === thin[11] &&
          !counts[1] && !counts[5], 'floor repair without false impacts');
        b.setInteractions();
        b.load(input);
        b.run();
        check((await read(b.pool, Float32Array))[1] === -1, 'mesh off');
        b.dispose();
      }

      async function dense() {
        const b = await createParticleBatch(device, {capacity: 257, dt: .125, interactions: true, maxTriangles: 32768});
        const triangles = new Float32Array(32768 * 9);
        const height = (x, z) => ((17 * x + 13 * z) % 5) * .0625;
        for (let z = 0; z < 128; z++) for (let x = 0; x < 128; x++) {
          const y = height(x, z);
          triangles.set([x, y, z, x + 1, y, z, x, y, z + 1,
            x + 1, y, z, x + 1, y, z + 1, x, y, z + 1], 18 * (z * 128 + x));
        }
        const drops = new Float32Array(257 * 16);
        for (let i = 0; i < 257; i++) {
          const x = i === 256 ? -1 : (53 * i + 7) % 128 + .25;
          const z = (97 * i + 13 * Math.floor(i / 128) + 23) % 128 + .5;
          drops.set([x, 1.5, z, 0, 0, -16, 0, 1, x, 1.5, z, .125, 0, 0, 0, 0], i * 16);
        }
        b.setInteractions({triangles});
        b.load(drops);
        b.run({restitution: .5});
        const slots = await read(b.pool, Float32Array);
        const history = await read(b.events, Uint32Array);
        for (let i = 0; i < 257; i++) {
          const x = Math.floor(drops[i * 16]), z = Math.floor(drops[i * 16 + 2]);
          const expected = i === 256 ? -.5 : .4375 + 1.5 * height(x, z);
          check(slots[i * 16 + 1] === expected && history[i * 4 + 1] === Number(i !== 256), 'large mesh slot ' + i);
        }
        b.setInteractions({triangles: triangles.subarray(0, 18)});
        b.load(drops);
        b.run({restitution: .5});
        check((await read(b.pool, Float32Array))[1] === -.5, 'large to direct replacement');
        const corner = [-4, 0, -4, 12, 0, -4, -4, 0, 12, 0, -4, -4, 0, 12, -4, 0, -4, 12];
        for (let i = 0; i < 128; i++) {
          const x = i % 2 ? 100 : -100;
          corner.push(x, 0, 0, x + 1, 0, 0, x, 0, 1);
        }
        b.setInteractions({triangles: corner, chain: [{trigger: 'impact', radius: .0625}]});
        b.load(new Float32Array([1, 1, 1, 0, -16, -16, 0, 1, 1, 1, 1, .125, 0, 0, 0, 0]));
        b.run({restitution: .5});
        const child = (await read(b.pool, Float32Array)).subarray(128 * 16);
        check(child[0] === .125 && child[1] === .0625, 'threaded equal-time priority');
        b.dispose();
      }

      let compared = 0;
      try {
        await motion();
        await interactions();
        await dense();
        for (const hz of [30, 60, 120]) {
          for (const capacity of [0, 1, 129, 1024, 65536]) {
            const b = await createParticleBatch(device, {capacity, dt: 1 / hz});
            const data = new Float32Array(capacity * 16);
            for (let i = 0; i < capacity; i++) {
              const k = 16 * i;
              data[k + 2] = (i * 19) % 17 - 8;
              data[k + 3] = i % 13 === 12 ? -1 : 0;
              data[k + 7] = .25;
              data[k + 11] = .5;
            }
            b.load(data);
            for (const direction of [1, -1]) {
              b.run({steps: 0, forward: [0, 0, direction], near: 1, far: 7, vertices: 3});
              const args = await read(b.args, Uint32Array);
              const keys = await read(b.order, Uint32Array);
              const depth = i => data[i * 16 + 2] * direction;
              const reference = Array.from({length: capacity}, (_, i) => i)
                .filter(i => data[i * 16 + 3] >= 0 && depth(i) > 1 && depth(i) <= 7)
                .sort((a, b) => depth(b) - depth(a));
              check(!capacity || args[0] === 3, 'vertex count');
              check(args[1] === reference.length && !args[2] && !args[3], 'indirect arguments');
              check(reference.every((slot, i) => slot === keys[i * 2 + 1]), 'slot order');
              compared += reference.length;
            }
            if (capacity) {
              check((await read(b.pool, Float32Array)).every((v, i) => v === data[i]), 'paused mutation');
              const source = {rate: hz, center: [0, 0, 1], velocity: [0, 1, 0], lifetime: .5,
                style: [2, 1, .25, 1], seed: 17, variation: [.5, 0, 0]};
              b.reset();
              b.run({...source, steps: 8});
              const a = await read(b.pool, Float32Array);
              check(a[15] === 1 && Math.abs(a[1] - 7 / hz) < .00001, 'source or dt');
              b.reset();
              for (let i = 0; i < 8; i++) b.run(source);
              const repeat = await read(b.pool, Float32Array);
              check(repeat.every((v, i) => v === a[i]), 'replay');
              for (let i = 0; i < 8; i++) b.run({steps: 8});
              check((await read(b.args, Uint32Array))[1] === 0, 'drain');
            }
            b.dispose();
          }
        }
        const invalid = await device.popErrorScope();
        if (invalid) throw Error(invalid.message);
        return {vendor: adapter.info.vendor, architecture: adapter.info.architecture,
          description: adapter.info.description, compared};
      } finally {
        device.destroy();
      }
    });
    if (process.env.PARTICLE_REQUIRE_4090) assert.equal(result.vendor, "nvidia");
    assert.equal(result.compared, 130383);
    console.log(result);
  } finally {
    await browser.close();
  }
});
