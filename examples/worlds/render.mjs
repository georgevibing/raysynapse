import createFlight from "./flight.mjs";

async function shader(path) {
  const response = await fetch(new URL(path, import.meta.url));
  if (!response.ok) throw new Error("Could not load the scene. Check your connection.");
  return response.text();
}

export async function createWorld(canvas, id, onFailure = console.error, signal) {
  if (!["heliopause", "choir", "meridian"].includes(id)) throw new Error("Unknown world");
  const adapter = await navigator.gpu?.requestAdapter({ powerPreference: "high-performance" });
  if (!adapter) throw new Error("WebGPU is unavailable. Try a current desktop browser with hardware acceleration.");
  const [device, core, {camera}, pass, scene] = await Promise.all([
    adapter.requestDevice(), createFlight(), import("./" + id + ".mjs"),
    shader("pass.wgsl"), shader(id + ".wgsl")
  ]);
  let closed = false;
  device.lost.then(({message}) => {
    if (!closed) onFailure(new Error(message || "Lost the graphics device."));
  });
  device.onuncapturederror = ({error}) => onFailure(error);
  try {
    const context = canvas.getContext("webgpu");
    const format = navigator.gpu.getPreferredCanvasFormat();
    const module = device.createShaderModule({code: scene + "\n" + pass});
    const errors = (await module.getCompilationInfo()).messages.filter(m => m.type === "error");
    if (errors.length) throw new Error(errors.map(m => m.lineNum + ": " + m.message).join("\n"));
    const pipeline = await device.createRenderPipelineAsync({
      layout: "auto",
      vertex: {module, entryPoint: "rsVertex"},
      fragment: {module, entryPoint: "rsFragment", targets: [{format}]}
    });
    const buffer = device.createBuffer({size: 224, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST});
    const frame = device.createBindGroup({
      layout: pipeline.getBindGroupLayout(0), entries: [{binding: 0, resource: {buffer}}]
    });
    signal?.throwIfAborted();
    context.configure({device, format, alphaMode: "opaque"});
    return {
      camera, adapter, device,
      draw(t, pose = camera(t, canvas.width / canvas.height)) {
        const ptr = core._prepare(...pose.eye, ...pose.target, pose.fov, canvas.width, canvas.height, t);
        device.queue.writeBuffer(buffer, 0, core.HEAPU8, ptr, 224);
        const encoder = device.createCommandEncoder();
        const render = encoder.beginRenderPass({colorAttachments: [{
          view: context.getCurrentTexture().createView(), loadOp: "clear", storeOp: "store"
        }]});
        render.setPipeline(pipeline);
        render.setBindGroup(0, frame);
        render.draw(3);
        render.end();
        device.queue.submit([encoder.finish()]);
      },
      close() {
        closed = true;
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
