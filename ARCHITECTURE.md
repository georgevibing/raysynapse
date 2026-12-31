# RaySynapse architecture

RaySynapse renders caller-owned scenes through a portable C++23 interface. A stock effect has one owner for its rendering decisions. Each backend translates those decisions to its graphics API. A developer adding another instance of an existing technique should be able to change the effect and its tests without rewriting three command sequences.

## Find the owner

Start with the entry point the caller already uses. Follow the table from top to bottom. A lower layer cannot import a higher layer's policy. The rules below apply to all code. One exception is registered: `LastPass::Frame` lends native handles to the host. See the [device guide](engine/device/README.md) for the public API.

Every effect has one owner in [`engine/device/passes/`](engine/device/passes). To find it, look up the effect in the list at the top of [architecture.mjs](tools/architecture.mjs), which names the owner of each file. To find what an adapter file is for, look it up in the [native groups](tools/architecture-groups.json). Each group states why its files are native, which shared code decides for them, which tests cover them and when to look again.

| Responsibility | Code to inspect | Contract |
|---|---|---|
| Application | Game, examples or tool outside `engine/` | Owns loop, window, authored content, gameplay, art direction, custom passes and requested quality. |
| Frame preparation | `engine/render/`, especially `renderer.hpp`, `frame.hpp` and `encode.hpp` | The GLM-only `engine::render` target prepares validated draw data. No device, shader compiler, game or optional-module dependency. |
| Public device API | [Device](engine/device/device.hpp), [Pipeline](engine/device/pipeline.hpp) and [LastPass](engine/device/last-pass.hpp) in the `engine::gpu` namespace | `Device` accepts a prepared forward packet. `Pipeline` prepares a richer view. Preserve these entry points and the `engine::device` CMake target. |
| Rendering policy | [View preparation](engine/device/view.cpp), [shared transport](engine/device/transport.cpp), the [order of the steps of a view](engine/device/passes/frame-order.hpp), [upscaling choice](engine/device/upscaling/plan.hpp) and [policy](engine/device/upscaling/policy.cpp), and the [pass owners](engine/device/passes) | Own capability-based choice, fallback, pass count, ordering constraints, data layout and the feature's observable result. |
| Render graph | [Batch and plan](engine/device/graph/plan.hpp) and [compiler](engine/device/graph/plan.cpp) | Validates resource uses, dependencies, order, lifetime and declared external effects. Persistent fields compile through it, and the [camera](engine/device/passes/mixed.hpp) declares its depth and colour with the same types. An effect that is written once orders its own steps, and its test can compare them with a plan, as that of the [focus blur](engine/device/tests/graph/focus.cpp) does. Such an effect can say [what it takes from the frame](engine/device/passes/outside.hpp) in the types of the graph. A simple forward path can record directly with equivalent boundary validation. |
| Render hardware interface (RHI) | [Storage](engine/device/rhi/storage.hpp), [draws](engine/device/rhi/graphics.hpp), [dispatch](engine/device/rhi/compute.hpp), [imports](engine/device/rhi/imports.hpp) and [flight](engine/device/rhi/flight.hpp) | Resource access, bindings, commands and completion that the passes and the graph describe. No scene types, material policy or feature settings. The standalone draw below uses it as an effect does. The renderer keeps the device and allocators of each adapter. |
| Effect interface | [Effects](engine/device/rhi/effects.hpp) and one `EffectContext` for [D3D12](engine/device/d3d12/effects.hpp), [Vulkan](engine/device/vulkan/effects.hpp) and [WebGPU](engine/device/webgpu/effects.hpp) | Programs, images, buffers, binding tables, order and dispatches for effects that are written once. An effect is a template over it, so a call costs nothing extra in a frame. Most effects are written this way, from [bloom](engine/device/passes/bloom.hpp) to [smoke](engine/device/passes/smoke.hpp): a file in [passes](engine/device/passes) with `rhi::EffectDevice` needs no code of its own in an adapter. The [list below](#what-an-adapter-still-records) names what an adapter records itself. |
| Scene draws | [Loop](engine/device/passes/scene-draws.hpp), the [shape of a recorder](engine/device/rhi/draws.hpp) and one `SceneRecorder` for [D3D12](engine/device/d3d12/draws.hpp), [Vulkan](engine/device/vulkan/draws.hpp) and [WebGPU](engine/device/webgpu/draws.hpp) | A pass names its draws and says which program and table a material uses. One loop records them. The recorder of each API tracks what is bound and writes the commands. |
| Hardware implementation | `engine/device/d3d12/`, `webgpu/` and `vulkan/` | Concrete native resources, descriptors, command encoders, synchronization, device loss, surface integration and bounded interop. |
| Shaders and packaging | `engine/device/shaders/`, `compile.cmake`, `stage.cmake` and `engine/cmake/install.cmake` | One authoritative recipe per program. Track selected programs and exported headers independently of tests, documentation and development tools. |

### What an adapter still records

- **Draws of the scene.** These are the steps `surfaces`, `opaque` and `front` of the [frame order](engine/device/passes/frame-order.hpp). There are three reasons. Direct3D 12 sets root arguments and flags for each draw. Vulkan draws in subpasses and loads its own depth. A browser picks the variant of a program while it draws. What these steps draw, and in which order, is shared in [material.hpp](engine/device/passes/material.hpp) and [transparency.hpp](engine/device/passes/transparency.hpp). The forward `Device` draws its scene from [one plan](engine/device/passes/forward-draw.hpp) in the same way.
- **Draws of shadow pages.** They use the programs and tables of the scene. One [batch](engine/device/passes/pages.hpp) says which pages a frame draws.
- **The frame around the shared steps.** Each adapter prepares a view, creates the programs for a quality, keeps the images of a view within their budget, binds the resources that scene shaders read, and runs the steps in the shared order. Much of this is the same logic in each of them.
- **Ray tracing.** Direct3D 12 and Vulkan build and trace their own trees, also for ray-traced shadows. Technique, quality and order are shared in [rays.hpp](engine/device/passes/rays.hpp).
- **The upscalers of NVIDIA and AMD.** Their libraries take native objects of Direct3D 12. The [steps around them](engine/device/passes/upscale.hpp) are shared.
- **Memory and presenting.** This covers the first content and the edits of meshes and pictures, captures, and the pictures of a window.
- **Small steps that lend images.** A few lines give a shared step the images that it draws into, and take them back.
- **Culling of instances for a host.** [visibility.hpp](engine/device/d3d12/visibility.hpp) is a public helper with one copy in C++. A browser has [one in JavaScript](engine/device/webgpu/visibility.mjs), and Vulkan has none.

## Follow a recording

One frame of a `Pipeline`: `draw` → `run` in [pipeline.hpp](engine/device/pipeline.hpp) → `prepareView`, `submitView` and `preparePacket` in [view.cpp](engine/device/view.cpp) → `submit` in [transport.cpp](engine/device/transport.cpp) → `encodeView` of [D3D12](engine/device/d3d12/transport.cpp), [WebGPU](engine/device/webgpu/transport.cpp) or [Vulkan](engine/device/vulkan/transport.cpp), which records the camera in [transport-passes.cpp](engine/device/vulkan/transport-passes.cpp) → `acceptView` when a picture was submitted.

The [independent draw](tools/staging/hardware/indexed.cpp) creates typed handles for a program, corners and their order, an RGBA8 target and a readback. [One owner](tools/staging/hardware/offscreen.cpp) records it through the [interface of the effects](engine/device/rhi/effects.hpp). The build picks the `EffectContext` of one API, which owns the native resources and synchronization. This path has one graphics queue, one recording in flight and one color pass. The [forward display](engine/device/passes/forward.hpp) owns target identity, per-view order, indirect arguments and presentation statistics. Its [implementation](engine/device/forward.cpp) separates recording a view from presenting a display. Keep borrowed packet data within the call. A dispatch and its indirect draw must use the same buffer, prefix and version. Protect the borrowed CPU culling list from a later selection too. An asynchronous WebGPU rejection invalidates the affected display or field until recreation. Native encoders retain submission and synchronization responsibilities.

Each handle identifies a device, epoch, slot and generation. Resolve all inputs and check the whole binding set before retaining it. Logical release invalidates the slot immediately. The recording holds the resolved objects until a matching completion or a safe queue teardown. Reject bad arguments before encoding. Discard a failed encoder. If submission may have reached the queue, retain the batch and refuse new work.

For a stock effect, trace [focus selection](engine/device/focus.hpp) to the [focus blur](engine/device/passes/focus.hpp). One table names its steps with the images that each one reads and writes, and the pass records them in that order. The camera owns the picture and feedback across this boundary and lends them. Extend the table and its [negative controls](engine/device/tests/graph/focus.cpp) together.

An effect that is written once needs no adapter code. Follow [light points](engine/device/passes/light-points.hpp): the effect creates its programs, keeps its tables, borrows the depth image and the light buffer from the camera and records its dispatches. It says which writes a later dispatch reads. The adapter turns that into barriers where its API needs them. Test such an effect with the [recording stand-in](engine/device/tests/passes/recorded.hpp), which refuses missing order, unwritten reads and resources that go away while submitted work can use them.

For persistent work, follow [field ordering](engine/device/passes/field-order.hpp), [recording](engine/device/passes/field.cpp) and [ticket admission](engine/device/field.hpp). Validate the host dependency graph and copy request before writing. A recording alone cannot publish the next state. Use the actual queue acceptance and keep the result available across a later presentation failure. A WebGPU prefix submitted during a wait must exclude all persistent field writes. Observe errors from the full submission even without a snapshot. Invalidate uncertain state and require recreation. A staging map alone cannot prove that the GPU wrote the data. The [field controls](engine/device/tests/passes/field-tests.cpp) cover ordering, pause, reset, stale plans and reuse.

The [marker recorder](engine/device/pass-markers.hpp) identifies a GPU measurement by the profiler ticket and the ordinal within its recording. The label is for people. Query indices and reusable frame slots belong to the adapter. Keep the CPU tests for [overflow and delayed completion](engine/device/tests/marker-tests.cpp) when adding scopes. Several graph nodes can share a zone, and a queue submission can carry many zones.

The [graph compiler](engine/device/graph/plan.cpp) validates a batch against a snapshot supplied by the owner. Its output includes execution order, dependency edges and first and last uses. Keep all contributing stages when lowering a layout change. Combine edges for one transition into a single barrier covering those scopes. A handoff between reader stages can need synchronization even when the layout stays the same. A dependency between two external boundaries still matters when the batch leaves part of an import untouched. The owner pins the physical storage until native completion.

The [standalone checks](tools/staging/hardware/README.md) show how to reproduce both paths. Neither one changes the public rendering API or the CPU core.

## Rules for every change

### ARC-01 · Dependencies and API

Keep the native SDK and CPU core independently consumable. Public includes may depend only on their declared public dependencies. Source builds may use private implementation targets. The architecture check follows literal includes from installed adapter headers through the SDK exclusion rules in [install.cmake](engine/cmake/install.cmake). Move dependencies on private passes into the source file. Verify an installed consumer from a moved prefix to cover generated and conditional includes. Keep Node, Python, the website, training, game assets and test fixtures outside native consumption. Preserve optional modules and the actual tool prerequisites of the starter, authoring, tests and WebGPU build.

### ARC-02 · One decision per feature

Define feature conditions, pass order, logical bindings, fallback and counts once. When a standalone browser module must run without Wasm, derive its dispatch table from the native schedule. The [particle and visibility check](tools/particle-batch/schedules.cpp) compares both tables byte for byte. Preserve independent tests for expected order and workload sizes. Use concrete backend code for native operations. A stock effect using existing operations must require no new backend branches. If a hardware operation is missing, give it one capability contract and a focused test, then implement the supported lowerings. Keep optional device-specific acceleration behind a declared capability. Never dispatch on a game's name or assume a preferred adapter was selected. Browsers use WebGPU only.

### ARC-03 · Declare what a pass does

Name each pass and each occurrence. Describe input and output versions, ranges, aspects, levels, layers, layout intent, access stages, attachment load/store, resolves and side effects. Include history writes, presentation, external callbacks and readbacks even if no downstream pass samples them. Check aliases at the physical storage level. Reject cycles, stale imports, missing producers, uninitialized reads and unordered conflicts before queue-visible work for that batch. Retain the stronger ordering contract of a host field graph.

Pass declarations determine what must happen. The backend decides how legal encoder scopes and barriers implement it. A WebGPU render pass has one usage scope, while compute has one per dispatch. Preserve repeated work that consumes different data. For example, opaque readers can change the scene before glass samples a later copy. A second copy may then be required.

### ARC-04 · Own every lifetime

Distinguish a logical resource version, its physical device generation and every in-flight use. Reject stale, foreign and expired handles. Retain storage referenced by views, descriptors, dynamic tables, bindings, uploads and pipelines through the final reader. Borrow only for the documented interval. Own deferred inputs, join workers on every exit and prevent callbacks from reaching a destroyed session.

The [common submission path](engine/device/transport.cpp) selects the view slot and publishes camera results. Each adapter returns either a completed picture or the reason a picture is still pending through the [submission contract](engine/device/passes/submission.hpp). The same file has the calls that hand on, give up or release what the effects keep between views. Give each a list of the effects, so that a new one cannot miss a case. Keep warning delivery in the device adapter. Track queue acceptance, view acceptance, presentation and completion separately. A skipped picture can still submit useful work. A presentation failure cannot release submitted buffers early. Quarantine uncertain completions. Preserve per-view history, HUD retry and the active technique report. Require native completion evidence before recycling in-flight objects.

### ARC-05 · Portable operations and exceptions

Match D3D12, Vulkan and hardware WebGPU where a feature applies. Preserve the supported native minimums. Query enabled limits, format and sample support. For automatic choices report the active fallback and reason. A required unavailable feature returns an actionable error. Check browser support before downloading the game payload.

Existing custom-host APIs can lend native handles for a declared operation. Specify entry and return states, ownership, queue, permitted calls, lifetime and restoration. For example, `LastPass::draw` borrows the active target and recording until return. It must leave the required pass open. Verify the following draw. Keep provider code, SDK types and platform-only dependencies out of shared policy and portable headers.

The [native operation register](tools/architecture-native.json) identifies adapter work by source, enclosing symbol and operation. Enclose inline WebGPU scripts in braces, as in `EM_ASM({ encoder.finish(); });`, so their commands count against the enclosing C++ function. Adding a stock effect through existing commands needs no register edit. If the check reports `-Dispatch +Dispatch*2`, trace the extra dispatch to its shared owner. Remove duplicate scheduling. For a justified new primitive, review the capability, hazard and failure tests with its lowering. Update only the affected symbols, sorting the operations and deleting retired entries. The register cannot authorize a native call in shared code or replace an interop contract. A new adapter file also needs a place in the [native groups](tools/architecture-groups.json), with its reason, shared owner, tests and review trigger.

A change that adds a command also writes its line, so the register alone cannot protect itself. CI lists every new native operation against the accepted revision for the reviewer.

Counts describe source occurrences, including conditional paths. `ref.` marks a function reference, `PFN_` a Vulkan pointer type, `pfn.` an indirect slot and `@file` file scope. The check follows literal local includes and JS imports. It recognizes API spellings, C++ adapter methods and known pointer slots. Review new indirection, generated sources, compiler dependencies and actual command traces separately. Source counts cannot establish how many commands a device executes. The check also cannot see an existing command that moves into a loop, a second call of a registered helper, or a decision that an adapter makes again in its own words. Look for those in review and in a command trace.

### ARC-06 · Program and data contracts

Keep shader inputs and host layouts consistent. Validate compiled target bindings, offsets, workgroup sizes, formats, outputs, stage selection and required feature bits. Preserve shader and asset signatures unless a versioned migration explicitly replaces them. Check DXIL, SPIR-V and WGSL on applicable paths. Verify default and optional programs, cold start, failed compilation and recovery. Base optimization decisions on emitted work and player measurements.

### ARC-07 · Test the behavior

For each change provide an ordinary case, a relevant refusal or failure, and recovery. Include two materially different inputs and a disabled or empty case for a renderer primitive. Use a matched hardware control for every changed rendering path. Record active hardware, settings, inputs and limitations. Keep visual, timing and memory thresholds fixed. Every comparison must explain a changed pass count or changed resource version.

### ARC-08 · Evolve the contract openly

When an invariant changes, record the old constraint, problem, alternatives, new boundary, compatibility impact, proof and rollback in a short engineering decision. Update this document, the owning guide, example, tests, relevant checks and exported surface together. Obtain independent architecture review before integration. Keep rules, code and tests consistent. Preserve owner decisions and public compatibility unless explicitly superseded.

Use the [exception register](tools/architecture-exceptions.json). Register a necessary exception by exact operation, path and symbol with the rule, owner, reason, safety contract, test and expiry or review trigger. A supported interop contract is distinct from a temporary migration exception. Do not exempt a directory, silence a test or expand an old exception to accommodate new work. Remove each temporary exception when its operation moves. Unclassified boundaries fail review.

### Persistent simulation

Keep simulation time and the identity of the next writable image separate from camera sorting. See the [sky](engine/device/passes/sky.hpp) and [volume](engine/device/passes/volume.hpp) schedules. Preserve the active texture on abandonment. When a queue may accept only part of the work, publish only the state advanced by that part. Test paused, hidden and resumed work as well as a continuously visible view.

### Live scene edits

Keep changed ranges, texture identities, buffer growth and upload bounds in the [shared edit planner](engine/device/passes/stream.hpp). Copy any bytes needed after the call. A native allocator may reserve spare capacity, but a growth copy reads only the used prefix. Apply updates after that copy, retain the previous allocation through its last use and advance deformation history only after submission. Preserve published resources on preparation failure. Report a late failure that requires recreation before another draw can reuse affected storage.

## Adding or changing a pass

1. Reproduce a player-visible need. Locate the shared owner and record expected outputs, controls and allowed cost.
2. Reuse an existing operation or justify the smallest new capability. Choose fallback and error behavior before preparing writes.
3. Declare uses, lifetimes and outputs once. Bind from the same description. Keep the effect's algorithm out of native adapters. Write a new effect over the [effect interface](engine/device/rhi/effects.hpp). If it lacks an operation, add the operation for all three adapters and the stand-in first.
4. Add a command trace and tests for missing inputs, disabled behavior and resource replacement. Check one API-specific hazard on each applicable device.
   A picture test for all three APIs goes in `engine/device/tests/<name>/main.cpp`, never in an adapter folder. Draw the pass off, on and off again. Register it with `_engine_compare_program` and its `engine_stage_*` calls in [CMakeLists.txt](engine/device/CMakeLists.txt). Add its name to [vulkan-run.mjs](tests/vulkan-run.mjs) and its check to [vulkan-images.mjs](tests/vulkan-images.mjs), then [compare the pictures](CONTRIBUTING.md#compare-pictures-between-the-apis). The older profiles are still in `engine/device/vulkan/`. They build for all three as well.
5. For a layered blur, for example, preserve seven logical compute dispatches and a composite. Check odd extents, resize, compact and off paths. Verify native state restoration and the next draw. Native encoder counts can differ.
6. Run `node --test tools/architecture.test.mjs tools/boundary.test.mjs` from the contributor checkout. Run `pnpm lint`, `make check` and affected hardware, consumer and packaging checks. The module guides and `CONTRIBUTING.md` own build details. Run real device checks separately from portable CI.

## Testing a boundary

| Rules | Fast feedback | Evidence beyond the source check |
|---|---|---|
| ARC-01, ARC-08 | [Architecture](tools/architecture.test.mjs) and [boundary](tools/boundary.test.mjs) checks, including invalid dependencies and exceptions | Inspect compiler includes and linked targets. Install and move the [SDK](packaging/test.cmake), then build a fresh consumer. |
| ARC-02, ARC-03 | Compare [focus](engine/device/focus-tests.cpp), [graph](engine/device/tests/graph/tests.cpp) and explicit schedules with the declared uses. | Compare actual traces and outputs. A source scan cannot establish effective bindings, ordering or alias safety. |
| ARC-04, ARC-05 | Exercise [recording failures](tools/staging/hardware/offscreen-tests.cpp). Inspect the [borrowed draw contract](engine/device/last-pass.hpp) and [host example](docs/own-panels.md). A panel that fails and the frame after it are tested on [D3D12](examples/kit-check/refusals.cpp), [Vulkan](engine/device/vulkan/output-tests.cpp) and [WebGPU](examples/kit-check/main.cpp). | Inject failure before and after submission, replace resources in flight and check the next draw on each device. |
| ARC-06, ARC-07 | Check [compilation](engine/device/compile.cmake), [staging](engine/device/stage.cmake) and [emitted bindings](tools/focus-bindings.test.mjs) together. | Inspect emitted programs, replay the [qualification controls](docs/qualification.md) and retain failed cases. |

To extend a native adapter, start from an operation callers can describe without API types. Specify its required limits, state on entry and exit, failure outcome and completion proof. Implement and test each lowering with the same small input. If the operation instead needs a borrowed API object, constrain it to an explicit interop callback and test restoration on failure too.

## What reviewers should be able to answer

Where does the decision live? Which inputs are borrowed? Which result survives a skipped frame? Who may retire each allocation? What happens on a device with fewer capabilities? Which test or trace would fail if this change made the same decision a second time? Where is the public example, and what measured evidence supports the change?

A change is ready when the applicable rules hold, negative controls fail for their intended reason, the correct paths pass on the reviewed revision, and all affected documentation is current. Explain any unverified capability in the test log. Never represent an unavailable or skipped required check as a pass.
