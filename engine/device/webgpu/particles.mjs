// WebGPU companion to device/particles.hpp. The caller owns the render pass.
const kernels = ['Step', 'Keys', 'Histogram', 'Prefix', 'Scatter', 'Indirect'];
const frameBytes = 320, maxSteps = 8, digits = 8;
const zero3 = [0, 0, 0], zero4 = [0, 0, 0, 0];
const emptyDraw = new Uint32Array(4);
const firstTriangle = 9 * 5, directTriangles = 128;

function ruleFloats(limit, moving = false) {
  let leaves = 1;
  while (4 * leaves < limit) leaves *= 2;
  const nodes = limit > directTriangles ? 2 * leaves - 1 : 0;
  return (firstTriangle + limit * (moving ? 6 : 3) + nodes * 2) * 4;
}

// Each pair of vec4s stores a subtree box, its exclusive end node and an
// optional leaf run. A leaf has at most four triangles in input-ID tie order.
function buildTree(data, count) {
  if (count <= directTriangles) return 0;
  const base = firstTriangle * 4, boxes = base + count * 12;
  const input = data.slice(base, boxes);
  const ids = Uint32Array.from({length: count}, (_, i) => i);
  let nodes = 0;
  function write(first, end) {
    const node = boxes + nodes++ * 8;
    for (let j = 0; j < 3; j++) {
      data[node + j] = Infinity;
      data[node + 4 + j] = -Infinity;
    }
    for (let i = first; i < end; i++) {
      const start = ids[i] * 12;
      for (let k = start; k < start + 12; k += 4) {
        for (let j = 0; j < 3; j++) {
          data[node + j] = Math.min(data[node + j], input[k + j]);
          data[node + 4 + j] = Math.max(data[node + 4 + j], input[k + j]);
        }
      }
    }
    if (end - first <= 4) {
      data[node + 7] = first * 8 + end - first;
      for (let i = first; i < end; i++) {
        const k = base + 12 * i;
        const id = ids[i];
        data.set(input.subarray(12 * id, 12 * id + 12), k);
        data[k + 3] = id;
      }
    } else {
      const extent = j => data[node + 4 + j] - data[node + j];
      let axis = 0;
      for (let j = 1; j < 3; j++) if (extent(j) > extent(axis)) axis = j;
      const center = i => {
        const k = 12 * i + axis;
        return input[k] + input[k + 4] + input[k + 8];
      };
      ids.subarray(first, end).sort((a, b) => center(a) - center(b) || a - b);
      const middle = Math.floor((first + end) / 2);
      write(first, middle);
      write(middle, end);
    }
    data[node + 3] = nodes;
  }
  write(0, count);
  return nodes;
}

function packPose(output, start, positions, sorted) {
  for (let i = 0; i < positions.length; i += 9) {
    const a = start + i / 9 * 12;
    const source = sorted ? output[firstTriangle * 4 + i / 9 * 12 + 3] * 9 : i;
    for (let j = 0; j < 9; j++)
      output[a + j + Math.floor(j / 3)] = scalar('triangle', positions[source + j], -1e6, 1e6);
    let area2 = 0;
    for (let k = 0; k < 3; k++) {
      const j = a + (k + 1) % 3, l = a + (k + 2) % 3;
      const x = Math.fround(output[j + 4] - output[j]), y = Math.fround(output[l + 4] - output[l]);
      const z = Math.fround(output[j + 8] - output[j]), w = Math.fround(output[l + 8] - output[l]);
      area2 += (Math.fround(x * w) - Math.fround(y * z)) ** 2;
    }
    if (area2 < 1e-12) throw RangeError('Degenerate particle triangle');
  }
}

