export const PROBE_WIDTH = 21;
export const PROBE_HEIGHT = 16;
export const PARAMS_BYTE_LENGTH = 112;
export const MODE_COLOUR = 0;
export const MODE_BLOOM = 1;
export const MODE_AREA = 2;

export function buildUniformBuffer({
  width = PROBE_WIDTH,
  height = PROBE_HEIGHT,
  mode = MODE_COLOUR,
  finish,
  exposure = 1,
  coverageBloom = false,
  coverageInput = false,
}) {
  if (!Number.isInteger(width) || width <= 0 || !Number.isInteger(height) || height <= 0) {
    throw new RangeError('width and height must be positive integers');
  }
  if (mode !== MODE_COLOUR && mode !== MODE_BLOOM && mode !== MODE_AREA) {
    throw new RangeError(`Unsupported probe mode: ${mode}`);
  }
  if (!finish || typeof finish !== 'object') {
    throw new RangeError('finish object is required');
  }
  if (typeof finish.filmic !== 'boolean' || ![finish.temperature, finish.contrast, finish.saturation,
    finish.bloom, exposure].every(Number.isFinite) || exposure !== 1 || (finish.debug ?? 0) !== 0)
    throw new RangeError('Expected finite finish controls, no debug view and unity exposure');
  const buffer = new ArrayBuffer(PARAMS_BYTE_LENGTH);
  const f32 = new Float32Array(buffer);
  f32.set([width, height, mode, mode === MODE_BLOOM && (coverageBloom || coverageInput) ? 1 : 0]);
  f32[4] = finish.filmic ? 1 : 0;
  f32[5] = finish.temperature;
  f32[6] = finish.contrast;
  f32[7] = finish.saturation;
  f32[8] = finish.bloom;
  f32[9] = finish.debug ?? 0;
  f32[10] = coverageBloom ? 2 : 1;
  f32[15] = exposure;
  f32[27] = 1; // sceneUnits attachment scale
  return buffer;
}

export function buildSwatchField(inputLinear, width = PROBE_WIDTH, height = PROBE_HEIGHT) {
  if (!Array.isArray(inputLinear) || inputLinear.length !== 3) {
    throw new RangeError('inputLinear must be [r, g, b]');
  }
  const data = new Float32Array(width * height * 4);
  const [r, g, b] = inputLinear;
  for (let i = 0; i < width * height; i++) {
    const o = i * 4;
    data[o] = r;
    data[o + 1] = g;
    data[o + 2] = b;
    data[o + 3] = 1;
  }
  return data;
}

export function buildBloomField(caseDef, width = PROBE_WIDTH, height = PROBE_HEIGHT) {
  if (!caseDef || !Array.isArray(caseDef.inputLinear) || caseDef.inputLinear.length !== 3) {
    throw new RangeError('Invalid bloom case definition');
  }
  if (caseDef.kind === 'area') {
    const data = new Float32Array(width * height * 4);
    data.set([...caseDef.coord, caseDef.size, caseDef.inputLinear[0]]);
    return data;
  }
  if (caseDef.kind === 'empty') return new Float32Array(width * height * 4);
  if (caseDef.kind === 'constant') {
    return buildSwatchField(caseDef.inputLinear, width, height);
  }
  const [cx, cy] = caseDef.coord;
  if (
    typeof cx !== 'number' || !Number.isFinite(cx) || cx < 0 || cx > width - 1 ||
    typeof cy !== 'number' || !Number.isFinite(cy) || cy < 0 || cy > height - 1
  ) {
    throw new RangeError(`Bloom coordinate [${cx}, ${cy}] out of bounds for ${width}x${height}`);
  }
  const data = new Float32Array(width * height * 4);
  const [r, g, b] = caseDef.inputLinear;
  for (let y = Math.floor(cy); y <= Math.ceil(cy); y++) {
    for (let x = Math.floor(cx); x <= Math.ceil(cx); x++) {
      const weight = (1 - Math.abs(cx - x)) * (1 - Math.abs(cy - y));
      const o = (y * width + x) * 4;
      data[o] += r * weight;
      data[o + 1] += g * weight;
      data[o + 2] += b * weight;
      data[o + 3] = weight; // Actual covered area of this unit square, independent of RGB.
    }
  }
  return data;
}

