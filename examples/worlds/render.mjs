import createFlight from "./flight.mjs";

const climates = ["heliopause", "choir", "meridian"];
const colour = "rgba16float";
const depth = "depth24plus";

async function shader(path, signal) {
  const response = await fetch(new URL(path, import.meta.url), {signal});
  if (!response.ok) throw new Error("Could not load the scene. Check your connection.");
  return response.text();
}

async function shaderModule(device, code, label) {
  const module = device.createShaderModule({code, label});
  const errors = (await module.getCompilationInfo()).messages.filter(m => m.type === "error");
  if (errors.length) throw new Error(errors.map(m => label+" "+m.lineNum+": "+m.message).join("\n"));
  return module;
}

function bindings(device, pipeline, ...resources) {
  return device.createBindGroup({
    layout: pipeline.getBindGroupLayout(0),
    entries: resources.map((resource, binding) => ({resource, binding}))
  });
}

// The gate adds instanced, solid hardware over its traced depth surface.
// Keep generation and vertex data out of the other two flights.
async function machinery(device, module, signal) {
  const {foundry} = await import("./foundry.mjs");
  signal?.throwIfAborted();
  const {vertices,batches} = foundry();
  const buffer = data => {
    const gpu = device.createBuffer({size: data.byteLength, usage: GPUBufferUsage.VERTEX, mappedAtCreation: true});
    new Float32Array(gpu.getMappedRange()).set(data);
    gpu.unmap();
    return gpu;
  };
  const instances = [];
  for (const batch of batches) {
    const step = 2*Math.PI/batch.sectors;
    batch.first = instances.length/2;
    for (let i=0; i<batch.sectors; i++) instances.push(step*i,step*batch.rotation);
  }
  const shape = buffer(vertices);
  const motion = buffer(new Float32Array(instances));
  const pipeline = await device.createRenderPipelineAsync({
    label: "Drive hardware", layout: "auto",
    vertex: {module, entryPoint:"mount", buffers: [
      {arrayStride:28, attributes:[
        {shaderLocation:0, offset:0, format:"float32x3"},
        {shaderLocation:1, offset:12, format:"float32x3"},
        {shaderLocation:2, offset:24, format:"float32"}
      ]},
      {arrayStride:8, stepMode:"instance", attributes:[{shaderLocation:3, offset:0, format:"float32x2"}]}
    ]},
    fragment: {module, entryPoint:"alloy", targets:[{format:colour,
      blend: {color: {srcFactor:"src-alpha",dstFactor:"one-minus-src-alpha"}, alpha:{}}}]},
    depthStencil: {format:depth, depthWriteEnabled:true, depthCompare:"less"}
  });
  return {pipeline, draw(pass, group) {
    pass.setPipeline(pipeline);
    pass.setBindGroup(0,group);
    pass.setVertexBuffer(0,shape);
    pass.setVertexBuffer(1,motion);
    for(const {count,sectors,start,first} of batches) pass.draw(count,sectors,start,first);
  }};
}

async function pipelines(device, id, format, shaders, signal) {
  const [scene, drift, lens] = await Promise.all([
    shaderModule(device, shaders[0]+"\n"+shaders[1], id),
    shaderModule(device, shaders[2], "Airborne geometry"),
    shaderModule(device, shaders[3], "Optics")
  ]);
  signal?.throwIfAborted();
  const screen = (label, module, vs, fs, output, options = {}, constants = {}) =>
    device.createRenderPipelineAsync({
      label, layout: "auto",
      vertex: {module, entryPoint: vs},
      fragment: {module, entryPoint: fs, targets: [{format: output}], constants},
      ...options
    });
  const blend = {srcFactor: "src-alpha", dstFactor: "one-minus-src-alpha"};
  return Promise.all([
    screen(id, scene, "rsVertex", "rsFragment", colour, {
      depthStencil: {format: depth, depthWriteEnabled: true, depthCompare: "always"}
    }),
    device.createRenderPipelineAsync({
      label: "Drift", layout: "auto",
      vertex: {module: drift, entryPoint: "wind", constants: {climate: climates.indexOf(id)}},
      fragment: {module: drift, entryPoint: "glint",
        targets: [{format: colour, blend: {color: blend, alpha: {}}}]},
      depthStencil: {format: depth, depthWriteEnabled: false, depthCompare: "less"}
    }),
    screen("Bright regions", lens, "triangle", "reduce", colour, {}, {extract: true}),
    screen("Scatter", lens, "triangle", "reduce", colour),
    screen("Lens", lens, "triangle", "finish", format),
    id === "heliopause" ? machinery(device,scene,signal) : null
  ]);
}