// The leaf order is fixed by the installed mesh. Refit the hierarchy
// bottom-up in the same scratch buffer. Only upload after full validation.
function refit(data, count, nodes, before, after) {
  const offset = firstTriangle * 4, boxes = offset + count * 12, from = boxes + nodes * 8;
  packPose(data, offset, after, nodes);
  packPose(data, from, before, nodes);
  for (let node = from - 8; node >= boxes; node -= 8) {
    const run = data[node + 7];
    if (run) {
      const first = (run >> 3) * 12, end = first + (run & 7) * 12;
      for (let j = 0; j < 3; j++) {
        let low = Infinity, high = -Infinity;
        for (let k = first + j; k < end; k += 4) {
          low = Math.min(low, data[offset + k], data[from + k]);
          high = Math.max(high, data[offset + k], data[from + k]);
        }
        data[node + j] = low;
        data[node + j + 4] = high;
      }
    } else {
      const left = node + 8, right = boxes + data[left + 3] * 8;
      for (let j = 0; j < 3; j++) {
        data[node + j] = Math.min(data[left + j], data[right + j]);
        data[node + j + 4] = Math.max(data[left + j + 4], data[right + j + 4]);
      }
    }
  }
}

// Matches device/particle-interactions.hpp. Every generation owns a band of
// slots. A family starts at a single root and owns one lane in each band.
function planInteractions(capacity, maxTriangles, {triangles = [], chain = [], friction = 0}, moving) {
  if ((!Array.isArray(triangles) && !(triangles instanceof Float32Array)) ||
      triangles.length % 9 || triangles.length > 9 * maxTriangles)
    throw RangeError(`Expected up to ${maxTriangles} triangles as flat XYZ triples. Check maxTriangles`);
  if (!Array.isArray(chain) || chain.length > 8)
    throw RangeError('Expected up to eight generations of child particles');
  const count = triangles.length / 9;
  const data = new Float32Array(ruleFloats(count, moving));
  packPose(data, firstTriangle * 4, triangles, false);

  let first = 0, width = 1;
  for (let i = 0; i < chain.length; i++) {
    const {trigger, count = 1, seed = 0, velocity = zero3, variation = zero3,
      radius = 1, lifetime = 1, style = zero4, minImpactSpeed = 0} = chain[i];
    if (trigger !== 'impact' && trigger !== 'death') throw RangeError('Expected impact or death');
    const next = width + (width - first) * integer('count', count, 63, 1);
    if (next > 64 || next > capacity) throw RangeError('Particle family exceeds 64 slots or capacity');
    const k = i * 20;
    data.set([trigger === 'impact' ? 1 : 2, count, integer('seed', seed, 0xffffff), width], k);
    data.set(vector('velocity', velocity), k + 4);
    data[k + 7] = scalar('radius', radius, 2 ** -126);
    data.set(vector('variation', variation, 3, 0), k + 8);
    data[k + 11] = scalar('lifetime', lifetime, 2 ** -126);
    data.set(vector('style', style, 4), k + 12);
    data.set([first, width, scalar('minImpactSpeed', minImpactSpeed, 0)], k + 16);
    first = width;
    width = next;
  }
  data.set([first, width], chain.length * 20 + 16);
  const nodes = buildTree(data, count);
  const length = (firstTriangle + count * 3 + 2 * nodes) * 4;
  return {data: data.subarray(0, length), motion: moving ? data.subarray(0, length + 12 * count) : null,
    shape: [Math.floor(capacity / width), width, chain.length, count,
      scalar('friction', friction, 0, 1), 0, nodes]};
}

async function fetchShader(name) {
  const response = await fetch(new URL(name + '.wgsl', import.meta.url));
  if (!response.ok) throw Error(`Cannot fetch ${name}.wgsl (HTTP ${response.status})`);
  return response.text();
}

function integer(name, value, max, min = 0) {
  if (!Number.isInteger(value) || value < min || value > max)
    throw RangeError(`${name} must be an integer in [${min}, ${max}]`);
  return value;
}

function scalar(name, value, min = -Infinity, max = Infinity) {
  if (!Number.isFinite(value) || !Number.isFinite(Math.fround(value)) ||
      value < min || value > max || Math.fround(value) < min)
    throw RangeError(`Invalid particle ${name} (expected finite float in [${min}, ${max}])`);
  return Math.fround(value);
}

