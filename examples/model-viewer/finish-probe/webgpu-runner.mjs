import {
  MODE_AREA,
  MODE_BLOOM,
  MODE_COLOUR,
  PARAMS_BYTE_LENGTH,
  requireFourLanes,
  buildBloomField,
  buildSwatchField,
  buildUniformBuffer,
  extractFieldRGB,
  extractPixelRGB,
  extractPixelUnorm8,
} from './harness.mjs';

async function readStagingBuffer(staging, TypedArrayCtor) {
  await staging.mapAsync(GPUMapMode.READ);
  const copy = new TypedArrayCtor(staging.getMappedRange().slice(0));
  staging.unmap();
  return copy;
}

export async function runWebGpuProbe({
  wgsl, vertex, fragment,
  colourCases,
  bloomCases,
  dimensions,
  exposure,
  finish, coverageBloom, coverageInput,
}) {
  if (!navigator.gpu) {
    throw new Error('WebGPU (navigator.gpu) is unavailable in this browser context.');
  }
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
  if (!adapter) {
    throw new Error('navigator.gpu.requestAdapter returned null.');
  }
  const info = adapter.info ?? {};
  const isFallbackAdapter = info.isFallbackAdapter ?? adapter.isFallbackAdapter;
  if (isFallbackAdapter !== false || info.vendor !== 'nvidia') {
    throw new Error('An identifiable hardware NVIDIA adapter is required.');
  }
  const device = await adapter.requestDevice();
  const uncapturedErrors = [];
  device.addEventListener('uncapturederror', (event) => {
    uncapturedErrors.push(event.error?.message || String(event.error));
  });
  device.pushErrorScope('validation');
  device.pushErrorScope('internal');

  try {
    const compile = async (label, code) => {
      const module = device.createShaderModule({ label, code });
      const { messages } = await module.getCompilationInfo();
      const errors = messages.filter(m => m.type === 'error');
      if (errors.length) throw Error(label + ': ' + errors.map(m => m.lineNum + ': ' + m.message).join('\n'));
      return module;
    };
    const [vs, ps, cs] = await Promise.all([
      compile('vsField', vertex), compile('psField', fragment), compile('csProbe', wgsl),
    ]);
    const format = 'rgba16float', sampleCount = 4;
    const raster = await device.createRenderPipelineAsync({
      layout: 'auto',
      vertex: { module: vs, entryPoint: 'vsField' },
      fragment: { module: ps, entryPoint: 'psField', targets: [{ format }, { format }] },
      multisample: { count: sampleCount },
    });
    const pipeline = await device.createComputePipelineAsync({
      layout: 'auto', compute: { module: cs, entryPoint: 'csProbe' },
    });

    const { width, height } = dimensions;
    const pixelCount = width * height;
    const vec4Bytes = pixelCount * 16;
    const workgroupsX = Math.ceil(width / 8);
    const workgroupsY = Math.ceil(height / 8);

    const makeBuffer = (size, usage) => device.createBuffer({ size, usage });
    const paramsBuf = makeBuffer(PARAMS_BYTE_LENGTH, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
    const fieldBuf = makeBuffer(vec4Bytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
    const outLinearBuf = makeBuffer(vec4Bytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
    const outDisabledBuf = makeBuffer(vec4Bytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
    const outFinishedBuf = makeBuffer(vec4Bytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
    const outBloomBuf = makeBuffer(vec4Bytes, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);

    const readLinear = makeBuffer(vec4Bytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    const readDisabled = makeBuffer(vec4Bytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    const readFinished = makeBuffer(vec4Bytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    const readBloom = makeBuffer(vec4Bytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);

    const targets = ['radiance', 'sample tag'].map(label => device.createTexture({
      label, size: [width,height], format, sampleCount,
      usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING,
    }));
    const views = targets.map(texture => texture.createView());
    const inputs = device.createBindGroup({
      layout: raster.getBindGroupLayout(0),
      entries: [{ binding: 0, resource: { buffer: fieldBuf } }, { binding: 1, resource: { buffer: paramsBuf } }],
    });
    const bindGroup = device.createBindGroup({
      layout: pipeline.getBindGroupLayout(0),
      entries: [
        { binding: 0, resource: { buffer: paramsBuf } },
        { binding: 1, resource: views[0] }, { binding: 2, resource: views[1] },
        { binding: 3, resource: { buffer: outLinearBuf } }, { binding: 4, resource: { buffer: outDisabledBuf } },
        { binding: 5, resource: { buffer: outFinishedBuf } }, { binding: 6, resource: { buffer: outBloomBuf } },
      ],
    });
    let verifiedLanePixels = 0;
    function encode(field, params, copies, vertices = 3) {
      device.queue.writeBuffer(paramsBuf, 0, params);
      device.queue.writeBuffer(fieldBuf, 0, field);
      const encoder = device.createCommandEncoder();
      const draw = encoder.beginRenderPass({
        colorAttachments: views.map(view => ({view, clearValue: [0,0,0,0], loadOp: 'clear', storeOp: 'store'})),
      });
      draw.setPipeline(raster);
      draw.setBindGroup(0, inputs);
      draw.draw(vertices);
      draw.end();
      const pass = encoder.beginComputePass();
      pass.setPipeline(pipeline);
      pass.setBindGroup(0, bindGroup);
      pass.dispatchWorkgroups(workgroupsX, workgroupsY, 1);
      pass.end();
      for (const [src, dst] of copies) encoder.copyBufferToBuffer(src, 0, dst, 0, vec4Bytes);
      device.queue.submit([encoder.finish()]);
    }

    const colourUniforms = buildUniformBuffer({ width, height, mode: MODE_COLOUR, finish, exposure, coverageBloom, coverageInput });
    const colourReadbacks = [];
    for (const swatch of colourCases) {
      const field = buildSwatchField(swatch.inputLinear, width, height);
      encode(field, colourUniforms, [
        [outLinearBuf, readLinear], [outDisabledBuf, readDisabled], [outFinishedBuf, readFinished],
      ]);
      const [linearData, disabledData, finishedData] = await Promise.all([
        readStagingBuffer(readLinear, Float32Array),
        readStagingBuffer(readDisabled, Uint32Array),
        readStagingBuffer(readFinished, Uint32Array),
      ]);
      requireFourLanes(linearData, pixelCount);
      verifiedLanePixels += pixelCount;
      const [cx, cy] = swatch.coord;
      colourReadbacks.push({
        id: swatch.id,
        coord: swatch.coord,
        inputLinear: swatch.inputLinear,
        disabledLinear: extractPixelRGB(linearData, cx, cy, width),
        disabledEncoded: extractPixelUnorm8(disabledData, cx, cy, width),
        finishedEncoded: extractPixelUnorm8(finishedData, cx, cy, width),
      });
    }

    const area = bloomCases[0].kind === 'area';
    const bloomUniforms = buildUniformBuffer({ width, height, mode: area ? MODE_AREA : MODE_BLOOM, finish, exposure, coverageBloom, coverageInput });
    const bloomReadbacks = [];
    for (const item of bloomCases) {
      const field = buildBloomField(item, width, height);
      encode(field, bloomUniforms, [[outBloomBuf, readBloom]], area ? 9 : 3);
      const bloomData = await readStagingBuffer(readBloom, Float32Array);
      requireFourLanes(bloomData, pixelCount);
      verifiedLanePixels += pixelCount;
      bloomReadbacks.push({
        id: item.id,
        kind: item.kind,
        coord: item.coord,
        inputLinear: item.inputLinear,
        linearRGB: extractFieldRGB(bloomData, width, height),
      });
    }

    const internalError = await device.popErrorScope();
    const validationError = await device.popErrorScope();
    if (validationError) throw new Error(`WebGPU validation error: ${validationError.message}`);
    if (internalError) throw new Error(`WebGPU internal error: ${internalError.message}`);
    if (uncapturedErrors.length) {
      throw new Error(`Uncaptured WebGPU error(s): ${uncapturedErrors.join('; ')}`);
    }

    return {
      sampleCount: targets[0].sampleCount, verifiedLanePixels,
      adapterInfo: {
        vendor: info.vendor ?? '',
        architecture: info.architecture ?? '',
        device: info.device ?? '',
        description: info.description ?? '',
        isFallbackAdapter,
      },
      colourReadbacks,
      bloomReadbacks,
    };
  } finally {
    device.destroy();
  }
}
