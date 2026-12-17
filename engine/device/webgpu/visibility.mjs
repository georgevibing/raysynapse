// Mirrors engine/device/visibility.hpp. The source buffer holds two float4s per
// slot, is writable by the caller, and stays resident between dispatches.
export async function createVisibility(device, uniform, source, layout, loadShader, timed = false) {
  const { maxBlocks, draws, profiles, words, lanes } = layout;
  if (!device.features.has('indirect-first-instance')) {
    throw Error('GPU visibility needs indirect-first-instance');
  }
  if (
    ![maxBlocks, draws, profiles].every((n) => Number.isInteger(n) && n > 0) ||
    maxBlocks > 32768 ||
    draws > 4096 ||
    profiles > draws ||
    words !== 136 ||
    lanes !== 128
  ) {
    throw Error('Invalid visibility allocation');
  }
  const modules = await Promise.all(
    ['classify', 'prefix', 'scatter'].map(async (name) => {
      const code = await loadShader(name);
      const module = device.createShaderModule({ code, label: `visibility-${name}` });
      const messages = (await module.getCompilationInfo()).messages.filter(
        (m) => m.type === 'error',
      );
      if (messages.length)
        throw Error(messages.map((m) => `${name} ${m.lineNum} ${m.message}`).join('\n'));
      return { module, entryPoint: `${name}Main` };
    }),
  );
  const usage = GPUBufferUsage;
  const allocate = (label, size, access = 0) =>
    device.createBuffer({ label, size, usage: usage.STORAGE | access });
  const blocks = allocate('Visibility spans and masks', maxBlocks * 32, usage.COPY_DST);
  const shapes = allocate('Visibility profiles', profiles * 96, usage.COPY_DST);
  const meshes = allocate('Visibility mesh catalogue', draws * 16, usage.COPY_DST);
  const scratch = allocate('Visibility ranks', maxBlocks * words * 4);
  const args = allocate(
    'Indexed draw arguments',
    draws * 20,
    usage.INDIRECT | (timed ? usage.COPY_SRC : 0),
  );
  const output = allocate('Visible instances', maxBlocks * lanes * 32, usage.VERTEX);
  const buffers = [uniform, source, blocks, shapes, meshes, scratch, args, output];
  const bindLayout = device.createBindGroupLayout({
    entries: buffers.map((_, binding) => ({
      binding,
      visibility: GPUShaderStage.COMPUTE,
      buffer: { type: binding === 0 ? 'uniform' : binding < 5 ? 'read-only-storage' : 'storage' },
    })),
  });
  // Separate camera buffers can share one source, work buffer and output when
  // each view consumes the previous dispatch before the next view starts.
  const groups = new WeakMap();
  function cameraGroup(camera) {
    if (!groups.has(camera)) {
      groups.set(
        camera,
        device.createBindGroup({
          layout: bindLayout,
          entries: buffers.map((buffer, binding) => ({
            binding,
            resource: { buffer: binding === 0 ? camera : buffer },
          })),
        }),
      );
    }
    return groups.get(camera);
  }
  const pipelineLayout = device.createPipelineLayout({ bindGroupLayouts: [bindLayout] });
  const pipes = await Promise.all(
    modules.map((compute) =>
      device.createComputePipelineAsync({ layout: pipelineLayout, compute }),
    ),
  );
  let active = 0,
    uploaded = 0,
    configured = false;

  return {
    bytes: buffers.slice(2).reduce((s, b) => s + b.size, 0),
    readbackBytes: timed ? args.size : 0,
    // Pass typed views from a validated C++ visibility::Plan. Each upload
    // consumes a snapshot so Wasm memory may grow again after this call.
    update(groups, prototypes, catalogue, masks = null) {
      if (
        !(groups instanceof Uint32Array) ||
        groups.length % 4 ||
        groups.length > maxBlocks * 4 ||
        (masks !== null &&
          (!(masks instanceof Uint32Array) || masks.length % 4 || masks.length > maxBlocks * 4)) ||
        prototypes.byteLength !== shapes.size ||
        (catalogue && catalogue.byteLength !== meshes.size) ||
        (!catalogue && !configured)
      )
        throw Error('Invalid visibility dispatch tables');
      // Convert 1-based mask IDs into absolute uint4 addresses in a temporary
      // view. Leave Wasm memory untouched so unchanged blocks compare equal.
      const count = (masks?.length ?? 0) / 4;
      const packed = count ? new Uint32Array(groups.length + masks.length) : groups;
      if (count) {
        packed.set(groups);
        packed.set(masks, groups.length);
      }
      for (let i = 3; i < groups.length; i += 4) {
        if (groups[i] > count) throw Error('Invalid visibility mask reference');
        if (groups[i]) packed[i] = groups.length / 4 + groups[i] - 1;
      }
      active = groups.length / 4;
      if (packed.length) device.queue.writeBuffer(blocks, 0, packed);
      device.queue.writeBuffer(shapes, 0, prototypes);
      if (catalogue) device.queue.writeBuffer(meshes, 0, catalogue);
      uploaded += packed.byteLength + prototypes.byteLength + (catalogue?.byteLength ?? 0);
      configured = true;
    },
    dispatch(encoder, timestampWrites, camera = uniform) {
      if (!configured) throw Error('Visibility plan has no mesh catalogue');
      const pass = encoder.beginComputePass({
        label: 'Instance culling and detail selection',
        timestampWrites,
      });
      pass.setBindGroup(0, cameraGroup(camera));
      for (let i = 0; i < 3; i++) {
        if (!active && i !== 1) continue;
        pass.setPipeline(pipes[i]);
        pass.dispatchWorkgroups(i === 1 ? draws : active);
      }
      pass.end();
      const bytes = uploaded;
      uploaded = 0;
      return bytes;
    },
    bind(pass, slot) {
      pass.setVertexBuffer(slot, output);
    },
    draw(pass, index) {
      if (!Number.isInteger(index) || index < 0 || index >= draws)
        throw Error('Invalid indirect draw');
      pass.drawIndexedIndirect(args, index * 20);
    },
    capture(encoder, readback, offset) {
      if (!timed) throw Error('Visibility counters disabled');
      encoder.copyBufferToBuffer(args, 0, readback, offset, args.size);
    },
    destroy() {
      for (const b of buffers.slice(2)) b.destroy();
    },
  };
}