function vector(name, value, size = 3, min = -Infinity) {
  if ((!Array.isArray(value) && !ArrayBuffer.isView(value)) || value.length !== size)
    throw TypeError(`${name} needs ${size} components`);
  for (let i = 0; i < size; i++) scalar(name, value[i], min);
  return value;
}

// Only the first snapshot is prepared here. Steps and radix digits share all
// constants except for simulation time and the digit being processed.
function pack(frame, capacity, dt, field, {
  steps = 1, active = capacity, seed = 0, rate = 0,
  center = zero3, radius = 1, spread = zero3, lifetime = 1,
  velocity = zero3, variation = zero3, drag = 0, style = zero4,
  acceleration = zero3, wind = zero3, floor, restitution = 0, flowGain = 1,
  eye = zero3, forward = [0, 0, 1], near = 0, far = 0, vertices = 6,
}) {
  integer('steps', steps, maxSteps);
  if (field) frame.set(field);
  frame[7] = dt;
  frame[9] = scalar('rate', rate, 0);
  const [u, v, w] = vector('wind', wind);
  frame[10] = u;
  frame[11] = integer('seed', seed, 0xffffff);
  frame.set(vector('center', center), 12);
  frame[15] = scalar('radius', radius, 2 ** -126);
  frame.set(vector('spread', spread, 3, 0), 16);
  frame[19] = scalar('lifetime', lifetime, 2 ** -126);
  frame.set(vector('velocity', velocity), 20);
  frame[23] = scalar('drag', drag, 0);
  frame.set(vector('variation', variation, 3, 0), 24);
  frame.set(vector('style', style, 4), 28);
  const [x, y, z] = vector('acceleration', acceleration);
  frame[36] = x;
  frame[37] = z;
  frame[38] = v;
  frame[39] = scalar('restitution', restitution, 0, 1);

  vector('forward', forward);
  vector('eye', eye);
  const length = Math.hypot(...forward);
  if (!length) throw RangeError('forward cannot be zero');
  let offset = 0;
  for (let axis = 0; axis < 3; axis++) {
    frame[64 + axis] = forward[axis] / length;
    offset += frame[64 + axis] * eye[axis];
  }
  frame[67] = scalar('view offset', offset);
  frame[68] = capacity;
  frame[69] = integer('active', active, capacity);
  frame[71] = (field ? 1 : 0) | (floor === undefined ? 0 : 4) | (u || v || w ? 8 : 0);
  frame[72] = y;
  frame[73] = floor === undefined ? 0 : scalar('floor', floor);
  frame[74] = w;
  frame[75] = scalar('flowGain', flowGain, 0, 1);
  frame[77] = scalar('near', near, 0);
  frame[78] = scalar('far', far, 0);
  if (far !== 0 && frame[78] <= frame[77]) throw RangeError('far must exceed near or be zero');
  frame[79] = integer('vertices', vertices, 0xffffff, 1);
  return steps;
}

function checkFlow(device, {buffer, grid, spacing, origin = zero3}) {
  vector('grid', grid);
  let bytes = 16;
  for (const n of grid) bytes *= integer('grid size', n, 0xffffff, 2);
  if (!(buffer?.usage & GPUBufferUsage.STORAGE) || !(buffer.size >= bytes) ||
      bytes > device.limits.maxStorageBufferBindingSize)
    throw RangeError('flow needs a storage buffer with one float4 per cell');
  const field = new Float32Array(7);
  field.set(grid);
  field[3] = scalar('spacing', spacing, 2 ** -126);
  field.set(vector('origin', origin), 4);
  return {field, binding: {buffer, size: bytes}};
}