export function extractPixelRGB(float4Data, x, y, width = PROBE_WIDTH) {
  const o = (y * width + x) * 4;
  const rgb = [float4Data[o], float4Data[o + 1], float4Data[o + 2]];
  if (!rgb.every(Number.isFinite)) throw new RangeError('Invalid RGB readback');
  return rgb;
}

export function extractPixelUnorm8(uint4Data, x, y, width = PROBE_WIDTH) {
  const o = (y * width + x) * 4;
  const rgb = [uint4Data[o], uint4Data[o + 1], uint4Data[o + 2]];
  for (const code of rgb) {
    if (!Number.isInteger(code) || code < 0 || code > 255) {
      throw new RangeError(`Expected UNORM8 code in [0, 255], got ${code}`);
    }
  }
  return rgb.map((code) => code / 255);
}

export function extractFieldRGB(float4Data, width = PROBE_WIDTH, height = PROBE_HEIGHT) {
  const count = width * height;
  if (float4Data.length < count * 4) {
    throw new RangeError(`Expected at least ${count * 4} floats, got ${float4Data.length}`);
  }
  const rgb = new Array(count * 3);
  for (let i = 0; i < count; i++) {
    const src = i * 4;
    const dst = i * 3;
    rgb[dst] = float4Data[src];
    rgb[dst + 1] = float4Data[src + 1];
    rgb[dst + 2] = float4Data[src + 2];
  }
  return rgb;
}

export function requireFourLanes(values, pixelCount) {
  if (values.length !== 4 * pixelCount) throw Error('Incomplete lane readback');
  for (let i = 0; i < pixelCount; ++i) {
    if (values[4*i + 3] !== 0x4321) throw Error('Missing 4x raster sample at pixel ' + i);
  }
}

export function assembleProbePayload({ reference, device, colourReadbacks, bloomReadbacks }) {
  if (!reference || reference.schemaVersion !== 2) {
    throw new RangeError('Expected schema version 2 reference suite');
  }
  if (!device || device.backend !== 'webgpu' || device.isFallbackAdapter !== false) {
    throw new RangeError('Expected non-fallback WebGPU hardware provenance');
  }
  if (typeof device.adapter !== 'string' || !/\bRTX 4090\b/i.test(device.adapter)) {
    throw new RangeError('Expected an RTX 4090 adapter');
  }
  if (typeof device.driver !== 'string' || !device.driver.trim()) {
    throw new RangeError('device.driver must be a non-empty string');
  }
  if (typeof device.browser !== 'string' || !device.browser.trim()) {
    throw new RangeError('device.browser must be a non-empty string');
  }
  if (typeof device.revision !== 'string' || !/^[a-f0-9]{40}$/.test(device.revision)) {
    throw new RangeError('device.revision must be a 40-character lowercase hex string');
  }
  for (const key of ['shaderSha256', 'playerSha256']) {
    if (typeof device[key] !== 'string' || !/^[a-f0-9]{64}$/.test(device[key])) {
      throw new RangeError(`device.${key} must be a 64-character lowercase hex string`);
    }
  }
  if (device.samples !== 4 || device.harness !== 'msaa4-raster-compute' || device.verifiedLanePixels !==
      (colourReadbacks.length + bloomReadbacks.length) * reference.dimensions.width * reference.dimensions.height)
    throw new RangeError('Expected verified four-sample raster attachments');
  if (colourReadbacks.length !== Object.values(reference.colour).flat().length ||
      bloomReadbacks.length !== Object.values(reference.bloom).flat().length)
    throw new RangeError('Incomplete colour or bloom readbacks');
  return {
    schemaVersion: reference.schemaVersion,
    dimensions: {
      width: reference.dimensions.width,
      height: reference.dimensions.height,
    },
    exposure: reference.exposure,
    finish: { ...reference.finish },
    device: { ...device },
    colourReadbacks,
    bloomReadbacks,
  };
}
