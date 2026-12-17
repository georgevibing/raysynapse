// One page per run. Only instrument this page's preinitialised device.
const passes = ['Reflective shadow map', 'Opaque and transparent', 'Temporal resolve'];

// The fixed-size studio retains its buffers and textures for the entire run.
// Count payload bytes, excluding the canvas, probe buffers and driver overhead.
function trackPayload(gpu) {
  let bytes = 0;
  const buffer = gpu.createBuffer.bind(gpu);
  const texture = gpu.createTexture.bind(gpu);
  gpu.createBuffer = (desc) => {
    const result = buffer(desc);
    bytes += result.size;
    return result;
  };
  gpu.createTexture = (desc) => {
    const result = texture(desc);
    const bc7 = result.format === 'bc7-rgba-unorm' || result.format === 'bc7-rgba-unorm-srgb';
    const stride = bc7
      ? 16
      : { rgba8unorm: 4, 'rgba8unorm-srgb': 4, rgba16float: 8, depth32float: 4 }[result.format];
    if (!stride || result.dimension !== '2d')
      throw new Error(`Unhandled studio texture ${result.format}`);
    const layers = result.depthOrArrayLayers * result.sampleCount;
    for (let mip = 0; mip < result.mipLevelCount; ++mip) {
      const width = Math.max(1, result.width >> mip);
      const height = Math.max(1, result.height >> mip);
      // The final 2x2 and 1x1 levels still occupy one complete BC7 block each.
      const units = bc7 ? Math.ceil(width / 4) * Math.ceil(height / 4) : width * height;
      bytes += units * layers * stride;
    }
    return result;
  };
  return () => bytes;
}

function reader(gpu, size) {
  const buffer = gpu.createBuffer({
    size,
    usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST,
  });
  const create = gpu.createCommandEncoder.bind(gpu);
  return async (encode, decode) => {
    const encoder = create();
    encode(encoder, buffer);
    gpu.queue.submit([encoder.finish()]);
    await buffer.mapAsync(GPUMapMode.READ);
    try {
      return decode(buffer.getMappedRange());
    } finally {
      buffer.unmap();
    }
  };
}

export function captureProbe(gpu, canvas) {
  const { width, height } = canvas;
  const bytesPerRow = Math.ceil((width * 4) / 256) * 256;
  const read = reader(gpu, bytesPerRow * height);
  return () => {
    // Copy before yielding to the browser. Presentation expires the current texture.
    const texture = canvas.getContext('webgpu').getCurrentTexture();
    if (texture.format !== 'bgra8unorm' || texture.width !== width || texture.height !== height) {
      throw new Error('Expected the fixed BGRA8 studio surface');
    }
    return read(
      (encoder, buffer) =>
        encoder.copyTextureToBuffer({ texture }, { buffer, bytesPerRow }, { width, height }),
      (data) => {
        const bytes = new Uint8Array(data);
        const rows = [];
        for (let y = 0; y < height; ++y) {
          const row = bytes.subarray(y * bytesPerRow, y * bytesPerRow + width * 4);
          for (let i = 0; i < row.length; i += 4) {
            const b = row[i];
            row[i] = row[i + 2];
            row[i + 2] = b;
          }
          rows.push(String.fromCharCode(...row));
        }
        return { rgba: btoa(rows.join('')) };
      },
    );
  };
}

function timingProbe(gpu, pages) {
  const count = 2 * passes.length;
  const size = count * BigUint64Array.BYTES_PER_ELEMENT;
  const querySet = gpu.createQuerySet({ type: 'timestamp', count });
  const result = gpu.createBuffer({
    size,
    usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC,
  });
  const read = reader(gpu, size);
  const create = gpu.createCommandEncoder.bind(gpu);
  let pass = 0,
    pageStarted = false;
  gpu.createCommandEncoder = (options) => {
    const encoder = create(options);
    const begin = encoder.beginRenderPass.bind(encoder);
    encoder.beginRenderPass = (desc) => {
      // Optional depth pages precede the reflective shadow map. Include
      // the entire batch in the existing lighting interval.
      if (pages && pass === 0 && desc.label === 'Shadow page') {
        if (pageStarted) return begin(desc);
        pageStarted = true;
        return begin({ ...desc, timestampWrites: { querySet, beginningOfPassWriteIndex: 0 } });
      }
      if (pass >= passes.length || desc.label !== passes[pass]) {
        throw new Error(`Unexpected studio pass ${pass} (${desc.label})`);
      }
      const index = 2 * pass++;
      return begin({
        ...desc,
        timestampWrites: {
          querySet,
          ...(index || !pageStarted ? { beginningOfPassWriteIndex: index } : {}),
          endOfPassWriteIndex: index + 1,
        },
      });
    };
    return encoder;
  };
  return () => {
    if (pass !== passes.length) throw new Error(`Missing timestamp for ${passes[pass]}`);
    pass = 0;
    pageStarted = false;
    return read(
      (encoder, buffer) => {
        encoder.resolveQuerySet(querySet, 0, count, result, 0);
        encoder.copyBufferToBuffer(result, 0, buffer, 0, size);
      },
      (data) => {
        const ticks = new BigUint64Array(data);
        // Short passes can quantise to zero. Never average in a clock reset.
        if (ticks.some((t, i) => i && t < ticks[i - 1]))
          throw new Error('WebGPU timestamps reversed');
        const ms = (start, end) => Number(ticks[end] - ticks[start]) / 1e6;
        return { lightMs: ms(0, 1), sceneMs: ms(2, 3), resolveMs: ms(4, 5), gpuMs: ms(0, 5) };
      },
    );
  };
}

export function createBenchmark(gpu, canvas, module, mode, errors, pages = false) {
  if (!['capture', 'control', 'timing'].includes(mode)) throw new Error('Invalid benchmark mode');
  const capture = mode === 'capture' && captureProbe(gpu, canvas);
  const timing = mode === 'timing' && timingProbe(gpu, pages);
  const payload = trackPayload(gpu);
  let submissions = 0;
  const submit = gpu.queue.submit.bind(gpu.queue);
  gpu.queue.submit = (commands) => {
    submit(commands);
    submissions++;
  };
  let busy = false;
  return async (shot, seconds, requestedMode) => {
    if (requestedMode !== mode || busy)
      throw new Error('Use one benchmark mode and await each frame');
    if (
      !Number.isInteger(shot) ||
      shot < 0 ||
      shot === 13 ||
      shot >= 32 ||
      !Number.isFinite(seconds)
    ) {
      throw new Error('Expected a fixed-size lighting shot and finite pose time');
    }
    if (errors.length) throw new Error(errors.join('\n'));
    busy = true;
    try {
      submissions = 0;
      const start = performance.now();
      const ok = module._drawAdvanced(shot, seconds);
      const cpuMs = performance.now() - start;
      if (!ok || submissions !== 1) throw new Error('Studio failed to submit exactly one frame');
      if (capture) {
        const pixels = await capture();
        if (errors.length) throw new Error(errors.join('\n'));
        return pixels;
      }
      await gpu.queue.onSubmittedWorkDone();
      const wallMs = performance.now() - start;
      const times = timing ? await timing() : {};
      if (errors.length) throw new Error(errors.join('\n'));
      const heapBytes = (module.HEAPU8 ?? module.HEAPF32).byteLength;
      return { cpuMs, wallMs, ...times, heapBytes, videoBytes: payload() };
    } finally {
      busy = false;
    }
  };
}