// One listener per device. Disposing removes a batch even if the device lives
// for the entire application, including after repeated editor reloads.
const listeners = new WeakMap();
function onLoss(device, release) {
  if (!listeners.has(device)) {
    const callbacks = new Set();
    listeners.set(device, callbacks);
    device.lost.then(() => {
      listeners.set(device, null);
      for (const callback of callbacks) callback();
    });
  }
  const callbacks = listeners.get(device);
  if (!callbacks) throw Error('Particle device lost');
  callbacks.add(release);
  return () => callbacks.delete(release);
}

// Match device/particle-curve.hpp. This is a material input, independent
// from simulation state. Validate the actual float32 times sent to shaders.
export function packParticleCurve(keys = []) {
  if (!Array.isArray(keys) || keys.length > 16)
    throw RangeError('Expected up to 16 particle curve keys');
  const data = new Float32Array(132);
  data[0] = keys.length;
  let previous = -1;
  for (let i = 0; i < keys.length; ++i) {
    const {time, scale = 1, color = [1, 1, 1, 1]} = keys[i];
    const offset = 4 + 8 * i;
    const t = scalar('curve time', time, 0, 1);
    if (t <= previous) throw RangeError('Particle curve times must increase strictly in float32');
    previous = t;
    data[offset] = t;
    data[offset + 1] = scalar('curve scale', scale, 0, 1024);
    if ((!Array.isArray(color) && !(color instanceof Float32Array)) || color.length !== 4)
      throw RangeError('Particle curve color needs RGBA');
    for (let j = 0; j < 4; ++j)
      data[offset + 4 + j] = scalar('curve color', color[j], 0, j === 3 ? 1 : 65504);
  }
  return data;
}