// Each reduction reads a disjoint view of the previous level. Rebuild only
// on resize, including when a phone rotates while the flight is paused.
function targets(device, width, height, pipelines, sampler) {
  const [,, bright, reduce, finish] = pipelines;
  const texture = (label, format, w, h, mipLevelCount = 1) => device.createTexture({
    label, format, size: [w,h], mipLevelCount,
    usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING
  });
  const view = texture("Scene", colour, width, height);
  const surface = texture("Surface depth", depth, width, height);
  const w = Math.max(1,width >> 1), h = Math.max(1,height >> 1);
  const count = Math.min(5, Math.floor(Math.log2(Math.max(w,h))) + 1);
  const glow = texture("Lens scatter", colour, w, h, count);
  const image = view.createView();
  const z = surface.createView();
  const stages = [];
  let previous = image;
  for (let i=0; i<count; i++) {
    const next = glow.createView({baseMipLevel: i, mipLevelCount: 1});
    const filter = i ? reduce : bright;
    stages.push({filter, group: bindings(device, filter, previous, sampler), output: next});
    previous = next;
  }
  stages.push({filter: finish, group: bindings(device, finish, image, sampler, glow.createView())});
  return {width, height, image, z, stages, destroy() {
    view.destroy();
    surface.destroy();
    glow.destroy();
  }};
}

function drawPass(encoder, view, pipeline, group, z) {
  const pass = encoder.beginRenderPass({
    colorAttachments: [{view, loadOp: "clear", storeOp: "store"}],
    depthStencilAttachment: z && {view: z, depthClearValue: 1, depthLoadOp: "clear", depthStoreOp: "discard"}
  });
  pass.setPipeline(pipeline);
  pass.setBindGroup(0, group);
  pass.draw(3);
  return pass;
}

export async function createWorld(canvas, id, onFailure = console.error, signal) {
  if (!climates.includes(id)) throw new Error("Unknown world");
  const adapter = await navigator.gpu?.requestAdapter({powerPreference: "high-performance"});
  if (!adapter) throw new Error("WebGPU is unavailable. Try a current desktop browser with hardware acceleration.");
  signal?.throwIfAborted();
  const [core, {camera}, shaders] = await Promise.all([
    createFlight(), import("./"+id+".mjs"),
    Promise.all([id, "pass", "drift", "lens"].map(name => shader(name+".wgsl",signal)))
  ]);
  signal?.throwIfAborted();
  const device = await adapter.requestDevice();
  let closed = false, batch;
  device.lost.then(({message}) => {
    if (!closed) onFailure(new Error(message || "Lost the graphics device."));
  });
  device.onuncapturederror = ({error}) => onFailure(error);
  try {
    signal?.throwIfAborted();
    const context = canvas.getContext("webgpu");
    const format = navigator.gpu.getPreferredCanvasFormat();
    const passes = await pipelines(device, id, format, shaders, signal);
    signal?.throwIfAborted();
    const buffer = device.createBuffer({size: 224, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const frame = bindings(device, passes[0], {buffer});
    const wind = bindings(device, passes[1], {buffer});
    const machine = passes[5];
    const drive = machine && bindings(device,machine.pipeline,{buffer});
    const sampler = device.createSampler({minFilter: "linear", magFilter: "linear"});
    context.configure({device, format, alphaMode: "opaque"});
    return {
      camera, adapter, device,
      draw(t, pose = camera(t, canvas.width / canvas.height)) {
        const {width, height} = canvas;
        if (width !== batch?.width || height !== batch?.height) {
          batch?.destroy();
          batch = targets(device, width, height, passes, sampler);
        }
        // Use the same endpoint for animation, the mesh gear train and the
        // depth field when a scrub lands exactly at the end of the loop.
        const ptr = core._prepare(...pose.eye, ...pose.target, pose.fov, width, height, t % 18);
        device.queue.writeBuffer(buffer, 0, core.HEAPU8, ptr, 224);
        const encoder = device.createCommandEncoder();
        const render = drawPass(encoder, batch.image, passes[0], frame, batch.z);
        machine?.draw(render,drive);
        render.setPipeline(passes[1]);
        render.setBindGroup(0, wind);
        render.draw(24, id === "choir" ? 350 : 2300);
        render.end();
        for (const {filter, group, output} of batch.stages) {
          drawPass(encoder, output ?? context.getCurrentTexture().createView(), filter, group).end();
        }
        device.queue.submit([encoder.finish()]);
      },
      close() {
        closed = true;
        batch?.destroy();
        context.unconfigure();
        device.destroy();
      }
    };
  } catch (error) {
    closed = true;
    device.destroy();
    throw error;
  }
}
