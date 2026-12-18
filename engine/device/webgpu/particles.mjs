// WebGPU companion to device/particles.hpp. The caller owns the render pass.
const kernels = ['Step', 'Keys', 'Histogram', 'Prefix', 'Scatter', 'Indirect'];
const frameBytes = 320, maxSteps = 8, digits = 8;
const zero3 = [0, 0, 0], zero4 = [0, 0, 0, 0];
const emptyDraw = new Uint32Array(4);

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

export async function createParticleBatch(device, {
  capacity, dt = 1 / 60, loadShader = fetchShader, flow,
}) {
  integer('capacity', capacity, 65536);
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
    const sources = await Promise.all(names.map(name => loadShader(name)));
    check();
    let pool, order, args, uniforms, bindings, pipelines;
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
      const bindLayout = device.createBindGroupLayout({
        entries: [
          {binding: 0, buffer: {type: 'uniform', hasDynamicOffset: true, minBindingSize: frameBytes}},
          {binding: 1, buffer: {type: 'read-only-storage'}},
          {binding: 3, buffer: {type: 'storage'}},
          {binding: 4, buffer: {type: 'storage'}},
          {binding: 6, buffer: {type: 'storage'}},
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
    const [step, keys, histogram, prefix, scatter, indirect] = compiled;

    function reset() {
      check();
      device.queue.writeBuffer(args, 0, emptyDraw);
      tick = 0;
    }

    function load(data) {
      check();
      if (!(data instanceof Float32Array) || data.length % 16 || data.length > capacity * 16)
        throw RangeError('Expected up to capacity records of 16 float32 values each');
      const slots = new Float32Array(capacity * 16);
      slots.set(data);
      for (let i = data.length; i < slots.length; i += 16) slots[i + 3] = -1;
      if (!slots.every(Number.isFinite)) throw RangeError('Particle records must be finite');
      for (let i = 0; i < data.length; i += 16) {
        const age = slots[i + 3];
        if (age >= 0 && (age >= slots[i + 7] || slots[i + 11] < 2 ** -126))
          throw RangeError('Live particles need age below lifetime and positive radius');
      }
      reset();
      if (slots.length) {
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
      const count = Math.max(steps, 1);
      const strideFloats = stride / 4;
      for (let i = 0; i < count + digits - 1; i++) {
        const start = i * strideFloats;
        if (i) constants.copyWithin(start, 0, frameBytes / 4);
        constants[start + 8] = (tick + Math.min(i + 1, steps)) * dt;
        constants[start + 76] = Math.max(0, i - count + 1);
      }

      const encoder = device.createCommandEncoder();
      const pass = encoder.beginComputePass({label: 'Particle simulation and depth order'});
      for (let i = 0; i < count; i++) {
        pass.setPipeline(steps ? step : keys);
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
    }

    return {
      pool, order, args, capacity, dt, run, load, reset, dispose,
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
