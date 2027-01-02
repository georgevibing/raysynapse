# Is RaySynapse right for your game?

Choose RaySynapse if you want to own a C++ game loop and ship the same scene, shaders and gameplay to Windows and a WebGPU browser. The starter handles the window, player controls, live saves and packaging. You can also link individual modules. Try the [unchanged starter](../examples/starter/README.md) before committing to a renderer.

Choose a full engine if your team needs a visual game editor or console tooling. For an existing JavaScript application, the [npm package](typescript.md) or another browser library avoids a C++ build. If you already have a scene system and shaders, a rendering abstraction gives you more control over those choices.

## Compare the work you will own

External documentation checked 20 December 2026. Each link points to the relevant project. Backend availability and effect support depend on hardware.

| Decision | RaySynapse | Godot | three.js | bgfx |
|---|---|---|---|---|
| Platforms | [Windows D3D12 and WebGPU](devices.md), [native Vulkan](../examples/vulkan/README.md) | [Desktop, mobile and web exports](https://docs.godotengine.org/en/stable/tutorials/export/index.html) | [Browser rendering](https://threejs.org/docs/pages/WebGPURenderer.html) | [Desktop, mobile, consoles and Wasm](https://bkaradzic.github.io/bgfx/overview.html) |
| Code | [C++23 and Slang](build.md), or [TypeScript](typescript.md) in the browser | [GDScript and C# among the choices](https://docs.godotengine.org/en/stable/about/list_of_features.html) | [JavaScript](https://github.com/mrdoob/three.js) | [C and C++ API](https://bkaradzic.github.io/bgfx/overview.html) |
| Editing | [Blender plus live saves](levels.md), no GUI game editor | [Integrated editor](https://docs.godotengine.org/en/stable/about/list_of_features.html) | [Browser scene editor](https://threejs.org/editor/) | [Bring your own framework](https://bkaradzic.github.io/bgfx/overview.html) |
| Assets | [glTF to game packs](import-support.md) | [glTF and Blender scene import](https://docs.godotengine.org/en/stable/tutorials/assets_pipeline/importing_3d_scenes/available_formats.html) | [glTF loader](https://threejs.org/docs/pages/GLTFLoader.html) | [Geometry and shader compilers](https://bkaradzic.github.io/bgfx/tools.html) |
| Light | [Cascades, exposure, optional screen effects](features.md) | [Multiple global illumination methods](https://docs.godotengine.org/en/stable/about/list_of_features.html) | [Metallic and roughness material](https://threejs.org/docs/pages/MeshStandardMaterial.html) | [Shadow map examples](https://bkaradzic.github.io/bgfx/examples.html) |
| Motion | [Character graph and IK](animation-graph.md) | [AnimationTree](https://docs.godotengine.org/en/stable/classes/class_animationtree.html) | [AnimationMixer](https://threejs.org/docs/pages/AnimationMixer.html) | [Supply your animation and draw data](https://bkaradzic.github.io/bgfx/bgfx.html) |
| Physics and audio | [Physics](physics.md), [sound](sound.md), [input](input.md), [pathfinding](navigation.md) and [saves](saving.md) are optional modules. | [3D physics and audio buses](https://docs.godotengine.org/en/stable/about/list_of_features.html) | [Rapier add-on](https://threejs.org/docs/pages/RapierPhysics.html) and [Web Audio](https://threejs.org/docs/pages/Audio.html) | [Host framework responsibilities](https://bkaradzic.github.io/bgfx/overview.html) |
| Licence | [MIT](../LICENSE) | [MIT](https://docs.godotengine.org/en/stable/about/complying_with_licenses.html) | [MIT](https://github.com/mrdoob/three.js) | [BSD 2-Clause](https://bkaradzic.github.io/bgfx/overview.html) |
| Maturity | [Developer preview](releases.md), small community | [Stable branches and maintenance policy](https://docs.godotengine.org/en/stable/about/release_policy.html) | [Numbered library releases](https://github.com/mrdoob/three.js/releases) | [Versioned API and sample suite](https://bkaradzic.github.io/bgfx/examples.html) |

## Limits

**Can you ship to a phone?** You can serve the [WebGPU package](../examples/starter/README.md) over HTTPS. Test the actual browser and device with the touch controls at each quality. Without WebGPU or a suitable adapter, the player gives guidance before downloading the game payload. For a native Android app, try the [Vulkan Android recipe](../examples/vulkan/README.md#android), which still needs a local Android toolchain and physical phone testing. Console builds are unavailable. The desktop measurements do not establish phone performance.

There is no general water or vegetation system. [Meridian](../examples/meridian/README.md) shows the stock path. Read [which effects can run together](game-api.md#which-features-work-together) before designing a room around glass, mirrors and indirect light.