export async function createParticleBatch(device, {
  capacity, dt = 1 / 60, loadShader = fetchShader, flow, interactions = false,
  maxTriangles = directTriangles, moving = false,
}) {
  if (typeof interactions !== 'boolean') throw TypeError('interactions must be boolean');
  if (typeof moving !== 'boolean' || (moving && !interactions))
    throw TypeError('moving must be boolean and requires interactions');
  integer('capacity', capacity, 65536);
  integer('maxTriangles', maxTriangles, 32768);
  const ruleBytes = interactions ? ruleFloats(maxTriangles, moving) * 4 : 0;
  const largest = Math.max(Math.max(capacity, 1) * 64, ruleBytes);
  if (largest > device.limits.maxStorageBufferBindingSize || largest > device.limits.maxBufferSize ||
      device.limits.maxStorageBuffersPerShaderStage < (interactions ? 6 : 4))
    throw RangeError('Particle buffers exceed device limits. Reduce capacity, maxTriangles or disable interactions');
  dt = scalar('dt', dt, 2 ** -126, 1);
  const field = flow === undefined ? null : checkFlow(device, flow);
  const groups = Math.ceil(capacity / 128);
  const alignment = device.limits.minUniformBufferOffsetAlignment;
  const stride = Math.ceil(frameBytes / alignment) * alignment;
  // Digit zero reuses the last simulation snapshot, even when catching up.
  const constants = new Float32Array((maxSteps + digits - 1) * stride / 4);
  const offsets = Uint32Array.from({length: maxSteps + digits - 1}, (_, i) => i * stride);
  const resources = [];
  let tick = 0, closed = false;
  function check() {
    if (closed) throw Error('Particle batch disposed or device lost');
  }
  function allocate(label, size, usage) {
    const buffer = device.createBuffer({label, size, usage});
    resources.push(buffer);
    return buffer;
  }
  function dispose() {
    if (closed) return;
    closed = true;
    unsubscribe();
    for (const buffer of resources) buffer.destroy();
  }
  const unsubscribe = onLoss(device, dispose);
  try {
    const names = kernels.map(suffix => 'particle' + suffix);
    if (interactions) names.push('particleInteract');
    const sources = await Promise.all(names.map(name => loadShader(name)));
    check();
    let pool, order, args, uniforms, bindings, pipelines;
    let rules, events, shape, poses, pending = false;
    // Pop before awaiting so other tasks on this device cannot enter our scopes.
    device.pushErrorScope('out-of-memory');
    device.pushErrorScope('validation');
    let validation, memory;
    try {
      const U = GPUBufferUsage;
      pool = allocate('Particle pool', Math.max(capacity, 1) * 64, U.STORAGE | U.COPY_DST | U.COPY_SRC);
      order = allocate('Particle order', Math.max(1, 2 * capacity + 16 * groups) * 8,
        U.STORAGE | U.COPY_SRC);
      args = allocate('Particle arguments', 16, U.STORAGE | U.INDIRECT | U.COPY_DST | U.COPY_SRC);
      uniforms = allocate('Particle snapshots', constants.byteLength, U.UNIFORM | U.COPY_DST);
      const motion = field?.binding ?? {buffer: allocate('Idle velocity', 16, U.STORAGE)};
      if (interactions) {
        rules = allocate('Particle interactions', ruleBytes, U.STORAGE | U.COPY_DST);
        events = allocate('Particle event counters', (moving ? 32 : 16) * Math.max(1, capacity), U.STORAGE | U.COPY_SRC | U.COPY_DST);
      }
      const bindLayout = device.createBindGroupLayout({
        entries: [
          {binding: 0, buffer: {type: 'uniform', hasDynamicOffset: true, minBindingSize: frameBytes}},
          {binding: 1, buffer: {type: 'read-only-storage'}},
          {binding: 3, buffer: {type: 'storage'}},
          {binding: 4, buffer: {type: 'storage'}},
          {binding: 6, buffer: {type: 'storage'}},
          ...(interactions ? [{binding: 2, buffer: {type: 'read-only-storage'}},
            {binding: 5, buffer: {type: 'storage'}}] : []),
        ].map(entry => ({...entry, visibility: GPUShaderStage.COMPUTE})),
      });
      bindings = device.createBindGroup({
        layout: bindLayout,
        entries: [
          {binding: 0, resource: {buffer: uniforms, size: frameBytes}},
          {binding: 1, resource: motion},
          {binding: 3, resource: {buffer: pool}},
          {binding: 4, resource: {buffer: order}},
          {binding: 6, resource: {buffer: args}},
          ...(interactions ? [{binding: 2, resource: {buffer: rules}},
            {binding: 5, resource: {buffer: events}}] : []),
        ],
      });
      const layout = device.createPipelineLayout({bindGroupLayouts: [bindLayout]});
      pipelines = Promise.all(names.map(async (entryPoint, i) => {
        const module = device.createShaderModule({label: entryPoint, code: sources[i]});
        return device.createComputePipelineAsync({layout, compute: {module, entryPoint}});
      }));
    } finally {
      validation = device.popErrorScope();
      memory = device.popErrorScope();
    }
    const [compiled, invalid, exhausted] = await Promise.all([pipelines, validation, memory]);
    if (invalid || exhausted) throw Error((invalid ?? exhausted).message);
    check();
    const [step, keys, histogram, prefix, scatter, indirect, interact] = compiled;

    function setInteractions(config = {}) {
      check();
      if (!interactions) throw Error('Create a batch with interactions enabled first');
      const plan = planInteractions(capacity, maxTriangles, config, moving);
      const enabled = plan.shape[2] || plan.shape[3];
      if (enabled) device.queue.writeBuffer(rules, 0, plan.data);
      shape = enabled ? plan.shape : null;
      poses = enabled ? plan.motion : null;
      reset();
    }

    function setMovingCollider(before, after) {
      check();
      if (!moving || !shape?.[3] || (!Array.isArray(before) && !(before instanceof Float32Array)) ||
          (!Array.isArray(after) && !(after instanceof Float32Array)) ||
          before.length !== 9 * shape[3] || before.length !== after.length)
        throw RangeError('Enable moving and match the installed triangle count in both poses');
      refit(poses, shape[3], shape[6], before, after);
      device.queue.writeBuffer(rules, firstTriangle * 16, poses.subarray(firstTriangle * 4));
      pending = true;
    }

    function reset() {
      check();
      pending = false;
      device.queue.writeBuffer(args, 0, emptyDraw);
      tick = 0;
    }

    function load(data) {
      check();
      if (!(data instanceof Float32Array) || data.length % 16 || data.length > (shape?.[0] ?? capacity) * 16)
        throw RangeError('Expected up to the root count of records of 16 float32 values each');
      const slots = new Float32Array(capacity * 16);
      slots.set(data);
      for (let i = data.length; i < slots.length; i += 16) slots[i + 3] = -1;
      if (!slots.every(Number.isFinite)) throw RangeError('Particle records must be finite');
      for (let i = 0; i < data.length; i += 16) {
        const age = slots[i + 3];
        if (age >= 0 && (age >= slots[i + 7] || slots[i + 11] < 2 ** -126))
          throw RangeError('Live particles need age below lifetime and positive radius');
      }
      device.queue.writeBuffer(args, 0, emptyDraw);
      tick = 0;
      if (slots.length) {
        if (shape) device.queue.writeBuffer(events, 0, new Uint32Array((moving ? 8 : 4) * capacity));
        device.queue.writeBuffer(pool, 0, slots);
        tick = 1; // Loaded records replace the initial tick. Tick 1 would clear them.
      }
    }

    function run(input = {}) {
      check();
      const steps = pack(constants, capacity, dt, field?.field, input);
      if (tick + steps > 2 ** 22)
        throw RangeError('Reset the particle batch before exceeding its float clock range');
      if (!capacity || (!tick && !steps)) return;
      if (shape) {
        constants.set(shape, 40);
        constants[45] = (constants[71] & 4) ? 1 : 0;
        constants[71] &= ~4; // The swept test handles the floor with the mesh.
      } else {
        constants.fill(0, 40, 47);
      }
      const count = Math.max(steps, 1);
      const strideFloats = stride / 4;
      for (let i = 0; i < count + digits - 1; i++) {
        const start = i * strideFloats;
        if (i) constants.copyWithin(start, 0, frameBytes / 4);
        constants[start + 8] = (tick + Math.min(i + 1, steps)) * dt;
        constants[start + 76] = Math.max(0, i - count + 1);
        constants[start + 47] = moving ? (pending && steps && !i ? 2 : 1) : 0;
      }

      const encoder = device.createCommandEncoder();
      const pass = encoder.beginComputePass({label: 'Particle simulation and depth order'});
      for (let i = 0; i < count; i++) {
        pass.setPipeline(steps ? (shape ? interact : step) : keys);
        pass.setBindGroup(0, bindings, offsets, i, 1);
        pass.dispatchWorkgroups(groups);
      }
      for (let i = 0; i < digits; i++) {
        if (i) pass.setBindGroup(0, bindings, offsets, count - 1 + i, 1);
        pass.setPipeline(histogram);
        pass.dispatchWorkgroups(groups);
        pass.setPipeline(prefix);
        pass.dispatchWorkgroups(1);
        pass.setPipeline(scatter);
        pass.dispatchWorkgroups(groups);
      }
      pass.setPipeline(indirect);
      pass.dispatchWorkgroups(1);
      pass.end();
      const command = encoder.finish();
      device.queue.writeBuffer(uniforms, 0, constants.buffer, 0, (count + digits - 1) * stride);
      device.queue.submit([command]);
      tick += steps;
      if (steps) pending = false;
    }

    return {
      pool, order, args, capacity, dt, run, load, reset, dispose,
      setInteractions, setMovingCollider,
      get roots() { return shape?.[0] ?? capacity; },
      get events() { return shape ? events : null; },
      bytes: resources.reduce((sum, buffer) => sum + buffer.size, 0),
      get tick() { return tick; },
      get disposed() { return closed; },
      draw(pass) {
        check();
        pass.drawIndirect(args, 0);
      },
    };
  } catch (error) {
    dispose();
    throw error;
  }
}
