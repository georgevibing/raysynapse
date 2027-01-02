# Project decisions

The maintainers' decisions for the whole project, newest first. Each is one short paragraph that says what was decided and what follows from it. A new decision that replaces an old one takes its place. A change that goes against a decision needs the maintainers' agreement first, and [ARC-08](../../ARCHITECTURE.md#arc-08--change-the-contract-openly) says how a decision changes.

## The best design goes before compatibility

**1 January 2027.** RaySynapse is in alpha. A wrong default, limit or guess is replaced, not kept for older callers. A public type, default, unit or signature can change in any alpha, and the changelog names each change with its replacement. [The release guide](../releases.md#public-c-api-stability-0x) has the rule for each channel. Turning on a new technique by default is a separate question, because it changes what every game costs. The maintainers decide that for each technique.

## Offline learning has a repository of its own

**1 January 2027.** Training, the preparation of data sets and motion models belong in [georgevibing/raysynapse-authoring](https://github.com/georgevibing/raysynapse-authoring). Finished data, such as the table for mouth shapes or the clips of a character, is checked in here with its credit, the code that reads it and its tests. No build, test or package of the renderer needs PyTorch, a checkpoint, a data set or that repository. [What a build needs](../../ARCHITECTURE.md#what-a-build-needs) says where each kind of work belongs, and [Offline authoring](offline-authoring.md) has the alternatives and the way back.

## The website has a repository of its own

**31 December 2026.** [raysynapse.com](https://raysynapse.com/) is built in [georgevibing/raysynapse.com](https://github.com/georgevibing/raysynapse.com). The guides, their map, the API reference, the install commands and the browser games stay here. Decisions about the site's look and content belong to that repository. Links use the address `https://raysynapse.com/`.

## Develop on all three backends

**30 December 2026.** A renderer feature is developed, tested and documented for Direct3D 12, WebGPU and Vulkan in the same change, so that none of them falls behind. Vulkan is a separate build, chosen with `RAYSYNAPSE_VULKAN`. Windows uses Direct3D 12 by default. A check that could not run is named, and a reviewer runs it before the merge. It stays open in the record only if no contributor has the hardware. [ARC-05](../../ARCHITECTURE.md#arc-05--portable-operations-and-exceptions) has the rule.

## Input, sound and physics are optional modules

**25 December 2026.** A game can bring its own library for each of them. One that does not link a module pays nothing: no download, no build time and no work in a frame. Nothing in the renderer depends on one. [Input](../input.md) listens to the window that the game owns and never takes over the loop, and a game with its own window library can feed it events. [Physics](../physics.md) is built on Jolt Physics behind our own interface, and no Jolt type appears in a public header. [ARC-01](../../ARCHITECTURE.md#arc-01--dependencies-and-api) has the rule for every optional module.

## TypeScript draws in the browser

**23 December 2026.** The [TypeScript package](../typescript.md) is a way to use the renderer in a browser, and only there. One game source for Windows and the browser stays a promise for C++ games. The package's options are generated from the C++ headers, its hand-written part stays small, and it has no renderer feature that C++ lacks.

## Set the bar at what ships

**21 December 2026.** Work is done when it is at least as good as what the industry ships. It does not have to be perfect. This holds for every exit condition: a phase, a roadmap row or a single task. A limit beyond the shipped bar is a stretch target. It is recorded and belongs to the release gate, and missing it does not hold up other work. [What a limit asks for](../qualification.md#what-a-limit-asks-for) says how to find the bar and how to judge a result.

## Build once, run everywhere, scale up

**20 December 2026.** The same game source builds for Windows with Direct3D 12 and for browsers with WebGPU. The same code, content and settings give a complete and correct picture on both. The pixels and the feature list may differ. Picture quality scales up with the hardware, and no technique is held back because one backend or a weaker device cannot run it. A game asks for an effect once. The renderer chooses by what the device can do, falls back automatically and reports what drew. A game never has to handle missing hardware support, unless it requires one technique. [ARC-05](../../ARCHITECTURE.md#arc-05--portable-operations-and-exceptions) has the rules and [qualification](../qualification.md#the-shared-release-gate) the test.

## The README is the front page

**20 December 2026.** The README is for someone who has never seen RaySynapse, and it leads to a running game. It is not a log, a manual or a place for announcements, so its outline is fixed. Only the maintainers change it. [Documentation](documentation.md#readme) has the outline and the rules.

## Guides have one shape

**20 December 2026.** The guides are for someone who makes a game. Each says what you get, how to turn it on, what it costs and where it stops. Everything else belongs to the engineering record. Only the maintainers add a group or section to the [map](../map.mjs). [Documentation](documentation.md#guides) has the rules.

## One version, one release

**20 December 2026**, with the npm package since 23 December. The renderer, the viewer, the source archive, the C++ SDK, its vcpkg port, its Conan recipe and the TypeScript package share one version, one `v<version>` tag and one release page. No package, language or tool gets its own version line. A release is made only when the maintainers ask for it. They also decide when a version moves from alpha to beta or stable. [Maintain a release](../releases.md#maintain-a-release) is the only procedure.

## The browser uses WebGPU only

**19 December 2026.** Every browser player, example and starter draws with WebGPU. There is no WebGL backend, compatibility layer or fallback, and none is planned. Capability checks, scalable quality settings and tests on real devices are how the renderer reaches more people. Without WebGPU or an adapter, the page says what the player can do before the game downloads. That is an expected result, and both paths are tested.

## Decisions that stand with their feature

| Date | Decision | Where |
|---|---|---|
| 25 December 2026 | Animated models draw from clusters by default, as static ones do | [Virtual geometry for moving bodies](virtual-characters.md#clusters-or-simpler-versions) |
| 24 December 2026 | Virtual geometry is on by default | [Dense scenes](dense-scenes.md#2-a-game-has-virtual-geometry) |
| 23 December 2026 | The sun shadow filter keeps 36 samples | [Shadows](shadows.md#steps) |
| 21 December 2026 | Flat reflectors may draw the scene a second time, where a game asks for them | [Measurements](measurements.md#reflections-68) |
